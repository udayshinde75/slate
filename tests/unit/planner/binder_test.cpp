// The binder: where SQL stops being text and starts being a question about
// actual tables.
//
// Most of these tests are about ERRORS. Everything here parses perfectly -- the
// parser has no catalog and cannot know that a column does not exist -- so this
// is the layer where a wrong query first becomes a wrong query rather than a
// well-formed tree.
#include "planner/binder.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <string>

namespace slate {
namespace {

namespace fs = std::filesystem;

class BinderTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_bind_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);

    auto disk = DiskManager::Open(dir_ / "b.slate");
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

    // users(id INTEGER NOT NULL, name VARCHAR, age INTEGER)
    auto users = Schema::Create({Column::Fixed("id", TypeId::kInteger, /*nullable=*/false),
                                 Column::Varchar("name", 64),
                                 Column::Fixed("age", TypeId::kInteger)});
    ASSERT_TRUE(users.ok()) << users.status().ToString();
    ASSERT_TRUE(catalog_->CreateTable("users", users.value()).ok());

    auto orders = Schema::Create({Column::Fixed("oid", TypeId::kInteger, false),
                                  Column::Fixed("uid", TypeId::kInteger),
                                  Column::Fixed("total", TypeId::kDouble)});
    ASSERT_TRUE(orders.ok());
    ASSERT_TRUE(catalog_->CreateTable("orders", orders.value()).ok());
  }
  void TearDown() override {
    catalog_.reset();
    pool_.reset();
    disk_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  // Binds and returns the plan as an S-expression.
  std::string Bind(std::string_view sql) {
    auto parsed = Parser::Parse(sql);
    if (!parsed.ok()) return "<parse error: " + std::string{parsed.status().message()} + ">";
    auto bound = Binder::Bind(parsed.value(), catalog_.get());
    EXPECT_TRUE(bound.ok()) << sql << ": " << bound.status().ToString();
    return bound.ok() ? ToSExpression(bound.value().plan.get()) : "<bind error>";
  }

  // Returns the bind error, requiring that the SQL parsed cleanly first --
  // otherwise a test could pass because of a typo rather than the rule.
  Status BindError(std::string_view sql) {
    auto parsed = Parser::Parse(sql);
    EXPECT_TRUE(parsed.ok()) << "this should be a BIND error, not a parse error: " << sql
                             << ": " << parsed.status().ToString();
    if (!parsed.ok()) return parsed.status();
    auto bound = Binder::Bind(parsed.value(), catalog_.get());
    return bound.ok() ? Status::Ok() : bound.status();
  }

  fs::path dir_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
  std::unique_ptr<Catalog> catalog_;
};

// --- name resolution -------------------------------------------------------

TEST_F(BinderTest, ColumnsResolveToPositions) {
  // #0.1 is table 0, column 1 -- after binding, nothing downstream looks at a
  // name again, which is what makes execution array indexing.
  EXPECT_EQ(Bind("SELECT name FROM users"), "(project #0.1 (get users))");
  EXPECT_EQ(Bind("SELECT id, name, age FROM users"),
            "(project #0.0 #0.1 #0.2 (get users))");
  EXPECT_EQ(Bind("SELECT users.name FROM users"), "(project #0.1 (get users))");
}

TEST_F(BinderTest, StarExpandsInSchemaOrder) {
  EXPECT_EQ(Bind("SELECT * FROM users"), "(project #0.0 #0.1 #0.2 (get users))");
  EXPECT_EQ(Bind("SELECT users.* FROM users"), "(project #0.0 #0.1 #0.2 (get users))");
}

TEST_F(BinderTest, AliasesResolve) {
  EXPECT_EQ(Bind("SELECT u.name FROM users AS u"), "(project #0.1 (get users))");
  EXPECT_EQ(Bind("SELECT u.name FROM users u"), "(project #0.1 (get users))");
  // Once aliased, the original name is no longer in scope -- that is what an
  // alias means.
  EXPECT_FALSE(BindError("SELECT users.name FROM users AS u").ok());
}

