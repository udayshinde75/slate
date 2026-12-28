// SQL string in, rows out. The first point where the whole stack runs.
#include "execution/executor.h"

#include <gtest/gtest.h>

#include <chrono>

#include <filesystem>
#include <string>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

class ExecutorTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_exec_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);

    auto disk = DiskManager::Open(dir_ / "e.slate");
    ASSERT_TRUE(disk.ok());
    disk_ = std::move(disk).value();
    BufferPoolOptions options;
    options.pool_bytes = 64 * kPageSize;
    auto pool = BufferPoolManager::Create(disk_.get(), options);
    ASSERT_TRUE(pool.ok());
    pool_ = std::move(pool).value();
    auto catalog = Catalog::Open(pool_.get(), disk_.get());
    ASSERT_TRUE(catalog.ok());
    catalog_ = std::move(catalog).value();

    ASSERT_TRUE(Run("CREATE TABLE users (id INTEGER NOT NULL, name VARCHAR(64), age INTEGER)").ok());
    for (std::string_view sql : {
             "INSERT INTO users VALUES (1, 'alice', 30)",
             "INSERT INTO users VALUES (2, 'bob', 25)",
             "INSERT INTO users VALUES (3, 'carol', 35)",
             "INSERT INTO users VALUES (4, 'dave', 25)",
             "INSERT INTO users (id, name) VALUES (5, 'eve')",   // age is NULL
         }) {
      ASSERT_TRUE(Run(sql).ok()) << sql;
    }

    // orders: alice has two, bob has one, carol/dave/eve have none, and order
    // 99 belongs to no user -- so every outer-join case has a witness.
    ASSERT_TRUE(Run("CREATE TABLE orders (oid INTEGER NOT NULL, uid INTEGER, amt INTEGER)").ok());
    for (std::string_view sql : {
             "INSERT INTO orders VALUES (10, 1, 100)",
             "INSERT INTO orders VALUES (11, 1, 200)",
             "INSERT INTO orders VALUES (12, 2, 50)",
             "INSERT INTO orders VALUES (13, 99, 7)",
         }) {
      ASSERT_TRUE(Run(sql).ok()) << sql;
    }
  }
  void TearDown() override {
    catalog_.reset();
    pool_.reset();
    disk_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  Result<QueryResult> Run(std::string_view sql, std::vector<Value> parameters = {}) {
    auto parsed = Parser::Parse(sql);
    if (!parsed.ok()) return parsed.status();
    // Indexes forced: these tables are a handful of rows, so the cost model
    // would rightly prefer a scan and index mechanics would go untested.
    auto bound = Binder::BindForcingIndexes(parsed.value(), catalog_.get());
    if (!bound.ok()) return bound.status();

    ExecutionContext context;
    context.catalog = catalog_.get();
    context.pool = pool_.get();
    context.pool_log = nullptr;
    context.parameters = parameters;
    return ExecuteStatement(bound.value(), context);
  }

  // Renders a result as "a|b;c|d" for compact comparison.
  std::string Rows(std::string_view sql, std::vector<Value> parameters = {}) {
    auto result = Run(sql, std::move(parameters));
    EXPECT_TRUE(result.ok()) << sql << ": " << result.status().ToString();
    if (!result.ok()) return "<error>";
    std::string out;
    for (const Row& row : result.value().rows) {
      if (!out.empty()) out += ';';
      for (size_t i = 0; i < row.values.size(); ++i) {
        if (i > 0) out += '|';
        out += row.values[i].IsNull() ? "NULL" : row.values[i].ToString();
      }
    }
    return out;
  }

  Result<std::string> Explain(std::string_view sql) {
    auto parsed = Parser::Parse(sql);
    if (!parsed.ok()) return parsed.status();
    auto bound = Binder::BindForcingIndexes(parsed.value(), catalog_.get());
    if (!bound.ok()) return bound.status();
    return ToSExpression(bound.value().plan.get());
  }

  size_t RowCount(std::string_view sql) {
    auto result = Run(sql);
    EXPECT_TRUE(result.ok()) << sql << ": " << result.status().ToString();
    return result.ok() ? result.value().rows.size() : 0;
  }

  fs::path dir_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
  std::unique_ptr<Catalog> catalog_;
};

// ===========================================================================
// The payoff: a SQL string produces rows.
// ===========================================================================
TEST_F(ExecutorTest, SelectReturnsRows) {
  EXPECT_EQ(Rows("SELECT id, name FROM users WHERE id = 1"), "1|alice");
  EXPECT_EQ(RowCount("SELECT * FROM users"), 5u);
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age = 25"), "bob;dave");
}

TEST_F(ExecutorTest, SelectWithoutFromEvaluatesConstants) {
  EXPECT_EQ(Rows("SELECT 1"), "1");
  EXPECT_EQ(Rows("SELECT 1 + 2 * 3"), "7");
  EXPECT_EQ(Rows("SELECT 10 / 4"), "2") << "integer division truncates";
}

TEST_F(ExecutorTest, ProjectionEvaluatesExpressions) {
  EXPECT_EQ(Rows("SELECT age + 1 FROM users WHERE id = 1"), "31");
  EXPECT_EQ(Rows("SELECT id, age * 2 FROM users WHERE id = 2"), "2|50");
}

TEST_F(ExecutorTest, WhereFiltersOnComparisons) {
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age > 30"), "carol");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age >= 30"), "alice;carol");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name = 'bob'"), "bob");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age > 20 AND age < 30"), "bob;dave");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 1 OR id = 3"), "alice;carol");
}

// ===========================================================================
// Three-valued logic. This is where most engines quietly get SQL wrong.
// ===========================================================================
TEST_F(ExecutorTest, NullComparisonsAreUnknownAndUnknownDoesNotPass) {
  // eve's age is NULL. `age = NULL` is UNKNOWN for EVERY row, including hers.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age = NULL"), "")
      << "= NULL must match nothing, not even a NULL";
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age <> NULL"), "");

  // IS NULL is the operator that converts ignorance into a definite answer.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age IS NULL"), "eve");
  EXPECT_EQ(RowCount("SELECT name FROM users WHERE age IS NOT NULL"), 4u);
}

TEST_F(ExecutorTest, UnknownIsNotFalseUnderNegation) {
  // If UNKNOWN were merely FALSE, NOT would turn it into TRUE and eve would
  // appear here. She must not: NOT UNKNOWN is still UNKNOWN.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE NOT (age = 99)"), "alice;bob;carol;dave")
      << "eve's NULL age must not pass through a NOT";

  // The complementary pair does not cover every row, which is the surprising
  // and correct consequence of three-valued logic.
  const size_t matching = RowCount("SELECT name FROM users WHERE age = 25");
  const size_t not_matching = RowCount("SELECT name FROM users WHERE NOT (age = 25)");
  EXPECT_EQ(matching + not_matching, 4u) << "the NULL row belongs to neither side";
}

TEST_F(ExecutorTest, AndOrShortCircuitCorrectlyWithUnknown) {
  // FALSE AND UNKNOWN is FALSE, so no row passes.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE 1 = 2 AND age = 30"), "");
  // TRUE OR UNKNOWN is TRUE, so every row passes.
  EXPECT_EQ(RowCount("SELECT name FROM users WHERE 1 = 1 OR age = 30"), 5u);
  // UNKNOWN AND TRUE stays UNKNOWN, so eve is still excluded.
  EXPECT_EQ(RowCount("SELECT name FROM users WHERE age = 25 AND 1 = 1"), 2u);
}

TEST_F(ExecutorTest, InListWithNullIsUnknownNotFalse) {
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age IN (25, 30)"), "alice;bob;dave");
  // A NULL in the list cannot make a non-match into a match, but it does make
  // the answer UNKNOWN rather than FALSE -- so NOT IN excludes everything.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id NOT IN (1, NULL)"), "")
      << "NOT IN with a NULL in the list matches nothing";
}

TEST_F(ExecutorTest, BetweenIsInclusive) {
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age BETWEEN 25 AND 30"), "alice;bob;dave");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age NOT BETWEEN 25 AND 30"), "carol");
}

TEST_F(ExecutorTest, CaseTakesTheFirstTrueBranchOnly) {
  EXPECT_EQ(Rows("SELECT CASE WHEN age > 30 THEN 1 WHEN age > 20 THEN 2 ELSE 3 END "
                 "FROM users WHERE id = 1"), "2")
      << "alice is 30, so the second branch wins";
  // eve's age is NULL: every WHEN is UNKNOWN, so ELSE applies.
  EXPECT_EQ(Rows("SELECT CASE WHEN age > 0 THEN 1 ELSE 0 END FROM users WHERE id = 5"), "0");
}

// --- ORDER BY / LIMIT / DISTINCT -------------------------------------------

TEST_F(ExecutorTest, OrderBy) {
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age IS NOT NULL ORDER BY age"),
            "bob;dave;alice;carol");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age IS NOT NULL ORDER BY age DESC"),
            "carol;alice;bob;dave");
  EXPECT_EQ(Rows("SELECT name FROM users ORDER BY name"), "alice;bob;carol;dave;eve");
}

TEST_F(ExecutorTest, OrderByPutsNullsFirstAscendingAndLastDescending) {
  // Consistent with the key codec, so an index-ordered scan and a sort agree.
  EXPECT_EQ(Rows("SELECT name FROM users ORDER BY age"), "eve;bob;dave;alice;carol");
  EXPECT_EQ(Rows("SELECT name FROM users ORDER BY age DESC"), "carol;alice;bob;dave;eve");
}

TEST_F(ExecutorTest, LimitAndOffset) {
  EXPECT_EQ(Rows("SELECT name FROM users ORDER BY name LIMIT 2"), "alice;bob");
  EXPECT_EQ(Rows("SELECT name FROM users ORDER BY name LIMIT 2 OFFSET 2"), "carol;dave");
  EXPECT_EQ(Rows("SELECT name FROM users ORDER BY name LIMIT 0"), "");
  EXPECT_EQ(RowCount("SELECT name FROM users LIMIT 100"), 5u) << "a limit past the end is fine";
}

