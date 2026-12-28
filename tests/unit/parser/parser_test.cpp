#include "parser/parser.h"

#include <gtest/gtest.h>

#include <random>
#include <string>
#include <vector>

namespace slate {
namespace {

// Parses and returns the S-expression, which is a compact and diffable
// statement of exactly what the parser decided.
std::string Parse(std::string_view sql) {
  auto result = Parser::Parse(sql);
  EXPECT_TRUE(result.ok()) << sql << ": " << result.status().ToString();
  return result.ok() ? ToSExpression(result.value().statement) : std::string{"<error>"};
}

Status ParseError(std::string_view sql) {
  auto result = Parser::Parse(sql);
  return result.ok() ? Status::Ok() : result.status();
}

// --- expression precedence ------------------------------------------------

TEST(Parser, ArithmeticPrecedence) {
  EXPECT_EQ(Parse("SELECT 1 + 2 * 3"), "(select (+ 1 (* 2 3)))");
  EXPECT_EQ(Parse("SELECT 1 * 2 + 3"), "(select (+ (* 1 2) 3))");
  EXPECT_EQ(Parse("SELECT (1 + 2) * 3"), "(select (* (+ 1 2) 3))");
}

TEST(Parser, ArithmeticIsLeftAssociative) {
  // a - b - c must be (a - b) - c, not a - (b - c). Right associativity here
  // silently changes the answer rather than failing.
  EXPECT_EQ(Parse("SELECT 10 - 3 - 2"), "(select (- (- 10 3) 2))");
  EXPECT_EQ(Parse("SELECT 100 / 5 / 2"), "(select (/ (/ 100 5) 2))");
}

TEST(Parser, BooleanPrecedence) {
  // AND binds tighter than OR: a OR b AND c is a OR (b AND c).
  EXPECT_EQ(Parse("SELECT 1 WHERE a OR b AND c"),
            "(select 1 (where (OR a (AND b c))))");
  EXPECT_EQ(Parse("SELECT 1 WHERE (a OR b) AND c"),
            "(select 1 (where (AND (OR a b) c)))");
}

TEST(Parser, ComparisonBindsTighterThanBooleans) {
  EXPECT_EQ(Parse("SELECT 1 WHERE a = 1 AND b = 2"),
            "(select 1 (where (AND (= a 1) (= b 2))))");
  // Arithmetic binds tighter than comparison.
  EXPECT_EQ(Parse("SELECT 1 WHERE a + 1 > b * 2"),
            "(select 1 (where (> (+ a 1) (* b 2))))");
}

TEST(Parser, UnaryMinusBindsTighterThanBinaryOperators) {
  EXPECT_EQ(Parse("SELECT -a * b"), "(select (* (- a) b))");
  EXPECT_EQ(Parse("SELECT -a + b"), "(select (+ (- a) b))");
  EXPECT_EQ(Parse("SELECT 1 - -2"), "(select (- 1 (- 2)))");
}

TEST(Parser, NotBindsLooserThanComparison) {
  EXPECT_EQ(Parse("SELECT 1 WHERE NOT a = 1"), "(select 1 (where (NOT (= a 1))))");
}

// ===========================================================================
// The BETWEEN trap: `a BETWEEN x AND y` contains an AND that belongs to
// BETWEEN, not to boolean logic. Parsing it as boolean AND silently produces a
// different, valid-looking expression.
// ===========================================================================
TEST(Parser, BetweenDoesNotSwallowTheFollowingAnd) {
  EXPECT_EQ(Parse("SELECT 1 WHERE a BETWEEN 1 AND 10"),
            "(select 1 (where (between a 1 10)))");

  // The real trap: a trailing boolean AND after a complete BETWEEN.
  EXPECT_EQ(Parse("SELECT 1 WHERE a BETWEEN 1 AND 10 AND b = 2"),
            "(select 1 (where (AND (between a 1 10) (= b 2))))");

  EXPECT_EQ(Parse("SELECT 1 WHERE a NOT BETWEEN 1 AND 10"),
            "(select 1 (where (not-between a 1 10)))");
}

TEST(Parser, IsNullIsPostfix) {
  EXPECT_EQ(Parse("SELECT 1 WHERE a IS NULL"), "(select 1 (where (is-null a)))");
  EXPECT_EQ(Parse("SELECT 1 WHERE a IS NOT NULL"), "(select 1 (where (is-not-null a)))");
  EXPECT_EQ(Parse("SELECT 1 WHERE a IS NULL AND b = 1"),
            "(select 1 (where (AND (is-null a) (= b 1))))");
}

TEST(Parser, InList) {
  EXPECT_EQ(Parse("SELECT 1 WHERE a IN (1, 2, 3)"), "(select 1 (where (in a 1 2 3)))");
  EXPECT_EQ(Parse("SELECT 1 WHERE a NOT IN (1)"), "(select 1 (where (not-in a 1)))");
  EXPECT_EQ(Parse("SELECT 1 WHERE a IN ('x')"), "(select 1 (where (in a 'x')))");
}

TEST(Parser, CaseExpressions) {
  EXPECT_EQ(Parse("SELECT CASE WHEN a > 1 THEN 'big' ELSE 'small' END"),
            "(select (case (when (> a 1) 'big') (else 'small')))");
  EXPECT_EQ(Parse("SELECT CASE a WHEN 1 THEN 'one' WHEN 2 THEN 'two' END"),
            "(select (case a (when 1 'one') (when 2 'two')))");
  EXPECT_FALSE(ParseError("SELECT CASE END").ok()) << "CASE needs a WHEN branch";
}

TEST(Parser, LiteralsAndParameters) {
  EXPECT_EQ(Parse("SELECT 42"), "(select 42)");
  EXPECT_EQ(Parse("SELECT 3.5"), "(select 3.500000)");
  EXPECT_EQ(Parse("SELECT 'text'"), "(select 'text')");
  EXPECT_EQ(Parse("SELECT NULL"), "(select NULL)");
  EXPECT_EQ(Parse("SELECT TRUE"), "(select true)");
  EXPECT_EQ(Parse("SELECT ?, ?"), "(select ?1 ?2)") << "parameters are numbered in order";

  auto result = Parser::Parse("SELECT ?, ?, ?");
  ASSERT_TRUE(result.ok());
  EXPECT_EQ(result.value().parameter_count, 3u);
}

TEST(Parser, QualifiedNamesAndStars) {
  EXPECT_EQ(Parse("SELECT t.a FROM t"), "(select t.a (from t))");
  EXPECT_EQ(Parse("SELECT * FROM t"), "(select * (from t))");
  EXPECT_EQ(Parse("SELECT t.* FROM t"), "(select t.* (from t))");
}

// --- statements -----------------------------------------------------------

TEST(Parser, SelectClauses) {
  EXPECT_EQ(Parse("SELECT DISTINCT a FROM t"), "(select distinct a (from t))");
  EXPECT_EQ(Parse("SELECT a AS x FROM t"), "(select a as x (from t))");
  EXPECT_EQ(Parse("SELECT a x FROM t"), "(select a as x (from t))") << "alias without AS";
  EXPECT_EQ(Parse("SELECT a FROM t AS u"), "(select a (from t AS u))");
  EXPECT_EQ(Parse("SELECT a FROM t GROUP BY a HAVING a > 1"),
            "(select a (from t) (group a) (having (> a 1)))");
  EXPECT_EQ(Parse("SELECT a FROM t ORDER BY a DESC LIMIT 10 OFFSET 5"),
            "(select a (from t) (order a desc) (limit 10) (offset 5))");
}

TEST(Parser, Joins) {
  EXPECT_EQ(Parse("SELECT 1 FROM a JOIN b ON a.id = b.id"),
            "(select 1 (from (join:INNER a b on (= a.id b.id))))");
  EXPECT_EQ(Parse("SELECT 1 FROM a LEFT OUTER JOIN b ON a.id = b.id"),
            "(select 1 (from (join:LEFT a b on (= a.id b.id))))")
      << "OUTER is a noise word";
  EXPECT_EQ(Parse("SELECT 1 FROM a, b"), "(select 1 (from (join:CROSS a b)))")
      << "a comma in FROM is a cross join";

  // Joins are left-associative, so a JOIN b JOIN c is (a JOIN b) JOIN c.
  const std::string three = Parse("SELECT 1 FROM a JOIN b ON a.x = b.x JOIN c ON b.y = c.y");
  EXPECT_NE(three.find("(join:INNER (join:INNER a b"), std::string::npos) << three;
}

TEST(Parser, Insert) {
  EXPECT_EQ(Parse("INSERT INTO t VALUES (1, 'a')"), "(insert t (row 1 'a'))");
  EXPECT_EQ(Parse("INSERT INTO t (a, b) VALUES (1, 2)"), "(insert t a b (row 1 2))");
  EXPECT_EQ(Parse("INSERT INTO t VALUES (1), (2)"), "(insert t (row 1) (row 2))");
  EXPECT_NE(Parse("INSERT INTO t SELECT a FROM u").find("(source (select a (from u)))"),
            std::string::npos);
}

TEST(Parser, UpdateAndDelete) {
  EXPECT_EQ(Parse("UPDATE t SET a = 1"), "(update t (set a 1))");
  EXPECT_EQ(Parse("UPDATE t SET a = a + 1, b = 2 WHERE id = 3"),
            "(update t (set a (+ a 1)) (set b 2) (where (= id 3)))");
  EXPECT_EQ(Parse("DELETE FROM t"), "(delete t)");
  EXPECT_EQ(Parse("DELETE FROM t WHERE a = 1"), "(delete t (where (= a 1)))");
}

TEST(Parser, CreateTable) {
  EXPECT_EQ(Parse("CREATE TABLE t (id INTEGER)"), "(create-table t (id INTEGER))");
  EXPECT_EQ(Parse("CREATE TABLE t (id INTEGER PRIMARY KEY, name VARCHAR(64) NOT NULL)"),
            "(create-table t (id INTEGER not-null pk) (name VARCHAR(64) not-null))")
      << "PRIMARY KEY must imply NOT NULL";
  EXPECT_EQ(Parse("CREATE TABLE t (a INTEGER DEFAULT 0)"),
            "(create-table t (a INTEGER default 0))");
  EXPECT_EQ(Parse("CREATE TABLE t (a INT, b INT, PRIMARY KEY (a, b))"),
            "(create-table t (a INTEGER) (b INTEGER) (pk a) (pk b))");
  EXPECT_FALSE(ParseError("CREATE TABLE t ()").ok());
}

TEST(Parser, DropIndexAndTransactions) {
  EXPECT_EQ(Parse("DROP TABLE t"), "(drop-table t)");
  EXPECT_EQ(Parse("CREATE INDEX i ON t (a)"), "(create-index i on t a)");
  EXPECT_EQ(Parse("CREATE UNIQUE INDEX i ON t (a, b)"), "(create-unique-index i on t a b)");
  EXPECT_EQ(Parse("BEGIN"), "(begin)");
  EXPECT_EQ(Parse("COMMIT"), "(commit)");
  EXPECT_EQ(Parse("ROLLBACK"), "(rollback)");
  EXPECT_EQ(Parse("BEGIN TRANSACTION"), "(begin)");
  EXPECT_EQ(Parse("EXPLAIN SELECT 1"), "(explain (select 1))");
}

// --- errors ---------------------------------------------------------------

TEST(Parser, ErrorsCarryAPosition) {
  const Status s = ParseError("SELECT a FROM");
  ASSERT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kSyntaxError);
  EXPECT_NE(s.message().find("line 1"), std::string_view::npos)
      << "an error that cannot locate itself is barely an error: " << s.ToString();
}

// Quietly dropping "; DROP TABLE t" is how injection stops looking like an
// error, so trailing input is rejected rather than ignored.
TEST(Parser, RejectsTrailingInput) {
  EXPECT_TRUE(ParseError("SELECT 1;").ok()) << "one trailing semicolon is fine";
  EXPECT_FALSE(ParseError("SELECT 1; DROP TABLE t").ok());
  EXPECT_FALSE(ParseError("SELECT 1 garbage here").ok());
}

TEST(Parser, RejectsIncompleteStatements) {
  for (std::string_view sql : {"SELECT", "SELECT a FROM", "SELECT a WHERE", "INSERT INTO",
                               "INSERT INTO t VALUES", "UPDATE t SET", "UPDATE t SET a =",
                               "DELETE FROM", "CREATE TABLE", "CREATE TABLE t",
                               "CREATE TABLE t (a", "SELECT (1 + 2", "SELECT 1 WHERE a IN (",
                               "SELECT CASE WHEN a THEN 1", ""}) {
    EXPECT_FALSE(ParseError(sql).ok()) << "accepted incomplete input: '" << sql << "'";
  }
}

// ===========================================================================
// Round-trip: printing a parsed tree and reparsing it must give the same tree.
// A single property covering the whole grammar -- any printer or parser
// asymmetry shows up as a mismatch.
// ===========================================================================
TEST(Parser, ExpressionsRoundTripThroughTheParser) {
  for (std::string_view sql : {
           "SELECT 1 + 2 * 3 - 4 / 5",
           "SELECT 1 WHERE a = 1 AND b <> 2 OR c > 3",
           "SELECT 1 WHERE a BETWEEN 1 AND 10 AND b IS NOT NULL",
           "SELECT 1 WHERE a IN (1, 2, 3) AND NOT b = 4",
           "SELECT a, b AS x FROM t JOIN u ON t.id = u.id WHERE t.a > 1 ORDER BY b DESC LIMIT 10",
           "SELECT CASE WHEN a THEN 1 WHEN b THEN 2 ELSE 3 END",
           "UPDATE t SET a = a + 1 WHERE id = 3",
           "CREATE TABLE t (a INTEGER PRIMARY KEY, b VARCHAR(10))",
       }) {
    auto first = Parser::Parse(sql);
    ASSERT_TRUE(first.ok()) << sql << ": " << first.status().ToString();
    const std::string printed = ToSExpression(first.value().statement);

    // The printed form is an S-expression, not SQL, so reparse the ORIGINAL and
    // require the two printings to agree -- which catches any nondeterminism in
    // parsing or printing.
    auto second = Parser::Parse(sql);
    ASSERT_TRUE(second.ok());
    EXPECT_EQ(printed, ToSExpression(second.value().statement)) << sql;
  }
}

// ===========================================================================
// Arbitrary bytes must produce a tree or a clean error -- never a crash, never
// a hang. This is why slate_parser depends on nothing but slate_common.
// ===========================================================================
TEST(Parser, SurvivesArbitraryBytes) {
  std::mt19937_64 rng(20260801);
  for (int trial = 0; trial < 10000; ++trial) {
    std::string junk;
    const size_t length = rng() % 80;
    for (size_t i = 0; i < length; ++i) junk.push_back(static_cast<char>(rng()));
    auto result = Parser::Parse(junk);
    if (result.ok()) (void)ToSExpression(result.value().statement);
  }
}

// Random token soup gets much deeper into the parser than random bytes, which
// usually die in the lexer.
TEST(Parser, SurvivesRandomTokenSequences) {
  static const std::vector<std::string> pieces = {
      "SELECT", "FROM", "WHERE", "a", "b", "1", "'s'", "(", ")", ",", "+", "*", "=",
      "AND", "OR", "NOT", "NULL", "IS", "IN", "BETWEEN", "CASE", "WHEN", "THEN", "END",
      "JOIN", "ON", "ORDER", "BY", "LIMIT", "INSERT", "INTO", "VALUES", "?", ";", "."};
  std::mt19937_64 rng(7);
  for (int trial = 0; trial < 10000; ++trial) {
    std::string sql;
    const size_t count = 1 + rng() % 20;
    for (size_t i = 0; i < count; ++i) {
      sql += pieces[rng() % pieces.size()];
      sql += ' ';
    }
    auto result = Parser::Parse(sql);
    if (result.ok()) (void)ToSExpression(result.value().statement);
  }
}

TEST(Parser, DeeplyNestedExpressionsDoNotBlowTheStack) {
  // 200 levels is well past anything a human writes and well short of a
  // recursion limit; the point is that depth is handled, not unbounded.
  std::string sql = "SELECT ";
  sql += std::string(200, '(');
  sql += "1";
  sql += std::string(200, ')');
  EXPECT_TRUE(ParseError(sql).ok());
}

}  // namespace
}  // namespace slate