TEST_F(BinderTest, OutputNamesComeFromAliasesThenColumns) {
  auto parsed = Parser::Parse("SELECT name AS who, age, 1 + 1 FROM users");
  ASSERT_TRUE(parsed.ok());
  auto bound = Binder::Bind(parsed.value(), catalog_.get());
  ASSERT_TRUE(bound.ok()) << bound.status().ToString();
  ASSERT_EQ(bound.value().output_names.size(), 3u);
  EXPECT_EQ(bound.value().output_names[0], "who");
  EXPECT_EQ(bound.value().output_names[1], "age");
  EXPECT_EQ(bound.value().output_names[2], "column3") << "unnamed expressions get a position name";
}

// ===========================================================================
// The errors. Every one of these parses cleanly.
// ===========================================================================

TEST_F(BinderTest, RejectsUnknownTable) {
  const Status s = BindError("SELECT a FROM nosuchtable");
  ASSERT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kBindError);
  EXPECT_NE(s.message().find("nosuchtable"), std::string_view::npos)
      << "the error must name the table: " << s.ToString();
}

TEST_F(BinderTest, RejectsUnknownColumn) {
  const Status s = BindError("SELECT nosuchcolumn FROM users");
  ASSERT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kBindError);
  EXPECT_NE(s.message().find("nosuchcolumn"), std::string_view::npos);
}

// "no such column" and "no table by that name in this query" are different
// problems and a user needs to be told which one they have.
TEST_F(BinderTest, DistinguishesUnknownTableFromUnknownColumnInQualifiedRefs) {
  const Status no_table = BindError("SELECT orders.id FROM users");
  ASSERT_FALSE(no_table.ok());
  EXPECT_NE(no_table.message().find("no table named"), std::string_view::npos)
      << no_table.ToString();

  const Status no_column = BindError("SELECT users.nope FROM users");
  ASSERT_FALSE(no_column.ok());
  EXPECT_NE(no_column.message().find("no such column"), std::string_view::npos)
      << no_column.ToString();
}

// Joins bind now. The duplicate-name check that was previously unreachable is
// live: two tables under the same visible name make every unqualified
// reference ambiguous and every qualified one arbitrary.
TEST_F(BinderTest, RejectsDuplicateTableNameWithoutAnAlias) {
  const Status s = BindError("SELECT users.id FROM users, users");
  ASSERT_FALSE(s.ok());
  EXPECT_NE(s.message().find("alias"), std::string_view::npos)
      << "the error should suggest the fix: " << s.ToString();

  // With an alias it is fine.
  EXPECT_TRUE(BindError("SELECT a.id FROM users AS a, users AS b").ok());
}

// Columns resolve to FLAT offsets across a join: the second table's columns
// start where the first table's end, so the executor never asks which table a
// column came from.
TEST_F(BinderTest, JoinColumnsResolveToFlatOffsets) {
  // users has 3 columns, so orders' columns start at 3.
  EXPECT_EQ(Bind("SELECT users.id, orders.oid FROM users JOIN orders ON users.id = orders.uid"),
            "(project #0.0 #1.3 (join:INNER (= #0.0 #1.4) (get users) (get orders)))");
}

// --- type checking ---------------------------------------------------------

TEST_F(BinderTest, WhereMustBeBoolean) {
  EXPECT_TRUE(BindError("SELECT id FROM users WHERE age > 18").ok());
  const Status s = BindError("SELECT id FROM users WHERE age");
  ASSERT_FALSE(s.ok());
  EXPECT_NE(s.message().find("BOOLEAN"), std::string_view::npos) << s.ToString();
}

TEST_F(BinderTest, RejectsComparingStringsWithNumbers) {
  // Refusing implicit string/number coercion is deliberate: allowing it is the
  // source of a whole class of silently-wrong results.
  const Status s = BindError("SELECT id FROM users WHERE name > 5");
  ASSERT_FALSE(s.ok());
  EXPECT_NE(s.message().find("compare"), std::string_view::npos) << s.ToString();

  EXPECT_TRUE(BindError("SELECT id FROM users WHERE name = 'x'").ok());
  EXPECT_TRUE(BindError("SELECT id FROM users WHERE age = 5").ok());
}