TEST_F(ExecutorTest, Distinct) {
  EXPECT_EQ(Rows("SELECT DISTINCT age FROM users WHERE age IS NOT NULL ORDER BY age"),
            "25;30;35");
  EXPECT_EQ(RowCount("SELECT DISTINCT age FROM users"), 4u) << "NULL is one distinct value";
}

// --- DML ------------------------------------------------------------------

TEST_F(ExecutorTest, InsertReportsRowsAffected) {
  auto result = Run("INSERT INTO users VALUES (6, 'frank', 40), (7, 'grace', 45)");
  ASSERT_TRUE(result.ok()) << result.status().ToString();
  EXPECT_EQ(result.value().rows_affected, 2u);
  EXPECT_FALSE(result.value().has_result_set);
  EXPECT_EQ(RowCount("SELECT * FROM users"), 7u);
}

TEST_F(ExecutorTest, UpdateModifiesMatchingRowsOnly) {
  auto result = Run("UPDATE users SET age = 99 WHERE id = 1");
  ASSERT_TRUE(result.ok()) << result.status().ToString();
  EXPECT_EQ(result.value().rows_affected, 1u);
  EXPECT_EQ(Rows("SELECT age FROM users WHERE id = 1"), "99");
  EXPECT_EQ(Rows("SELECT age FROM users WHERE id = 2"), "25") << "other rows untouched";
}

// ===========================================================================
// The Halloween Problem: a row moved by its own UPDATE must not be updated
// again by the same scan. Collecting RIDs before mutating is what prevents it.
// ===========================================================================
TEST_F(ExecutorTest, UpdateDoesNotReprocessRowsItMoved) {
  auto result = Run("UPDATE users SET age = age + 1 WHERE age IS NOT NULL");
  ASSERT_TRUE(result.ok()) << result.status().ToString();
  EXPECT_EQ(result.value().rows_affected, 4u) << "each row must be updated exactly once";
  // 30->31, 25->26, 35->36, 25->26. If any row were processed twice the values
  // would be higher.
  EXPECT_EQ(Rows("SELECT age FROM users ORDER BY id"), "31;26;36;26;NULL");
}

TEST_F(ExecutorTest, UpdateWithNoWhereTouchesEveryRow) {
  auto result = Run("UPDATE users SET name = 'x'");
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(result.value().rows_affected, 5u);
  EXPECT_EQ(RowCount("SELECT * FROM users WHERE name = 'x'"), 5u);
}

TEST_F(ExecutorTest, Delete) {
  auto result = Run("DELETE FROM users WHERE age = 25");
  ASSERT_TRUE(result.ok()) << result.status().ToString();
  EXPECT_EQ(result.value().rows_affected, 2u);
  EXPECT_EQ(RowCount("SELECT * FROM users"), 3u);
  EXPECT_EQ(Rows("SELECT name FROM users ORDER BY name"), "alice;carol;eve");

  ASSERT_TRUE(Run("DELETE FROM users").ok());
  EXPECT_EQ(RowCount("SELECT * FROM users"), 0u);
}

TEST_F(ExecutorTest, ParametersAreSubstituted) {
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = ?", {Value::Integer(2)}), "bob");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age > ?", {Value::Integer(30)}), "carol");

  auto missing = Run("SELECT name FROM users WHERE id = ?");
  EXPECT_FALSE(missing.ok()) << "an unsupplied parameter must be an error, not a NULL";
}

TEST_F(ExecutorTest, DivisionByZeroIsAnError) {
  auto result = Run("SELECT 1 / 0");
  EXPECT_FALSE(result.ok());
  EXPECT_EQ(result.status().code(), StatusCode::kDivideByZero)
      << "SQL requires an error here, not infinity and not NULL";
}

TEST_F(ExecutorTest, CreateAndDropTable) {
  ASSERT_TRUE(Run("CREATE TABLE t2 (a INTEGER)").ok());
  ASSERT_TRUE(Run("INSERT INTO t2 VALUES (1)").ok());
  EXPECT_EQ(Rows("SELECT a FROM t2"), "1");
  ASSERT_TRUE(Run("DROP TABLE t2").ok());
  EXPECT_FALSE(Run("SELECT a FROM t2").ok());
}

// A limit stops asking, so the scan below it stops working. This is the
// property that makes the iterator model worth its virtual calls.
TEST_F(ExecutorTest, LimitDoesNotConsumeTheWholeInput) {
  for (int i = 100; i < 400; ++i) {
    ASSERT_TRUE(Run("INSERT INTO users VALUES (" + std::to_string(i) + ", 'x', 1)").ok());
  }
  auto result = Run("SELECT id FROM users LIMIT 3");
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(result.value().rows.size(), 3u);
}

// ===========================================================================
// Aggregates. The rule that catches everyone: every aggregate except COUNT(*)
// SKIPS NULLs -- which is why COUNT(*) and COUNT(column) differ.
// ===========================================================================
TEST_F(ExecutorTest, CountStarCountsRowsAndCountColumnSkipsNulls) {
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM users"), "5");
  EXPECT_EQ(Rows("SELECT COUNT(age) FROM users"), "4") << "eve's NULL age is not counted";
}

TEST_F(ExecutorTest, SumAvgMinMaxIgnoreNulls) {
  // ages: 30, 25, 35, 25, NULL
  EXPECT_EQ(Rows("SELECT SUM(age) FROM users"), "115");
  EXPECT_EQ(Rows("SELECT MIN(age), MAX(age) FROM users"), "25|35");
  // 115/4, not 115/5: the NULL row is excluded from the denominator too.
  EXPECT_EQ(Rows("SELECT AVG(age) FROM users"), "28.75");
}

TEST_F(ExecutorTest, AggregatesOverNoRowsAreNullExceptCount) {
  ASSERT_TRUE(Run("DELETE FROM users").ok());
  // COUNT over nothing is 0 and there IS a row: the group of everything exists
  // even when it is empty.
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM users"), "0");
  EXPECT_EQ(Rows("SELECT SUM(age) FROM users"), "NULL") << "SUM of nothing is NULL, not 0";
  EXPECT_EQ(Rows("SELECT AVG(age), MIN(age), MAX(age) FROM users"), "NULL|NULL|NULL");
}

TEST_F(ExecutorTest, GroupByProducesOneRowPerGroup) {
  EXPECT_EQ(Rows("SELECT age, COUNT(*) FROM users WHERE age IS NOT NULL "
                 "GROUP BY age ORDER BY age"),
            "25|2;30|1;35|1");
}

TEST_F(ExecutorTest, GroupByWithNoRowsProducesNoGroups) {
  ASSERT_TRUE(Run("DELETE FROM users").ok());
  // Unlike the ungrouped case, no input rows means no groups at all.
  EXPECT_EQ(RowCount("SELECT age, COUNT(*) FROM users GROUP BY age"), 0u);
}

TEST_F(ExecutorTest, HavingFiltersGroupsAfterAggregation) {
  EXPECT_EQ(Rows("SELECT age, COUNT(*) FROM users GROUP BY age HAVING COUNT(*) > 1"), "25|2");
  // WHERE runs BEFORE grouping and HAVING after, which is the whole reason both
  // exist.
  EXPECT_EQ(Rows("SELECT age, COUNT(*) FROM users WHERE age > 25 "
                 "GROUP BY age ORDER BY age"),
            "30|1;35|1");
}

TEST_F(ExecutorTest, CountDistinct) {
  EXPECT_EQ(Rows("SELECT COUNT(DISTINCT age) FROM users"), "3") << "25, 30, 35";
  EXPECT_EQ(Rows("SELECT COUNT(age) FROM users"), "4") << "25 appears twice";
}

TEST_F(ExecutorTest, AggregatesComposeWithExpressions) {
  EXPECT_EQ(Rows("SELECT COUNT(*) + 1 FROM users"), "6");
  EXPECT_EQ(Rows("SELECT MAX(age) - MIN(age) FROM users"), "10");
  // The same aggregate used twice is computed once, not twice.
  EXPECT_EQ(Rows("SELECT COUNT(*), COUNT(*) FROM users"), "5|5");
}

TEST_F(ExecutorTest, GroupingKeysAppearInTheOutput) {
  EXPECT_EQ(Rows("SELECT name, COUNT(*) FROM users GROUP BY name ORDER BY name"),
            "alice|1;bob|1;carol|1;dave|1;eve|1");
}

// ===========================================================================
// The grouped-query rule. A bare column that is not a grouping key has many
// values per output row, so any choice among them is arbitrary -- which is
// exactly the behaviour that made MySQL's historical default notorious.
// ===========================================================================
TEST_F(ExecutorTest, RejectsBareColumnsInAGroupedQuery) {
  auto result = Run("SELECT name, COUNT(*) FROM users GROUP BY age");
  ASSERT_FALSE(result.ok());
  EXPECT_EQ(result.status().code(), StatusCode::kBindError);
  EXPECT_NE(result.status().message().find("GROUP BY"), std::string_view::npos)
      << result.status().ToString();
}

TEST_F(ExecutorTest, RejectsAggregatesWhereTheyDoNotBelong) {
  // WHERE runs before grouping exists, so it cannot see an aggregate.
  EXPECT_FALSE(Run("SELECT COUNT(*) FROM users WHERE COUNT(*) > 1").ok());
  EXPECT_FALSE(Run("SELECT age, COUNT(*) FROM users GROUP BY COUNT(*)").ok());
  EXPECT_FALSE(Run("SELECT SUM(name) FROM users").ok()) << "SUM needs a number";
  EXPECT_FALSE(Run("SELECT NOSUCHFUNC(age) FROM users").ok());
  EXPECT_FALSE(Run("SELECT SUM(*) FROM users").ok()) << "only COUNT takes *";
}

// ===========================================================================
// Joins. The output row is the left row's columns followed by the right's,
// which is why the binder resolves columns to flat offsets.
// ===========================================================================
TEST_F(ExecutorTest, InnerJoinKeepsOnlyMatchingPairs) {
  EXPECT_EQ(Rows("SELECT users.name, orders.amt FROM users JOIN orders ON users.id = orders.uid"),
            "alice|100;alice|200;bob|50")
      << "carol, dave and eve have no orders; order 13 has no user";
}

TEST_F(ExecutorTest, LeftJoinKeepsUnmatchedLeftRowsPaddedWithNulls) {
  EXPECT_EQ(Rows("SELECT users.name, orders.amt FROM users LEFT JOIN orders "
                 "ON users.id = orders.uid"),
            "alice|100;alice|200;bob|50;carol|NULL;dave|NULL;eve|NULL");
}

TEST_F(ExecutorTest, RightJoinKeepsUnmatchedRightRows) {
  EXPECT_EQ(Rows("SELECT users.name, orders.oid FROM users RIGHT JOIN orders "
                 "ON users.id = orders.uid"),
            "alice|10;alice|11;bob|12;NULL|13")
      << "order 13 belongs to no user and must still appear";
}

TEST_F(ExecutorTest, FullJoinKeepsUnmatchedRowsFromBothSides) {
  EXPECT_EQ(Rows("SELECT users.name, orders.oid FROM users FULL JOIN orders "
                 "ON users.id = orders.uid"),
            "alice|10;alice|11;bob|12;carol|NULL;dave|NULL;eve|NULL;NULL|13");
}

TEST_F(ExecutorTest, CrossJoinIsTheCartesianProduct) {
  EXPECT_EQ(RowCount("SELECT users.id, orders.oid FROM users CROSS JOIN orders"), 20u)
      << "5 users x 4 orders";
  EXPECT_EQ(RowCount("SELECT users.id, orders.oid FROM users, orders"), 20u)
      << "a comma in FROM is a cross join";
}

// An UNKNOWN join condition does not match, exactly as in WHERE. eve's NULL age
// must not join to anything.
TEST_F(ExecutorTest, NullsDoNotJoin) {
  EXPECT_EQ(RowCount("SELECT users.id FROM users JOIN orders ON users.age = orders.amt"), 0u);
  // But a LEFT join still keeps every left row.
  EXPECT_EQ(RowCount("SELECT users.id FROM users LEFT JOIN orders ON users.age = orders.amt"),
            5u);
}

TEST_F(ExecutorTest, JoinsComposeWithWhereAndAggregates) {
  EXPECT_EQ(Rows("SELECT users.name FROM users JOIN orders ON users.id = orders.uid "
                 "WHERE orders.amt > 100"),
            "alice");
  EXPECT_EQ(Rows("SELECT users.name, SUM(orders.amt) FROM users JOIN orders "
                 "ON users.id = orders.uid GROUP BY users.name ORDER BY users.name"),
            "alice|300;bob|50");
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM users JOIN orders ON users.id = orders.uid"), "3");
}

TEST_F(ExecutorTest, JoinsSupportNonEquiConditions) {
  // Something a hash join could not answer, which is why nested-loop came
  // first rather than second.
  //
  // uids are {1, 1, 2, 99}. All five users have id < 99, and user 1 also has
  // id < 2 -- so six pairs.
  EXPECT_EQ(RowCount("SELECT users.id FROM users JOIN orders ON users.id < orders.uid"), 6u);
}

TEST_F(ExecutorTest, AliasesDisambiguateAndSelfJoinsWork) {
  EXPECT_EQ(Rows("SELECT a.name FROM users AS a JOIN users AS b ON a.id = b.id "
                 "WHERE a.id = 1"),
            "alice");
}

TEST_F(ExecutorTest, RejectsAmbiguousAndMissingColumnsInJoins) {
  // `id` exists in neither table under that bare name after the join makes two
  // candidates -- the error names both.
  auto ambiguous = Run("SELECT uid FROM users JOIN orders ON users.id = orders.uid");
  EXPECT_TRUE(ambiguous.ok()) << "uid is unique to orders, so it is not ambiguous";

  auto duplicate = Run("SELECT id FROM users AS a JOIN users AS b ON a.id = b.id");
  ASSERT_FALSE(duplicate.ok());
  EXPECT_NE(duplicate.status().message().find("ambiguous"), std::string_view::npos)
      << duplicate.status().ToString();

  EXPECT_FALSE(Run("SELECT users.nope FROM users JOIN orders ON users.id = orders.uid").ok());
  EXPECT_FALSE(Run("SELECT 1 FROM users JOIN orders ON users.id").ok())
      << "a join condition must be BOOLEAN";
}

TEST_F(ExecutorTest, ThreeWayJoin) {
  // Joins are left-associative: (users JOIN orders) JOIN users again.
  EXPECT_EQ(Rows("SELECT u2.name FROM users JOIN orders ON users.id = orders.uid "
                 "JOIN users AS u2 ON orders.uid = u2.id WHERE orders.amt = 50"),
            "bob");
}

// ===========================================================================
// Regression: a multi-row INSERT with two VARCHAR columns.
//
// Found by typing a realistic statement into slate-cli while 446 tests passed
// and ASan was clean. Every existing test inserted strings ONE ROW PER
// STATEMENT, so nothing exercised several borrowed string_views alive at once.
// ===========================================================================
TEST_F(ExecutorTest, MultiRowInsertWithTwoVarcharColumns) {
  ASSERT_TRUE(Run("CREATE TABLE s (a VARCHAR(32), b VARCHAR(16))").ok());
  ASSERT_TRUE(Run("INSERT INTO s VALUES ('alice','eng'), ('bob','ops')").ok());
  EXPECT_EQ(Rows("SELECT a, b FROM s"), "alice|eng;bob|ops");
}

TEST_F(ExecutorTest, MultiRowInsertWithThreeVarcharColumns) {
  ASSERT_TRUE(Run("CREATE TABLE s3 (a VARCHAR(32), b VARCHAR(16), c VARCHAR(8))").ok());
  ASSERT_TRUE(Run("INSERT INTO s3 VALUES ('one','two','three'), ('four','five','six')").ok());
  EXPECT_EQ(Rows("SELECT a, b, c FROM s3"), "one|two|three;four|five|six");
}

// Fixed columns interleaved with variable ones, which is the layout the CLI hit.
TEST_F(ExecutorTest, MultiRowInsertMixingFixedAndVarcharColumns) {
  ASSERT_TRUE(Run("CREATE TABLE mixed (id INTEGER, name VARCHAR(32), dept VARCHAR(16), n INTEGER)").ok());
  ASSERT_TRUE(Run("INSERT INTO mixed VALUES (1,'alice','eng',10), (2,'bob','ops',20), "
                  "(3,'carol','sales',30)").ok());
  EXPECT_EQ(Rows("SELECT id, name, dept, n FROM mixed ORDER BY id"),
            "1|alice|eng|10;2|bob|ops|20;3|carol|sales|30");
}

// ===========================================================================
// Indexes. An index that is not maintained is WORSE than no index: the planner
// will choose it and return the wrong answer silently.
// ===========================================================================
TEST_F(ExecutorTest, CreateIndexBackfillsExistingRows) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  // Rows that predate the index must still be findable through it.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 3"), "carol");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 1"), "alice");
}

TEST_F(ExecutorTest, ThePlannerChoosesAnIndexWhenOneApplies) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT name FROM users WHERE id = 2");
  ASSERT_TRUE(plan.ok()) << plan.status().ToString();
  EXPECT_NE(plan.value().find("index-scan"), std::string::npos) << plan.value();

  // No index on age, so a scan is correct.
  auto scan_plan = Explain("SELECT name FROM users WHERE age = 25");
  ASSERT_TRUE(scan_plan.ok());
  EXPECT_NE(scan_plan.value().find("(get users)"), std::string::npos) << scan_plan.value();
}

// The Filter stays above the index scan. An index narrows what is examined; it
// does not prove the predicate.
TEST_F(ExecutorTest, IndexScanKeepsTheFilterAbove) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT name FROM users WHERE id = 2 AND age > 100");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("index-scan"), std::string::npos) << plan.value();
  // bob is id 2 but his age is 25, so the filter must still reject him.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 2 AND age > 100"), "");
}

TEST_F(ExecutorTest, IndexIsMaintainedOnInsert) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  ASSERT_TRUE(Run("INSERT INTO users VALUES (100, 'frank', 44)").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 100"), "frank")
      << "a row inserted after the index was created must be findable through it";
}

TEST_F(ExecutorTest, IndexIsMaintainedOnUpdate) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  ASSERT_TRUE(Run("UPDATE users SET id = 42 WHERE name = 'alice'").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 42"), "alice") << "the entry moved";
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 1"), "")
      << "the OLD key must no longer resolve";
}

TEST_F(ExecutorTest, IndexIsMaintainedOnDelete) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  ASSERT_TRUE(Run("DELETE FROM users WHERE id = 2").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 2"), "");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 1"), "alice") << "others unaffected";
}

// The whole point: the index and a scan must agree on every query.
TEST_F(ExecutorTest, IndexedAndUnindexedQueriesAgree) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  ASSERT_TRUE(Run("INSERT INTO users VALUES (6, 'frank', 60)").ok());
  ASSERT_TRUE(Run("DELETE FROM users WHERE id = 4").ok());
  ASSERT_TRUE(Run("UPDATE users SET id = 7 WHERE id = 3").ok());

  for (int id : {1, 2, 3, 4, 5, 6, 7, 99}) {
    const std::string indexed = Rows("SELECT name FROM users WHERE id = " + std::to_string(id));
    // `id + 0` is not a bare column reference, so no index applies -- the same
    // question asked two different ways.
    const std::string scanned =
        Rows("SELECT name FROM users WHERE id + 0 = " + std::to_string(id));
    EXPECT_EQ(indexed, scanned) << "index and scan disagree for id = " << id;
  }
}