TEST_F(BinderTest, NumericTypesPromote) {
  // INTEGER compared with DOUBLE is fine; both are numbers.
  EXPECT_TRUE(BindError("SELECT oid FROM orders WHERE uid < total").ok());
  EXPECT_TRUE(BindError("SELECT total + 1 FROM orders").ok());
}

TEST_F(BinderTest, RejectsArithmeticOnStrings) {
  const Status s = BindError("SELECT name + 1 FROM users");
  ASSERT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kBindError);
}

TEST_F(BinderTest, LogicalOperatorsRequireBooleans) {
  EXPECT_TRUE(BindError("SELECT id FROM users WHERE age > 1 AND age < 100").ok());
  const Status s = BindError("SELECT id FROM users WHERE age AND id");
  ASSERT_FALSE(s.ok());
  EXPECT_NE(s.message().find("BOOLEAN"), std::string_view::npos) << s.ToString();
}

TEST_F(BinderTest, NullAndParametersAreCompatibleWithAnything) {
  // A NULL literal and a parameter have no type of their own, so they take the
  // other side's rather than failing.
  EXPECT_TRUE(BindError("SELECT id FROM users WHERE name = NULL").ok());
  EXPECT_TRUE(BindError("SELECT id FROM users WHERE age = ?").ok());
  EXPECT_TRUE(BindError("SELECT id FROM users WHERE name = ?").ok());
}

TEST_F(BinderTest, IsNullAcceptsAnyType) {
  EXPECT_EQ(Bind("SELECT id FROM users WHERE name IS NULL"),
            "(project #0.0 (filter (is-null #0.1) (get users)))");
  EXPECT_TRUE(BindError("SELECT id FROM users WHERE age IS NOT NULL").ok());
}

TEST_F(BinderTest, BetweenAndInCheckTypes) {
  EXPECT_TRUE(BindError("SELECT id FROM users WHERE age BETWEEN 1 AND 10").ok());
  EXPECT_TRUE(BindError("SELECT id FROM users WHERE name IN ('a', 'b')").ok());
  EXPECT_FALSE(BindError("SELECT id FROM users WHERE age BETWEEN 'a' AND 'b'").ok());
  EXPECT_FALSE(BindError("SELECT id FROM users WHERE age IN ('a')").ok());
}

TEST_F(BinderTest, CaseBranchesMustAgreeOnType) {
  EXPECT_TRUE(BindError("SELECT CASE WHEN age > 1 THEN 1 ELSE 2 END FROM users").ok());
  const Status s = BindError("SELECT CASE WHEN age > 1 THEN 1 ELSE 'x' END FROM users");
  ASSERT_FALSE(s.ok()) << "a CASE with no single result type cannot be materialised";
}

// --- plan shape ------------------------------------------------------------

TEST_F(BinderTest, PlanPipelineFollowsSqlEvaluationOrder) {
  // Get -> Filter -> Projection -> Distinct -> Sort -> Limit, innermost first.
  EXPECT_EQ(Bind("SELECT name FROM users WHERE age > 18"),
            "(project #0.1 (filter (> #0.2 18) (get users)))");
  EXPECT_EQ(Bind("SELECT DISTINCT name FROM users"),
            "(distinct (project #0.1 (get users)))");
  // ORDER BY on an unselected column: `age` is appended to the projection so
  // the sort above can read it, and the sort key becomes a position into the
  // PROJECTED row (#0.1), not the base table. The extra column is trimmed from
  // the final output. This is the standard "extra output column" trick and the
  // reason ORDER BY on an unselected column works at all.
  EXPECT_EQ(Bind("SELECT name FROM users ORDER BY age DESC"),
            "(sort #0.1 desc (project #0.1 #0.2 (get users)))");
  // Ordering by a column that IS selected reuses it rather than duplicating.
  EXPECT_EQ(Bind("SELECT name FROM users ORDER BY name"),
            "(sort #0.0 (project #0.1 (get users)))");
  EXPECT_EQ(Bind("SELECT name FROM users LIMIT 10 OFFSET 5"),
            "(limit 10 offset 5 (project #0.1 (get users)))");
}