// A composite index now serves a PREFIX of its columns, not only a full match.
// (This test previously asserted the opposite -- that a prefix fell back to a
// scan -- which was true until range scans landed. It was rewritten rather than
// deleted, because the prefix case is the more useful half of a composite
// index: an index on (id, age) should serve every query on id.)
TEST_F(ExecutorTest, CompositeIndexServesAPrefixOfItsColumns) {
  ASSERT_TRUE(Run("CREATE INDEX idx_both ON users (id, age)").ok());

  auto full = Explain("SELECT name FROM users WHERE id = 1 AND age = 30");
  ASSERT_TRUE(full.ok());
  EXPECT_NE(full.value().find("index-scan"), std::string::npos) << full.value();
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 1 AND age = 30"), "alice");

  auto prefix = Explain("SELECT name FROM users WHERE id = 1");
  ASSERT_TRUE(prefix.ok());
  EXPECT_NE(prefix.value().find("index-scan"), std::string::npos) << prefix.value();
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 1"), "alice");

  // A prefix match returns every row sharing it, and the filter above still
  // applies the rest of the predicate.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 1 AND age = 99"), "");
}

// OR cannot narrow a lookup: a row satisfying either side could be anywhere in
// the index.
TEST_F(ExecutorTest, OrDoesNotUseAnIndex) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT name FROM users WHERE id = 1 OR id = 2");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("(get users)"), std::string::npos) << plan.value();
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 1 OR id = 2"), "alice;bob");
}

// ===========================================================================
// Range scans. What indexes are mostly actually for.
//
// The scan walks the leaf chain from a seek point and STOPS at the upper bound
// -- the chain is ordered, so nothing past it can qualify. Bounds are compared
// as encoded bytes, which is the guarantee the key codec exists to provide:
// memcmp order equals SQL order, so the scan needs no type knowledge.
// ===========================================================================
class RangeScanTest : public ExecutorTest {
 protected:
  void SetUp() override {
    ExecutorTest::SetUp();
    ASSERT_TRUE(Run("CREATE TABLE nums (n INTEGER, label VARCHAR(16))").ok());
    for (int i = 1; i <= 8; ++i) {
      ASSERT_TRUE(Run("INSERT INTO nums VALUES (" + std::to_string(i) + ", 'v" +
                      std::to_string(i) + "')").ok());
    }
    ASSERT_TRUE(Run("CREATE INDEX idx_n ON nums (n)").ok());
  }
};

TEST_F(RangeScanTest, ThePlannerChoosesARangeScan) {
  auto plan = Explain("SELECT label FROM nums WHERE n > 3");
  ASSERT_TRUE(plan.ok()) << plan.status().ToString();
  EXPECT_NE(plan.value().find("index-scan"), std::string::npos) << plan.value();
}

TEST_F(RangeScanTest, ExclusiveAndInclusiveBoundsDiffer) {
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n > 6"), "7;8");
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n >= 6"), "6;7;8");
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n < 3"), "1;2");
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n <= 3"), "1;2;3");
}

TEST_F(RangeScanTest, TwoSidedRanges) {
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n > 2 AND n < 6"), "3;4;5")
      << "conjuncts on one column merge into a single bound";
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n BETWEEN 3 AND 5"), "3;4;5")
      << "BETWEEN is inclusive on both sides";
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n >= 3 AND n <= 5"), "3;4;5");
}

// `5 < n` means the same as `n > 5`, and flipping the operands must flip the
// operator too.
TEST_F(RangeScanTest, ReversedOperandsFlipTheComparison) {
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE 6 < n"), "7;8");
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE 3 >= n"), "1;2;3");
}

TEST_F(RangeScanTest, EmptyAndFullRanges) {
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n > 100"), "");
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n < 0"), "");
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n > 0"), "1;2;3;4;5;6;7;8");
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n > 4 AND n < 4"), "") << "an empty interval";
}

// The strongest check: the same question asked two ways must agree. `n + 0`
// defeats the index, so one side scans and the other seeks.
TEST_F(RangeScanTest, RangeScanAgreesWithAFullScan) {
  for (int bound = 0; bound <= 9; ++bound) {
    const std::string b = std::to_string(bound);
    EXPECT_EQ(Rows("SELECT n FROM nums WHERE n > " + b),
              Rows("SELECT n FROM nums WHERE n + 0 > " + b))
        << "disagreement at n > " << bound;
    EXPECT_EQ(Rows("SELECT n FROM nums WHERE n <= " + b),
              Rows("SELECT n FROM nums WHERE n + 0 <= " + b))
        << "disagreement at n <= " << bound;
  }
}

TEST_F(RangeScanTest, RangeScanReflectsLaterModifications) {
  ASSERT_TRUE(Run("INSERT INTO nums VALUES (9, 'v9')").ok());
  ASSERT_TRUE(Run("DELETE FROM nums WHERE n = 7").ok());
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n > 6"), "8;9")
      << "the range scan must see maintenance, not a stale index";
}

TEST_F(RangeScanTest, RangeCombinedWithAnUnindexedPredicate) {
  // The filter above the scan still applies -- the index narrows, it does not
  // decide.
  EXPECT_EQ(Rows("SELECT n FROM nums WHERE n > 4 AND label = 'v6'"), "6");
}

// ===========================================================================
// Range scans. A range needs the entries ORDERED, which is exactly what a B+
// tree provides and a hash index does not -- the reason the tree was worth
// building.
// ===========================================================================
TEST_F(ExecutorTest, RangeScanUsesTheIndex) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT name FROM users WHERE id > 2");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("index-scan"), std::string::npos) << plan.value();
}

// Inclusive versus exclusive is the detail that silently returns one row too
// many or too few: Seek lands ON the bound, so `>` must skip the exact match.
TEST_F(ExecutorTest, RangeBoundsRespectInclusivity) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id > 2 ORDER BY id"), "carol;dave;eve");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id >= 2 ORDER BY id"), "bob;carol;dave;eve");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id < 3 ORDER BY id"), "alice;bob");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id <= 3 ORDER BY id"), "alice;bob;carol");
}

TEST_F(ExecutorTest, TwoSidedRanges) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id BETWEEN 2 AND 4 ORDER BY id"),
            "bob;carol;dave");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id > 1 AND id < 4 ORDER BY id"), "bob;carol");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id >= 2 AND id <= 2"), "bob");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id > 4 AND id < 2"), "") << "an empty range";
}

TEST_F(ExecutorTest, RangesAtAndPastTheEdges) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id > 100"), "");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id < 0"), "");
  EXPECT_EQ(RowCount("SELECT name FROM users WHERE id > 0"), 5u);
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id >= 5 ORDER BY id"), "eve")
      << "the last entry, inclusive";
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id > 5"), "")
      << "the last entry, exclusive";
}

// An index on (a, b) serves `a = 1 AND b > 5` because entries are sorted by the
// whole key: a range on b is contiguous only once a is pinned.
TEST_F(ExecutorTest, CompositeIndexSupportsEqualityPrefixPlusRange) {
  ASSERT_TRUE(Run("INSERT INTO users VALUES (6, 'frank', 25)").ok());
  ASSERT_TRUE(Run("CREATE INDEX idx_age_id ON users (age, id)").ok());

  auto plan = Explain("SELECT name FROM users WHERE age = 25 AND id > 2");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("index-scan"), std::string::npos) << plan.value();
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age = 25 AND id > 2 ORDER BY id"),
            "dave;frank");
}

// A range on the SECOND column alone cannot use the index: those entries are
// scattered across every value of the first column.
TEST_F(ExecutorTest, CompositeIndexCannotRangeOnANonLeadingColumn) {
  ASSERT_TRUE(Run("CREATE INDEX idx_age_id ON users (age, id)").ok());
  auto plan = Explain("SELECT name FROM users WHERE id > 2");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("(get users)"), std::string::npos) << plan.value();
  // The answer must still be right, via a scan.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id > 2 ORDER BY id"), "carol;dave;eve");
}

// The strongest check: the same question two ways must agree across ranges too.
TEST_F(ExecutorTest, RangeScansAgreeWithTableScans) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  ASSERT_TRUE(Run("INSERT INTO users VALUES (7, 'grace', 70)").ok());
  ASSERT_TRUE(Run("DELETE FROM users WHERE id = 3").ok());

  for (int bound : {0, 1, 2, 3, 4, 5, 6, 7, 8}) {
    const std::string b = std::to_string(bound);
    EXPECT_EQ(Rows("SELECT name FROM users WHERE id > " + b + " ORDER BY id"),
              Rows("SELECT name FROM users WHERE id + 0 > " + b + " ORDER BY id"))
        << "index and scan disagree for id > " << bound;
    EXPECT_EQ(Rows("SELECT name FROM users WHERE id <= " + b + " ORDER BY id"),
              Rows("SELECT name FROM users WHERE id + 0 <= " + b + " ORDER BY id"))
        << "index and scan disagree for id <= " << bound;
  }
}

// ===========================================================================
// ORDER BY served by an index.
//
// Sort is a BLOCKING operator -- it buffers every input row before emitting the
// first -- so removing it turns `ORDER BY id LIMIT 10` from "read and sort the
// whole table" into "read ten rows".
// ===========================================================================
TEST_F(ExecutorTest, IndexOrderRemovesTheSort) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT name FROM users WHERE id > 2 ORDER BY id");
  ASSERT_TRUE(plan.ok());
  EXPECT_EQ(plan.value().find("sort"), std::string::npos)
      << "the range scan already emits rows in key order: " << plan.value();
  // The order must actually be right, not merely unsorted.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id > 2 ORDER BY id"), "carol;dave;eve");
}

TEST_F(ExecutorTest, OrderByWithLimitChoosesAnIndex) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT name FROM users ORDER BY id LIMIT 3");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("index-scan"), std::string::npos) << plan.value();
  EXPECT_EQ(plan.value().find("sort"), std::string::npos) << plan.value();
  EXPECT_EQ(Rows("SELECT name FROM users ORDER BY id LIMIT 3"), "alice;bob;carol");
}

// DESC is served by a REVERSE index walk. (This test previously asserted the
// Sort stayed, which was true until reverse iteration existed.)
TEST_F(ExecutorTest, DescendingOrderUsesAReverseIndexScan) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT name FROM users ORDER BY id DESC LIMIT 3");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("desc"), std::string::npos) << plan.value();
  EXPECT_EQ(plan.value().find("sort"), std::string::npos) << plan.value();
  EXPECT_EQ(Rows("SELECT name FROM users ORDER BY id DESC LIMIT 3"), "eve;dave;carol");
}

// An index walk goes forwards or backwards, not both, so mixed directions
// cannot be served by one scan.
TEST_F(ExecutorTest, MixedOrderDirectionsKeepTheSort) {
  ASSERT_TRUE(Run("CREATE INDEX idx_both ON users (id, age)").ok());
  auto plan = Explain("SELECT name FROM users ORDER BY id ASC, age DESC LIMIT 3");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("sort"), std::string::npos) << plan.value();
}

// Ordering by a column the index does not lead with must keep the Sort.
TEST_F(ExecutorTest, OrderByANonIndexedColumnKeepsTheSort) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT name FROM users WHERE id > 1 ORDER BY age");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("sort"), std::string::npos) << plan.value();
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id > 1 ORDER BY age"),
            "eve;bob;dave;carol") << "NULLs first ascending";
}

// A composite index provides the order for a PREFIX of its columns.
TEST_F(ExecutorTest, CompositeIndexProvidesPrefixOrder) {
  ASSERT_TRUE(Run("CREATE INDEX idx_age_id ON users (age, id)").ok());
  auto plan = Explain("SELECT name FROM users ORDER BY age LIMIT 2");
  ASSERT_TRUE(plan.ok());
  EXPECT_EQ(plan.value().find("sort"), std::string::npos) << plan.value();

  // Ordering by the SECOND column alone is not the index's order.
  auto second = Explain("SELECT name FROM users ORDER BY id LIMIT 2");
  ASSERT_TRUE(second.ok());
  EXPECT_NE(second.value().find("sort"), std::string::npos) << second.value();
}

// The results must match whether or not the index supplied the order.
TEST_F(ExecutorTest, IndexOrderedAndSortedResultsAgree) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  ASSERT_TRUE(Run("INSERT INTO users VALUES (6, 'frank', 60)").ok());
  ASSERT_TRUE(Run("DELETE FROM users WHERE id = 2").ok());

  for (int limit : {1, 3, 5, 10}) {
    const std::string l = std::to_string(limit);
    EXPECT_EQ(Rows("SELECT name FROM users ORDER BY id LIMIT " + l),
              Rows("SELECT name FROM users ORDER BY id + 0 LIMIT " + l))
        << "index order and sort order disagree at LIMIT " << limit;
  }
}

// A descending range walks from the upper bound down, mirroring the ascending
// case rather than reversing its output -- reversing would mean buffering
// everything, which is the cost this avoids.
TEST_F(ExecutorTest, DescendingRangeScans) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id > 2 ORDER BY id DESC"), "eve;dave;carol");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id < 4 ORDER BY id DESC"), "carol;bob;alice");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id BETWEEN 2 AND 4 ORDER BY id DESC"),
            "dave;carol;bob");
  // The exclusive-bound rule mirrors: SeekLast lands ON the bound, so `< 4`
  // must skip id 4.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id <= 4 ORDER BY id DESC"),
            "dave;carol;bob;alice");
}

TEST_F(ExecutorTest, DescendingAndAscendingResultsAreMirrors) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  ASSERT_TRUE(Run("INSERT INTO users VALUES (6, 'frank', 60)").ok());
  ASSERT_TRUE(Run("DELETE FROM users WHERE id = 3").ok());

  auto forward = Run("SELECT name FROM users ORDER BY id");
  auto backward = Run("SELECT name FROM users ORDER BY id DESC");
  ASSERT_TRUE(forward.ok() && backward.ok());
  ASSERT_EQ(forward.value().rows.size(), backward.value().rows.size());

  const size_t count = forward.value().rows.size();
  for (size_t i = 0; i < count; ++i) {
    EXPECT_EQ(forward.value().rows[i].values[0].ToString(),
              backward.value().rows[count - 1 - i].values[0].ToString())
        << "descending is not the exact reverse of ascending at position " << i;
  }
}

// ===========================================================================
// String concatenation. `||` produces a string that exists nowhere else -- not
// in a page, not in the plan, not in the input row -- so it needs an owner that
// outlives the returned Value. The caller supplies one, because only the caller
// knows how long the result must live.
// ===========================================================================
TEST_F(ExecutorTest, Concatenation) {
  EXPECT_EQ(Rows("SELECT name || '!' FROM users WHERE id = 1"), "alice!");
  EXPECT_EQ(Rows("SELECT 'x' || 'y'"), "xy");
  // Chained: the intermediate result must survive to feed the next operator.
  EXPECT_EQ(Rows("SELECT name || '-' || name FROM users WHERE id = 2"), "bob-bob");
}

// NULL || anything is NULL. Treating it as an empty string is a common and
// wrong shortcut: it silently turns a missing value into a present one.
TEST_F(ExecutorTest, ConcatenationWithNullIsNull) {
  EXPECT_EQ(Rows("SELECT name || NULL FROM users WHERE id = 1"), "NULL");
  EXPECT_EQ(Rows("SELECT NULL || name FROM users WHERE id = 1"), "NULL");
}

// Every row's result must be its own, not a view onto a buffer the next row
// overwrites -- the failure mode that corrupted multi-row inserts.
TEST_F(ExecutorTest, ConcatenatedStringsSurviveAcrossRows) {
  EXPECT_EQ(Rows("SELECT name || '.' FROM users ORDER BY id"),
            "alice.;bob.;carol.;dave.;eve.");
}

TEST_F(ExecutorTest, ConcatenationInAPredicate) {
  EXPECT_EQ(Rows("SELECT id FROM users WHERE name || '' = 'bob'"), "2");
}

// ===========================================================================
// LIKE. Previously exact-match only, which is worse than unimplemented: a
// pattern query returned a plausible empty result instead of an error.
// ===========================================================================
TEST_F(ExecutorTest, LikePatterns) {
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name LIKE 'a%' ORDER BY name"), "alice");
  // alice, dave and eve all end in 'e'; bob and carol both contain 'o'.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name LIKE '%e' ORDER BY name"),
            "alice;dave;eve");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name LIKE '%o%' ORDER BY name"), "bob;carol");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name LIKE 'bob'"), "bob");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name LIKE 'nomatch%'"), "");
}

TEST_F(ExecutorTest, LikeUnderscoreMatchesExactlyOneCharacter) {
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name LIKE 'b_b'"), "bob");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name LIKE 'b_'"), "")
      << "underscore is exactly one character, not zero or more";
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name LIKE '_ve'"), "eve");
}

TEST_F(ExecutorTest, LikeEdgeCases) {
  // A bare `%` matches everything including the empty string; NULL still does
  // not match, because NULL LIKE anything is UNKNOWN.
  EXPECT_EQ(RowCount("SELECT name FROM users WHERE name LIKE '%'"), 5u);
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name LIKE ''"), "");
  EXPECT_EQ(Rows("SELECT id FROM users WHERE name LIKE NULL"), "");
  // Consecutive wildcards must not multiply the work or change the answer.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name LIKE '%%%e%%%' ORDER BY name"),
            "alice;dave;eve");
}

// The classic exponential-blowup pattern. Naive recursive matching takes
// effectively forever here; the iterative single-backtrack version does not.
TEST_F(ExecutorTest, LikeHandlesPathologicalPatterns) {
  ASSERT_TRUE(Run("CREATE TABLE longtext (s VARCHAR(128))").ok());
  ASSERT_TRUE(Run("INSERT INTO longtext VALUES ('" + std::string(60, 'a') + "b')").ok());

  const auto start = std::chrono::steady_clock::now();
  // Matches: every %a% can be satisfied.
  EXPECT_EQ(RowCount("SELECT s FROM longtext WHERE s LIKE '%a%a%a%a%a%a%a%b'"), 1u);
  // Does NOT match: forces the backtracking path to exhaust every option.
  EXPECT_EQ(RowCount("SELECT s FROM longtext WHERE s LIKE '%a%a%a%a%a%a%a%c'"), 0u);
  const auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 1000)
      << "LIKE matching is not linear; a user can type this pattern";
}

// ===========================================================================
// Subqueries. One that does not read the outer row is evaluated ONCE and its
// result reused -- running it per row would give the same answer at N times the
// cost.
// ===========================================================================
TEST_F(ExecutorTest, InSubquery) {
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id IN (SELECT uid FROM orders) ORDER BY id"),
            "alice;bob");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id IN "
                 "(SELECT uid FROM orders WHERE amt > 100)"),
            "alice");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id IN (SELECT uid FROM orders WHERE amt > 999)"),
            "") << "an empty subquery matches nothing";
}

// ===========================================================================
// The NULL rule for NOT IN, which is the most surprising thing about it: a NULL
// in the subquery's result makes every non-match UNKNOWN rather than FALSE,
// because the NULL might have been the match. So NOT IN returns NOTHING.
//
// This silently empties a result set in production and is worth a test of its
// own rather than a line in a bigger one.
// ===========================================================================
TEST_F(ExecutorTest, NotInSubqueryWithNullsMatchesNothing) {
  // orders.uid 99 exists; no user has it. Without NULLs, NOT IN works normally.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id NOT IN (SELECT uid FROM orders) "
                 "ORDER BY id"),
            "carol;dave;eve");

  ASSERT_TRUE(Run("INSERT INTO orders VALUES (14, NULL, 5)").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id NOT IN (SELECT uid FROM orders)"), "")
      << "a NULL in the subquery makes NOT IN match nothing at all";
  // IN is unaffected: a match is still a match.
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id IN (SELECT uid FROM orders) ORDER BY id"),
            "alice;bob");
}

TEST_F(ExecutorTest, ExistsSubquery) {
  EXPECT_EQ(RowCount("SELECT name FROM users WHERE EXISTS (SELECT uid FROM orders)"), 5u)
      << "EXISTS is about the subquery having any row at all, not about the outer row";
  EXPECT_EQ(RowCount("SELECT name FROM users WHERE EXISTS "
                     "(SELECT uid FROM orders WHERE amt > 999)"),
            0u);
}