TEST_F(BinderTest, LimitMustBeAConstantNonNegativeInteger) {
  EXPECT_TRUE(BindError("SELECT id FROM users LIMIT 10").ok());
  EXPECT_FALSE(BindError("SELECT id FROM users LIMIT age").ok())
      << "LIMIT must be known before execution starts";
  EXPECT_FALSE(BindError("SELECT id FROM users LIMIT -1").ok());
  EXPECT_FALSE(BindError("SELECT id FROM users LIMIT 'x'").ok());
}

TEST_F(BinderTest, SelectWithoutFrom) {
  EXPECT_EQ(Bind("SELECT 1"), "(project 1)");
  EXPECT_FALSE(BindError("SELECT 1 WHERE 1 = 1").ok()) << "WHERE needs a FROM";
  EXPECT_FALSE(BindError("SELECT *").ok()) << "* needs a FROM";
}

// --- INSERT ---------------------------------------------------------------

TEST_F(BinderTest, InsertReordersValuesIntoSchemaOrder) {
  // The row is built full-width in schema order, so the executor never has to
  // consult the column list again.
  EXPECT_EQ(Bind("INSERT INTO users (name, id) VALUES ('bob', 1)"),
            "(insert users (row 1 'bob' NULL))");
  EXPECT_EQ(Bind("INSERT INTO users VALUES (1, 'a', 30)"),
            "(insert users (row 1 'a' 30))");
}

TEST_F(BinderTest, InsertFillsOmittedColumnsWithNull) {
  EXPECT_EQ(Bind("INSERT INTO users (id) VALUES (7)"), "(insert users (row 7 NULL NULL))");
}

TEST_F(BinderTest, InsertRejectsNullForNotNullColumn) {
  // id is NOT NULL, so omitting it must fail rather than insert a NULL.
  const Status s = BindError("INSERT INTO users (name) VALUES ('bob')");
  ASSERT_FALSE(s.ok());
  EXPECT_NE(s.message().find("NOT NULL"), std::string_view::npos) << s.ToString();
}

TEST_F(BinderTest, InsertChecksArityAndTypes) {
  const Status arity = BindError("INSERT INTO users (id, name) VALUES (1)");
  ASSERT_FALSE(arity.ok());
  EXPECT_NE(arity.message().find("values"), std::string_view::npos) << arity.ToString();

  EXPECT_FALSE(BindError("INSERT INTO users (id) VALUES ('not a number')").ok());
  EXPECT_FALSE(BindError("INSERT INTO users (id, id) VALUES (1, 2)").ok())
      << "a column listed twice is a mistake, not a merge";
  EXPECT_FALSE(BindError("INSERT INTO users (nope) VALUES (1)").ok());
  EXPECT_FALSE(BindError("INSERT INTO nosuchtable VALUES (1)").ok());
}

TEST_F(BinderTest, MultiRowInsert) {
  EXPECT_EQ(Bind("INSERT INTO users VALUES (1, 'a', 1), (2, 'b', 2)"),
            "(insert users (row 1 'a' 1) (row 2 'b' 2))");
}

// --- UPDATE / DELETE ------------------------------------------------------

TEST_F(BinderTest, UpdateResolvesColumnsAndKeepsTheFilter) {
  EXPECT_EQ(Bind("UPDATE users SET name = 'x' WHERE id = 1"),
            "(update users (set #1 'x') (filter (= #0.0 1) (get users)))");
  EXPECT_EQ(Bind("UPDATE users SET age = age + 1"),
            "(update users (set #2 (+ #0.2 1)) (get users))");
}

TEST_F(BinderTest, UpdateRejectsBadAssignments) {
  EXPECT_FALSE(BindError("UPDATE users SET nope = 1").ok());
  EXPECT_FALSE(BindError("UPDATE users SET id = 'x'").ok());
  EXPECT_FALSE(BindError("UPDATE users SET id = NULL").ok()) << "id is NOT NULL";
  EXPECT_FALSE(BindError("UPDATE users SET age = 1, age = 2").ok())
      << "assigning the same column twice is ambiguous";
}

TEST_F(BinderTest, Delete) {
  EXPECT_EQ(Bind("DELETE FROM users"), "(delete users (get users))");
  EXPECT_EQ(Bind("DELETE FROM users WHERE age < 18"),
            "(delete users (filter (< #0.2 18) (get users)))");
  EXPECT_FALSE(BindError("DELETE FROM nosuchtable").ok());
}

// --- DDL ------------------------------------------------------------------

TEST_F(BinderTest, CreateTable) {
  EXPECT_EQ(Bind("CREATE TABLE t (a INTEGER, b VARCHAR(10) NOT NULL)"),
            "(create-table t (a INTEGER) (b VARCHAR(10) not-null))");
  EXPECT_FALSE(BindError("CREATE TABLE users (a INTEGER)").ok()) << "users already exists";
  EXPECT_FALSE(BindError("CREATE TABLE t (a INTEGER, a INTEGER)").ok())
      << "duplicate column names";
}

TEST_F(BinderTest, TableLevelPrimaryKeyImpliesNotNull) {
  EXPECT_EQ(Bind("CREATE TABLE t (a INTEGER, b INTEGER, PRIMARY KEY (a))"),
            "(create-table t (a INTEGER not-null) (b INTEGER))");
  EXPECT_FALSE(BindError("CREATE TABLE t (a INTEGER, PRIMARY KEY (nope))").ok());
}

TEST_F(BinderTest, DropAndCreateIndex) {
  EXPECT_EQ(Bind("DROP TABLE users"), "(drop-table users)");
  EXPECT_FALSE(BindError("DROP TABLE nosuchtable").ok());
  EXPECT_EQ(Bind("CREATE INDEX idx ON users (name)"), "(create-index idx on users #1)");
  EXPECT_EQ(Bind("CREATE UNIQUE INDEX idx ON users (id, name)"),
            "(create-unique-index idx on users #0 #1)");
  EXPECT_FALSE(BindError("CREATE INDEX idx ON users (nope)").ok());
}

TEST_F(BinderTest, Transactions) {
  EXPECT_EQ(Bind("BEGIN"), "(begin)");
  EXPECT_EQ(Bind("COMMIT"), "(commit)");
  EXPECT_EQ(Bind("ROLLBACK"), "(rollback)");
}

TEST_F(BinderTest, ExplainBindsItsInnerStatement) {
  EXPECT_EQ(Bind("EXPLAIN SELECT name FROM users"), "(project #0.1 (get users))");
  EXPECT_FALSE(BindError("EXPLAIN SELECT nope FROM users").ok())
      << "EXPLAIN must still type-check the statement";
}

// Every statement the parser accepts must either bind or produce a clean bind
// error -- never a crash. The binder is the first layer that dereferences
// catalog pointers, so this is where a missing null check would show.
TEST_F(BinderTest, NeverCrashesOnAnythingThatParses) {
  for (std::string_view sql : {
           "SELECT 1", "SELECT * FROM users", "SELECT a.b FROM users",
           "SELECT NULL FROM users WHERE NULL", "SELECT ? FROM users",
           "SELECT CASE WHEN NULL THEN NULL END FROM users",
           "SELECT id FROM users WHERE id IN ()", "INSERT INTO users VALUES ()",
           "UPDATE users SET id = id", "DELETE FROM users WHERE NULL IS NULL",
           "SELECT -age FROM users", "SELECT NOT (age > 1) FROM users",
           "SELECT id FROM users ORDER BY 1", "SELECT id FROM users LIMIT 0",
       }) {
    auto parsed = Parser::Parse(sql);
    if (!parsed.ok()) continue;   // the parser's business, not the binder's
    auto bound = Binder::Bind(parsed.value(), catalog_.get());
    if (bound.ok()) (void)ToSExpression(bound.value().plan.get());
  }
}

}  // namespace
}  // namespace slate