TEST_F(ExecutorTest, ScalarSubquery) {
  EXPECT_EQ(Rows("SELECT (SELECT COUNT(*) FROM orders) FROM users WHERE id = 1"), "4");
  // Over no rows a scalar subquery is NULL, not an error.
  EXPECT_EQ(Rows("SELECT (SELECT uid FROM orders WHERE amt > 999) FROM users WHERE id = 1"),
            "NULL");
}

// A subquery used to print as nothing at all, leaving a filter with no condition.
TEST_F(ExecutorTest, ExplainShowsSubqueries) {
  for (const auto& [sql, expected] : std::vector<std::pair<std::string, std::string>>{
           {"SELECT name FROM users WHERE id IN (SELECT id FROM users)", "(in-subquery #"},
           {"SELECT name FROM users WHERE id NOT IN (SELECT id FROM users)", "(not-in-subquery #"},
           {"SELECT name FROM users WHERE EXISTS (SELECT id FROM users)", "(exists ("},
           {"SELECT name FROM users WHERE id = (SELECT MAX(id) FROM users)", "(subquery ("},
       }) {
    auto plan = Explain(sql);
    ASSERT_TRUE(plan.ok()) << sql << ": " << plan.status().ToString();
    const size_t at = plan.value().find(expected);
    ASSERT_NE(at, std::string::npos) << sql << "\n" << plan.value();
    EXPECT_NE(plan.value().find("(get users)", at), std::string::npos)
        << "the inner plan is missing: " << plan.value();
  }
}

TEST_F(ExecutorTest, SubqueryCardinalityIsChecked) {
  // A subquery used as a value must return one column.
  auto two_columns = Run("SELECT name FROM users WHERE id IN (SELECT uid, amt FROM orders)");
  EXPECT_FALSE(two_columns.ok());
  EXPECT_EQ(two_columns.status().code(), StatusCode::kBindError);
}

// The inner query's names resolve against its OWN from clause first, and only
// then against the query around it.
TEST_F(ExecutorTest, CorrelatedSubqueriesReadTheOuterRow) {
  EXPECT_EQ(Rows("SELECT name FROM users WHERE EXISTS "
                 "(SELECT 1 FROM orders WHERE uid = users.id AND amt > 100)"),
            "alice");
  EXPECT_EQ(Rows("SELECT name FROM users u WHERE id = "
                 "(SELECT MAX(id) FROM users WHERE id = u.id AND id < 3) ORDER BY id"),
            "alice;bob");
  auto missing = Run("SELECT name FROM users WHERE id IN (SELECT uid FROM orders WHERE nope = 1)");
  EXPECT_EQ(missing.status().code(), StatusCode::kBindError);
}

TEST_F(ExecutorTest, SubqueriesComposeWithOtherClauses) {
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id IN (SELECT uid FROM orders) "
                 "AND age > 25 ORDER BY id"),
            "alice");
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM users WHERE id IN (SELECT uid FROM orders)"), "2");
}

// ===========================================================================
// INSERT ... SELECT
// ===========================================================================
TEST_F(ExecutorTest, InsertFromSelect) {
  ASSERT_TRUE(Run("CREATE TABLE copy (id INTEGER, name VARCHAR(64), age INTEGER)").ok());
  auto result = Run("INSERT INTO copy SELECT id, name, age FROM users WHERE age > 25");
  ASSERT_TRUE(result.ok()) << result.status().ToString();
  EXPECT_EQ(result.value().rows_affected, 2u) << "alice (30) and carol (35)";
  EXPECT_EQ(Rows("SELECT name FROM copy ORDER BY id"), "alice;carol");
}

// `INSERT INTO t (b, a) SELECT x, y` maps the query's FIRST column to the
// table's SECOND -- position in the column list, not in the schema.
TEST_F(ExecutorTest, InsertFromSelectRespectsTheColumnList) {
  ASSERT_TRUE(Run("CREATE TABLE copy (id INTEGER, name VARCHAR(64), age INTEGER)").ok());
  ASSERT_TRUE(Run("INSERT INTO copy (name, id) SELECT name, id FROM users WHERE id = 1").ok());
  EXPECT_EQ(Rows("SELECT id, name FROM copy"), "1|alice");
  EXPECT_EQ(Rows("SELECT age FROM copy"), "NULL") << "unmentioned columns are NULL";
}

// ===========================================================================
// The Halloween Problem in its INSERT form. `INSERT INTO t SELECT ... FROM t`
// must read the table AS IT WAS, not as it is becoming -- otherwise each
// inserted row feeds the scan and the statement never terminates.
// ===========================================================================
TEST_F(ExecutorTest, InsertFromSelectOnTheSameTableTerminates) {
  const size_t before = RowCount("SELECT id FROM users");
  auto result = Run("INSERT INTO users SELECT id, name, age FROM users");
  ASSERT_TRUE(result.ok()) << result.status().ToString();
  EXPECT_EQ(result.value().rows_affected, before)
      << "a self-insert must copy each original row exactly once";
  EXPECT_EQ(RowCount("SELECT id FROM users"), before * 2);
}

TEST_F(ExecutorTest, InsertFromSelectChecksArityAndConstraints) {
  ASSERT_TRUE(Run("CREATE TABLE copy (id INTEGER, name VARCHAR(64), age INTEGER)").ok());

  auto too_few = Run("INSERT INTO copy SELECT id FROM users");
  EXPECT_FALSE(too_few.ok()) << "arity is checked at bind time, before any row is written";
  EXPECT_EQ(too_few.status().code(), StatusCode::kBindError);

  // users.id is NOT NULL, so a SELECT supplying NULL for it must fail.
  ASSERT_TRUE(Run("CREATE TABLE nullable (a INTEGER)").ok());
  ASSERT_TRUE(Run("INSERT INTO nullable VALUES (NULL)").ok());
  auto violates = Run("INSERT INTO users (id) SELECT a FROM nullable");
  EXPECT_FALSE(violates.ok());
}

// The source is bound in a fresh scope, so its names resolve against its own
// FROM clause rather than the target table's.
TEST_F(ExecutorTest, InsertFromSelectResolvesNamesInTheSourceScope) {
  ASSERT_TRUE(Run("CREATE TABLE copy (id INTEGER, name VARCHAR(64), age INTEGER)").ok());
  auto unknown = Run("INSERT INTO copy SELECT nosuchcolumn, name, age FROM users");
  EXPECT_FALSE(unknown.ok());
  EXPECT_EQ(unknown.status().code(), StatusCode::kBindError);
}

TEST_F(ExecutorTest, InsertFromSelectMaintainsIndexes) {
  ASSERT_TRUE(Run("CREATE TABLE copy (id INTEGER, name VARCHAR(64), age INTEGER)").ok());
  ASSERT_TRUE(Run("CREATE INDEX idx_copy ON copy (id)").ok());
  ASSERT_TRUE(Run("INSERT INTO copy SELECT id, name, age FROM users WHERE id = 2").ok());
  EXPECT_EQ(Rows("SELECT name FROM copy WHERE id = 2"), "bob")
      << "rows inserted from a SELECT must be findable through the index";
}

// ===========================================================================
// Index-only scans: when the index contains every column the query needs, the
// heap row is never fetched. That removes one random page read PER ROW, which
// is most of what a non-covering index scan costs -- and is the reason a
// "covering index" is worth adding columns for.
// ===========================================================================
TEST_F(ExecutorTest, IndexOnlyScanWhenTheIndexCoversTheQuery) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT id FROM users WHERE id = 2");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("index-only"), std::string::npos) << plan.value();
  EXPECT_EQ(Rows("SELECT id FROM users WHERE id = 2"), "2")
      << "the value must come back correctly from the key alone";
}

// A column outside the index forces the heap fetch.
TEST_F(ExecutorTest, NotIndexOnlyWhenAColumnIsMissingFromTheIndex) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT name FROM users WHERE id = 2");
  ASSERT_TRUE(plan.ok());
  EXPECT_EQ(plan.value().find("index-only"), std::string::npos)
      << "name is not in the index: " << plan.value();
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 2"), "bob");
}

// Covering requires every referenced column, not just the ones in the SELECT
// list -- WHERE and ORDER BY count too.
TEST_F(ExecutorTest, IndexOnlyConsidersWhereAndOrderByColumns) {
  ASSERT_TRUE(Run("CREATE INDEX idx_both ON users (id, age)").ok());

  // An equality on the LEADING column, projecting the second: covered, because
  // both are in the index. (`WHERE age = 25` alone would not use this index at
  // all -- age is not the leading column, so those entries are scattered.)
  auto covered = Explain("SELECT age FROM users WHERE id = 1");
  ASSERT_TRUE(covered.ok());
  EXPECT_NE(covered.value().find("index-only"), std::string::npos) << covered.value();

  // `name` appears only in ORDER BY and is still enough to break covering.
  auto not_covered = Explain("SELECT id FROM users WHERE id = 1 ORDER BY name");
  ASSERT_TRUE(not_covered.ok());
  EXPECT_EQ(not_covered.value().find("index-only"), std::string::npos) << not_covered.value();
}

// `SELECT *` references every column, which is why it is almost never served
// by an index-only scan.
TEST_F(ExecutorTest, SelectStarIsNotIndexOnly) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT * FROM users WHERE id = 1");
  ASSERT_TRUE(plan.ok());
  EXPECT_EQ(plan.value().find("index-only"), std::string::npos) << plan.value();
}

// COUNT(*) references no particular column, so ANY index covers it -- and it is
// one of the biggest wins index-only scans offer, since counting never needs to
// touch a row at all.
TEST_F(ExecutorTest, CountStarIsIndexOnly) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  auto plan = Explain("SELECT COUNT(*) FROM users WHERE id > 1");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("index-only"), std::string::npos) << plan.value();
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM users WHERE id > 1"), "4");
}

// ===========================================================================
// The dangerous direction: an aggregate over a column the index does NOT hold
// must not be index-only. Missing that produces a wrong answer, not a slow
// query -- the whole reason the covering check reads the BOUND plan rather than
// re-walking the AST, where an unrecognised syntactic form would go unnoticed.
// ===========================================================================
TEST_F(ExecutorTest, AggregateOverANonIndexedColumnIsNotIndexOnly) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());

  auto covered = Explain("SELECT SUM(id) FROM users WHERE id > 0");
  ASSERT_TRUE(covered.ok());
  EXPECT_NE(covered.value().find("index-only"), std::string::npos) << covered.value();

  auto not_covered = Explain("SELECT SUM(age) FROM users WHERE id > 0");
  ASSERT_TRUE(not_covered.ok());
  EXPECT_EQ(not_covered.value().find("index-only"), std::string::npos)
      << "age is not in the index: " << not_covered.value();
  // And the answer must be right either way.
  EXPECT_EQ(Rows("SELECT SUM(age) FROM users WHERE id > 0"), "115");
  EXPECT_EQ(Rows("SELECT SUM(id) FROM users WHERE id > 0"), "15");
}

TEST_F(ExecutorTest, GroupByKeysCountTowardsCovering) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());

  auto covered = Explain("SELECT id, COUNT(*) FROM users WHERE id > 0 GROUP BY id");
  ASSERT_TRUE(covered.ok());
  EXPECT_NE(covered.value().find("index-only"), std::string::npos) << covered.value();

  // Grouping by a column outside the index breaks covering.
  auto not_covered = Explain("SELECT name, COUNT(*) FROM users WHERE id > 0 GROUP BY name");
  ASSERT_TRUE(not_covered.ok());
  EXPECT_EQ(not_covered.value().find("index-only"), std::string::npos) << not_covered.value();
  EXPECT_EQ(Rows("SELECT name, COUNT(*) FROM users WHERE id > 0 GROUP BY name "
                 "ORDER BY name"),
            "alice|1;bob|1;carol|1;dave|1;eve|1");
}

// Aggregate results computed with and without the heap must agree exactly.
TEST_F(ExecutorTest, IndexOnlyAggregatesMatchHeapAggregates) {
  ASSERT_TRUE(Run("CREATE INDEX idx_uid ON users (id)").ok());
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM users WHERE id > 2"),
            Rows("SELECT COUNT(*) FROM users WHERE id + 0 > 2"));
  EXPECT_EQ(Rows("SELECT SUM(id), MIN(id), MAX(id) FROM users WHERE id > 1"),
            Rows("SELECT SUM(id), MIN(id), MAX(id) FROM users WHERE id + 0 > 1"));
}

// The results must be identical whether or not the heap was touched.
TEST_F(ExecutorTest, IndexOnlyResultsMatchHeapResults) {
  ASSERT_TRUE(Run("CREATE INDEX idx_both ON users (id, age)").ok());
  for (int bound : {0, 2, 4, 6}) {
    const std::string b = std::to_string(bound);
    EXPECT_EQ(Rows("SELECT id FROM users WHERE id > " + b + " ORDER BY id"),
              Rows("SELECT id FROM users WHERE id + 0 > " + b + " ORDER BY id"))
        << "index-only and heap results differ for id > " << bound;
  }
}

// Strings decoded from a key must be owned by the row, not by the temporary
// buffer DecodeKey wrote into.
TEST_F(ExecutorTest, IndexOnlyStringsSurviveAcrossRows) {
  ASSERT_TRUE(Run("CREATE INDEX idx_name ON users (name)").ok());
  auto plan = Explain("SELECT name FROM users WHERE name > 'a'");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("index-only"), std::string::npos) << plan.value();
  EXPECT_EQ(Rows("SELECT name FROM users WHERE name > 'a' ORDER BY name"),
            "alice;bob;carol;dave;eve");
}

// ===========================================================================
// Hash join. Build on the right, probe with the left: O(n + m) instead of
// nested-loop's O(n * m). For two 10,000-row tables that is 20,000 operations
// against 100,000,000.
//
// The critical property is not speed but EQUIVALENCE -- the two algorithms must
// return identical results, or the optimiser's choice becomes visible to the
// user as a wrong answer.
// ===========================================================================
TEST_F(ExecutorTest, HashJoinMatchesNestedLoopForEveryJoinType) {
  // `users.id = orders.uid` is an equijoin and takes the hash path.
  // `users.id + 0 = orders.uid` is not, and falls back to nested loops -- so
  // each pair below runs the same question through both algorithms.
  struct Case {
    const char* hashed;
    const char* looped;
  };
  const Case cases[] = {
      {"SELECT users.name, orders.amt FROM users JOIN orders ON users.id = orders.uid",
       "SELECT users.name, orders.amt FROM users JOIN orders ON users.id + 0 = orders.uid"},
      {"SELECT users.name, orders.amt FROM users LEFT JOIN orders ON users.id = orders.uid",
       "SELECT users.name, orders.amt FROM users LEFT JOIN orders ON users.id + 0 = orders.uid"},
      {"SELECT users.name, orders.oid FROM users RIGHT JOIN orders ON users.id = orders.uid",
       "SELECT users.name, orders.oid FROM users RIGHT JOIN orders ON users.id + 0 = orders.uid"},
      {"SELECT users.name, orders.oid FROM users FULL JOIN orders ON users.id = orders.uid",
       "SELECT users.name, orders.oid FROM users FULL JOIN orders ON users.id + 0 = orders.uid"},
  };
  for (const Case& c : cases) {
    auto hashed = Run(c.hashed);
    auto looped = Run(c.looped);
    ASSERT_TRUE(hashed.ok()) << c.hashed << ": " << hashed.status().ToString();
    ASSERT_TRUE(looped.ok()) << c.looped << ": " << looped.status().ToString();
    EXPECT_EQ(hashed.value().rows.size(), looped.value().rows.size())
        << "hash join and nested loop disagree on row count: " << c.hashed;
  }
}

// Correctness tests cannot tell the two algorithms apart -- both produce
// identical results by definition, and a mutation forcing nested loops passes
// every one of them. This is the only test that proves the hash path runs.
TEST_F(ExecutorTest, HashJoinIsActuallySelectedForEquijoins) {
  auto hashed = Run("SELECT users.id FROM users JOIN orders ON users.id = orders.uid");
  ASSERT_TRUE(hashed.ok());
  EXPECT_EQ(hashed.value().join_algorithm, JoinAlgorithm::kHash);

  auto looped = Run("SELECT users.id FROM users JOIN orders ON users.id < orders.uid");
  ASSERT_TRUE(looped.ok());
  EXPECT_EQ(looped.value().join_algorithm, JoinAlgorithm::kNestedLoop)
      << "an inequality has no key to hash on";

  auto same_side = Run("SELECT users.id FROM users JOIN orders ON users.id = users.age");
  ASSERT_TRUE(same_side.ok());
  EXPECT_EQ(same_side.value().join_algorithm, JoinAlgorithm::kNestedLoop)
      << "a.x = a.y is a filter on one input, not a join key";
}

TEST_F(ExecutorTest, HashJoinProducesTheSameRows) {
  EXPECT_EQ(Rows("SELECT users.name, orders.amt FROM users JOIN orders "
                 "ON users.id = orders.uid"),
            "alice|100;alice|200;bob|50");
  EXPECT_EQ(Rows("SELECT users.name, orders.amt FROM users LEFT JOIN orders "
                 "ON users.id = orders.uid"),
            "alice|100;alice|200;bob|50;carol|NULL;dave|NULL;eve|NULL");
  EXPECT_EQ(Rows("SELECT users.name, orders.oid FROM users RIGHT JOIN orders "
                 "ON users.id = orders.uid"),
            "alice|10;alice|11;bob|12;NULL|13");
}

// A NULL key matches nothing, not even another NULL. Those rows are excluded
// from the hash table entirely and can appear only through outer padding.
TEST_F(ExecutorTest, HashJoinNullKeysMatchNothing) {
  ASSERT_TRUE(Run("INSERT INTO orders VALUES (20, NULL, 1)").ok());
  EXPECT_EQ(RowCount("SELECT users.id FROM users JOIN orders ON users.id = orders.uid"), 3u)
      << "the NULL-keyed order must not join to anything";
  // But a RIGHT join still keeps it, padded.
  EXPECT_EQ(RowCount("SELECT users.id FROM users RIGHT JOIN orders "
                     "ON users.id = orders.uid"),
            5u);
}

// Several rows sharing a key must all be emitted -- the bucket, not just its
// first entry.
TEST_F(ExecutorTest, HashJoinEmitsEveryMatchInABucket) {
  ASSERT_TRUE(Run("INSERT INTO orders VALUES (21, 1, 999)").ok());
  EXPECT_EQ(RowCount("SELECT orders.oid FROM users JOIN orders ON users.id = orders.uid "
                     "WHERE users.id = 1"),
            3u) << "alice now has three orders";
}

// A multi-column equijoin hashes on both keys.
TEST_F(ExecutorTest, HashJoinWithCompositeKeys) {
  ASSERT_TRUE(Run("CREATE TABLE pairs (a INTEGER, b INTEGER)").ok());
  ASSERT_TRUE(Run("INSERT INTO pairs VALUES (1, 30), (2, 99)").ok());
  EXPECT_EQ(Rows("SELECT users.name FROM users JOIN pairs "
                 "ON users.id = pairs.a AND users.age = pairs.b"),
            "alice") << "only alice matches on both id and age";
}

// An inequality has no key to hash on, so nested loops must still run -- and
// still be correct.
TEST_F(ExecutorTest, InequalityJoinsStillUseNestedLoops) {
  EXPECT_EQ(RowCount("SELECT users.id FROM users JOIN orders ON users.id < orders.uid"), 6u);
  // A condition mixing both sides on one side of the equals has no usable key.
  EXPECT_TRUE(Run("SELECT users.id FROM users JOIN orders "
                  "ON users.id + orders.amt = 101").ok());
}

// `a.x = a.y` is a filter on one input, not a join key. Hashing on it would
// build a table keyed by a value the other side never produces.
TEST_F(ExecutorTest, SameSideEqualityIsNotAJoinKey) {
  EXPECT_TRUE(Run("SELECT users.id FROM users JOIN orders ON users.id = users.age").ok());
  EXPECT_EQ(Rows("SELECT users.name FROM users JOIN orders ON users.id = users.age"), "")
      << "no user has id equal to age";
}

// ===========================================================================
// Non-unique indexes. `CREATE INDEX` without UNIQUE must accept duplicates.
//
// Every earlier index test used a column whose values happened to be distinct,
// so a plain index that enforced uniqueness passed all of them.
// ===========================================================================
TEST_F(ExecutorTest, PlainIndexBackfillsDuplicateValues) {
  // bob and dave are both 25; eve's age is NULL.
  const auto created = Run("CREATE INDEX idx_age ON users (age)");
  ASSERT_TRUE(created.ok()) << created.status().ToString();

  auto plan = Explain("SELECT name FROM users WHERE age = 25");
  ASSERT_TRUE(plan.ok());
  EXPECT_NE(plan.value().find("index-scan"), std::string::npos) << plan.value();
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age = 25"), "bob;dave")
      << "an equality on a non-unique index must return every match, not the first";
}

TEST_F(ExecutorTest, PlainIndexAcceptsDuplicatesInsertedLater) {
  ASSERT_TRUE(Run("CREATE INDEX idx_name ON users (name)").ok());
  ASSERT_TRUE(Run("INSERT INTO users VALUES (6, 'alice', 61), (7, 'alice', 62)").ok());
  EXPECT_EQ(Rows("SELECT id FROM users WHERE name = 'alice'"), "1;6;7");
}

// The entry removed must be the one for THAT row, not whichever shares its key.
TEST_F(ExecutorTest, ChangingOneDuplicateLeavesTheOthersIndexed) {
  ASSERT_TRUE(Run("CREATE INDEX idx_age ON users (age)").ok());
  ASSERT_TRUE(Run("INSERT INTO users VALUES (6, 'frank', 25)").ok());

  ASSERT_TRUE(Run("DELETE FROM users WHERE name = 'dave'").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age = 25"), "bob;frank");

  ASSERT_TRUE(Run("UPDATE users SET age = 26 WHERE name = 'bob'").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age = 25"), "frank");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age = 26"), "bob");
}

// A bound must admit or reject a value's duplicates together.
TEST_F(ExecutorTest, RangeBoundsTreatDuplicatesAsOneValue) {
  ASSERT_TRUE(Run("CREATE INDEX idx_age ON users (age)").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age <= 25"), "bob;dave");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age < 25"), "");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age >= 25"), "bob;dave;alice;carol");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age > 25"), "alice;carol");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age BETWEEN 25 AND 30"), "bob;dave;alice");
}

// The same rule one level up: a bound on the leading column of a composite
// index covers every entry sharing that value.
TEST_F(ExecutorTest, InclusiveUpperBoundOnACompositePrefix) {
  ASSERT_TRUE(Run("CREATE INDEX idx_both ON users (id, age)").ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id <= 2"), "alice;bob");
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id BETWEEN 2 AND 3"), "bob;carol");
}

TEST_F(ExecutorTest, OrderedWalksEmitEveryDuplicateAndNull) {
  ASSERT_TRUE(Run("INSERT INTO users (id, name) VALUES (6, 'frank')").ok());   // a second NULL age
  ASSERT_TRUE(Run("CREATE INDEX idx_age ON users (age)").ok());
  auto plan = Explain("SELECT name, age FROM users ORDER BY age LIMIT 10");
  ASSERT_TRUE(plan.ok());
  ASSERT_NE(plan.value().find("index-scan"), std::string::npos) << plan.value();

  EXPECT_EQ(Rows("SELECT name, age FROM users ORDER BY age LIMIT 10"),
            "eve|NULL;frank|NULL;bob|25;dave|25;alice|30;carol|35");
  EXPECT_EQ(Rows("SELECT name, age FROM users ORDER BY age DESC LIMIT 10"),
            "carol|35;alice|30;dave|25;bob|25;frank|NULL;eve|NULL");
}

// Index-only rows are decoded from the key, which now carries a RID suffix the
// decoder must not mistake for data.
TEST_F(ExecutorTest, IndexOnlyScanOverDuplicates) {
  ASSERT_TRUE(Run("CREATE INDEX idx_age ON users (age)").ok());
  auto plan = Explain("SELECT age FROM users WHERE age = 25");
  ASSERT_TRUE(plan.ok());
  ASSERT_NE(plan.value().find("index-only"), std::string::npos) << plan.value();
  EXPECT_EQ(Rows("SELECT age FROM users WHERE age = 25"), "25;25");
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM users WHERE age = 25"), "2");
}

TEST_F(ExecutorTest, UniqueIndexStillRejectsDuplicates) {
  ASSERT_TRUE(Run("CREATE UNIQUE INDEX idx_uid ON users (id)").ok());
  const auto duplicate = Run("INSERT INTO users VALUES (1, 'impostor', 1)");
  ASSERT_FALSE(duplicate.ok());
  EXPECT_EQ(duplicate.status().code(), StatusCode::kConstraintViolation);
  EXPECT_EQ(Rows("SELECT name FROM users WHERE id = 2"), "bob");
}

// A failed CREATE INDEX used to stay registered half-built, and the planner
// then used it: ORDER BY ... LIMIT returned only the rows backfilled before the
// failure.
TEST_F(ExecutorTest, FailedCreateUniqueIndexLeavesNothingBehind) {
  const auto failed = Run("CREATE UNIQUE INDEX idx_age ON users (age)");
  ASSERT_FALSE(failed.ok());
  EXPECT_EQ(failed.status().code(), StatusCode::kConstraintViolation);
  EXPECT_EQ(catalog_->GetIndex("idx_age"), nullptr);

  EXPECT_EQ(Rows("SELECT name FROM users ORDER BY age LIMIT 10"), "eve;bob;dave;alice;carol");
  EXPECT_TRUE(Run("INSERT INTO users VALUES (6, 'frank', 25)").ok())
      << "a rejected index must not go on enforcing its constraint";
  EXPECT_TRUE(Run("CREATE INDEX idx_age ON users (age)").ok()) << "the name is still free";
}

TEST_F(ExecutorTest, CreateIndexRejectsATakenName) {
  ASSERT_TRUE(Run("CREATE INDEX idx ON users (id)").ok());
  const auto second = Run("CREATE INDEX idx ON users (age)");
  ASSERT_FALSE(second.ok());
  EXPECT_EQ(second.status().code(), StatusCode::kAlreadyExists);
}

// An entry whose row is gone is one missing row, not the end of the scan.
TEST_F(ExecutorTest, AStaleEntryDoesNotTruncateTheScan) {
  ASSERT_TRUE(Run("CREATE INDEX idx_age ON users (age)").ok());
  TableInfo* users = catalog_->GetTable("users");
  ASSERT_NE(users, nullptr);
  auto bob = users->heap->Begin();   // alice is first, bob second
  ++bob;
  // Straight to the heap, so the index never hears about it.
  ASSERT_TRUE(users->heap->DeleteTuple(bob.rid(), nullptr).ok());
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age = 25"), "dave");
}

// If something restores a row without telling the index, the entry the UPDATE
// wrote is still there when it runs again. That is the row's own entry, not a
// duplicate.
TEST_F(ExecutorTest, RepeatingAnUndoneUpdateIsNotADuplicate) {
  ASSERT_TRUE(Run("CREATE INDEX idx_age ON users (age)").ok());
  TableInfo* users = catalog_->GetTable("users");
  const RID alice = users->heap->Begin().rid();
  auto original = users->heap->GetTuple(alice);
  ASSERT_TRUE(original.ok());

  ASSERT_TRUE(Run("UPDATE users SET age = 40 WHERE name = 'alice'").ok());
  // Straight to the heap, so the index never hears about it.
  ASSERT_TRUE(users->heap->UpdateTuple(alice, original.value(), nullptr).ok());

  const auto again = Run("UPDATE users SET age = 40 WHERE name = 'alice'");
  ASSERT_TRUE(again.ok()) << again.status().ToString();
  EXPECT_EQ(Rows("SELECT name FROM users WHERE age = 40"), "alice");
}

// Duplicates spanning many leaves, changed at random, against a full scan.
// `v + 0` defeats the index, so each question is asked both ways.
TEST_F(ExecutorTest, HeavilyDuplicatedIndexAgreesWithAScan) {
  ASSERT_TRUE(Run("CREATE TABLE dup (id INTEGER, v INTEGER)").ok());
  std::string first_half = "INSERT INTO dup VALUES ";
  std::string second_half = first_half;
  for (int i = 0; i < 3000; ++i) {
    std::string& sql = i < 1500 ? first_half : second_half;
    if (i % 1500 != 0) sql += ", ";
    sql += "(" + std::to_string(i) + ", " + std::to_string((i * 7919) % 4) + ")";
  }
  ASSERT_TRUE(Run(first_half).ok());
  ASSERT_TRUE(Run("CREATE INDEX idx_v ON dup (v)").ok());   // half backfilled, half maintained
  ASSERT_TRUE(Run(second_half).ok());
  ASSERT_TRUE(Run("DELETE FROM dup WHERE id % 5 = 0").ok());
  ASSERT_TRUE(Run("UPDATE dup SET v = 2 WHERE id % 7 = 0").ok());

  for (const std::string op : {"=", "<", "<=", ">", ">="}) {
    for (int v = -1; v <= 4; ++v) {
      const std::string rest = op + " " + std::to_string(v) + " ORDER BY id";
      EXPECT_EQ(Rows("SELECT id FROM dup WHERE v " + rest),
                Rows("SELECT id FROM dup WHERE v + 0 " + rest))
          << "index and scan disagree for v " << op << " " << v;
    }
  }
  EXPECT_EQ(RowCount("SELECT id, v FROM dup ORDER BY v LIMIT 5000"), 2400u);
  EXPECT_EQ(RowCount("SELECT id, v FROM dup ORDER BY v DESC LIMIT 5000"), 2400u);
}

}  // namespace
}  // namespace slate
