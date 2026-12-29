// Statements that used to be accepted and then answered wrongly.
//
// Nothing here checks that a feature exists. It checks that what Slate accepts,
// it does: a stored value reads back as itself, an index changes no answer, a
// declared constraint holds, and what cannot be done is an error.
#include "sql_fixture.h"

#include <gtest/gtest.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace slate {
namespace {

class SqlCorrectnessTest : public SqlTest {};

// --- numbers ---------------------------------------------------------------

TEST_F(SqlCorrectnessTest, IntegersAreStoredExactlyOrRefused) {
  Ok("CREATE TABLE n (i INTEGER, b BIGINT, f FLOAT, d DOUBLE)");
  Ok("INSERT INTO n VALUES (2147483647, 9223372036854775807, 3, 4)");
  EXPECT_EQ(Run("SELECT * FROM n"), "2147483647|9223372036854775807|3|4");
  Fails("INSERT INTO n (i) VALUES (99999999999)", "out of range");
  Fails("INSERT INTO n (i) VALUES (-2147483649)", "out of range");
  Fails("INSERT INTO n (b) VALUES (1e19)", "out of range");
  Fails("UPDATE n SET i = i + 1", "out of range");
  Fails("INSERT INTO n (i) SELECT b FROM n", "out of range");
  Ok("INSERT INTO n (i) VALUES (2.5)");   // rounds, as SQL assigns it
  EXPECT_EQ(Run("SELECT i FROM n WHERE i < 100"), "3");
}

TEST_F(SqlCorrectnessTest, ArithmeticIsExactAndOverflowIsAnError) {
  EXPECT_EQ(Run("SELECT 9007199254740993 + 0"), "9007199254740993");
  EXPECT_EQ(Run("SELECT 4611686018427387904 - 1"), "4611686018427387903");
  EXPECT_EQ(Run("SELECT -7 / 2, -7 % 2"), "-3|-1");
  Fails("SELECT 9223372036854775807 + 1", "out of range");
  Fails("SELECT 9223372036854775807 * 2", "out of range");
  Fails("SELECT -9223372036854775807 - 5", "out of range");
  Fails("SELECT (-9223372036854775807 - 1) / -1", "out of range");
  EXPECT_EQ(Run("SELECT (-9223372036854775807 - 1) % -1"), "0");
}

TEST_F(SqlCorrectnessTest, LargeIntegersCompareAndSumExactly) {
  Ok("CREATE TABLE n (x BIGINT)");
  Ok("INSERT INTO n VALUES (9007199254740993), (9007199254740992)");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM n WHERE x = 9007199254740992"), "1");
  EXPECT_EQ(Run("SELECT SUM(x) FROM n"), "18014398509481985");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM n WHERE x > 9007199254740992.0"), "1");
  Ok("INSERT INTO n VALUES (9223372036854775807)");
  Fails("SELECT SUM(x) FROM n", "out of range");
}

TEST_F(SqlCorrectnessTest, NumbersTooLargeToReadAreErrors) {
  Fails("SELECT 1e999", "too large");
  Fails("SELECT -1e999", "too large");
  EXPECT_EQ(Run("SELECT 1e-999"), "0");
  EXPECT_EQ(Run("SELECT 1e10"), "1e+10");
  Fails("CREATE TABLE t (a VARCHAR(99999999999999999999))", "2147483647");
  Fails("CREATE TABLE t (a VARCHAR(1.5))", "whole number");
  Fails("SELECT CAST(1 AS DECIMAL(99999999999999999999, 2))", "2147483647");
}

TEST_F(SqlCorrectnessTest, DecimalsAreStoredExactlyOrRefused) {
  Ok("CREATE TABLE m (id INTEGER, p DECIMAL(5, 2) DEFAULT 1.005, n NUMERIC(38), t DEC(38, 38))");
  Ok("INSERT INTO m VALUES (1, 19.99, 99999999999999999999999999999999999999, "
     "-0.99999999999999999999999999999999999999)");
  Ok("INSERT INTO m (id) VALUES (2)");
  Ok("INSERT INTO m (id, p) VALUES (3, 2.345), (4, -2.345), (5, 7), (6, 0.1e0), (7, NULL)");
  Shut();
  Open();
  EXPECT_EQ(Run("SELECT p FROM m ORDER BY id"), "19.99;1.01;2.35;-2.35;7.00;0.10;NULL");
  EXPECT_EQ(Run("SELECT n, t FROM m WHERE id = 1"),
            "99999999999999999999999999999999999999|-0.99999999999999999999999999999999999999");
  Fails("INSERT INTO m (p) VALUES (1000)", "out of range for DECIMAL(5,2)");
  Fails("INSERT INTO m (p) VALUES (999.995)", "out of range for DECIMAL(5,2)");
  Fails("UPDATE m SET p = p * 100", "out of range");
  Fails("INSERT INTO m (p) VALUES ('1.5')", "cannot store");
  EXPECT_EQ(Run("SELECT SUM(p) FROM m"), "28.10");   // and nothing above was half-done
  Ok("UPDATE m SET p = p * 1.1 WHERE id = 1");
  EXPECT_EQ(Run("SELECT p FROM m WHERE id = 1"), "21.99");
  EXPECT_EQ(Run("SELECT ? + p FROM m WHERE id = 5", {Value::ParseDecimal("0.1").value()}), "7.10");

  Fails("CREATE TABLE z (a DECIMAL)", "DECIMAL(12, 2)");
  Fails("CREATE TABLE z (a DECIMAL(39, 2))", "1 to 38");
  Fails("CREATE TABLE z (a DECIMAL(0, 0))", "1 to 38");
  Fails("CREATE TABLE z (a DECIMAL(5, 6))", "from 0 to p");
  Ok("ALTER TABLE m ADD COLUMN q DECIMAL(4, 1) DEFAULT 2.25");
  EXPECT_EQ(Run("SELECT DISTINCT q FROM m"), "2.3");
}

TEST_F(SqlCorrectnessTest, DecimalArithmeticIsExact) {
  EXPECT_EQ(Run("SELECT 0.1 + 0.2, 0.1 + 0.2 = 0.3, 1.10 - 1.1, 1.5 * 2.25, -0.5"),
            "0.3|true|0.00|3.375|-0.5");
  EXPECT_EQ(Run("SELECT 10.00 / 4, 1 / 3.0, 2.0 / 3, 7.5 % 2, -7.5 % 2"),
            "2.50|0.33333333333333333|0.66666666666666667|1.5|-1.5");
  EXPECT_EQ(Run("SELECT 1.5 + 1, 1.5 + 1e0, 5 / 2, CASE WHEN 1 = 2 THEN 1.5 ELSE 5 END / 2"),
            "2.5|2.5|2|2.5");
  Fails("SELECT 1 / 0.0", "division by zero");
  Fails("SELECT 1 % 0.00", "modulo by zero");
  Fails("SELECT 99999999999999999999999999999999999999 + 1", "38 digits");
  Fails("SELECT 9999999999999999999999.0 * 9999999999999999999999.0", "38 digits");
  // Digits after the point make room; digits before it do not go missing.
  EXPECT_EQ(Run("SELECT 99999999999999999999.999999999999999999 + 0.1"),
            "100000000000000000000.10000000000000000");
  EXPECT_EQ(Run("SELECT -9223372036854775808, 9223372036854775808"),
            "-9223372036854775808|9223372036854775808");
}

TEST_F(SqlCorrectnessTest, DecimalFunctionsAndCasts) {
  EXPECT_EQ(Run("SELECT ROUND(2.345, 2), ROUND(-2.5), ROUND(1250.5, -2), ROUND(1.5, -40), "
                "ROUND(1.5, 3)"),
            "2.35|-3|1300|0|1.5");
  EXPECT_EQ(Run("SELECT ABS(-1.50), FLOOR(-1.5), CEIL(-1.5), FLOOR(1.5), CEIL(1.5), CEIL(2.00)"),
            "1.50|-2|-1|1|2|2");
  EXPECT_EQ(Run("SELECT CAST('12.345' AS DECIMAL(6, 2)), CAST(' -7 ' AS DECIMAL), "
                "CAST(0.1e0 AS DECIMAL), CAST(TRUE AS DECIMAL(3, 1)), CAST(5 AS DECIMAL(3, 2))"),
            "12.35|-7|0.1|1.0|5.00");
  EXPECT_EQ(Run("SELECT CAST(2.5 AS INTEGER), CAST(-2.5 AS BIGINT), CAST(1.10 AS VARCHAR), "
                "CAST(0.1 AS DOUBLE), CAST(1.25 AS VARCHAR(3))"),
            "3|-3|1.10|0.1|1.2");
  Fails("SELECT CAST('1.2.3' AS DECIMAL(5, 2))", "not a valid DECIMAL");
  Fails("SELECT CAST('' AS DECIMAL)", "not a valid DECIMAL");
  Fails("SELECT CAST(1e40 AS DECIMAL)", "out of range");
  Fails("SELECT CAST(3000000000.5 AS INTEGER)", "out of range");
  Fails("SELECT CAST(9223372036854775807.5 AS BIGINT)", "out of range");
  EXPECT_EQ(Run("SELECT 1.50 UNION SELECT 1.5"), "1.50");
  EXPECT_EQ(Run("SELECT COALESCE(NULL, 1.5), NULLIF(1.50, 1.5)"), "1.5|NULL");
}

TEST_F(SqlCorrectnessTest, DecimalAggregates) {
  Ok("CREATE TABLE a (g INTEGER, p DECIMAL(10, 2))");
  EXPECT_EQ(Run("SELECT SUM(p), AVG(p), MIN(p) FROM a"), "NULL|NULL|NULL");
  Ok("INSERT INTO a VALUES (1, 0.10), (1, 0.20), (2, 1.00), (2, 2.00), (2, 2.00), (3, NULL)");
  EXPECT_EQ(Run("SELECT g, SUM(p), AVG(p), MIN(p), MAX(p), COUNT(p) FROM a GROUP BY g ORDER BY g"),
            "1|0.30|0.15|0.10|0.20|2;2|5.00|1.66666666666666667|1.00|2.00|3;"
            "3|NULL|NULL|NULL|NULL|0");
  EXPECT_EQ(Run("SELECT SUM(DISTINCT p), COUNT(DISTINCT p) FROM a"), "3.30|4");
  EXPECT_EQ(Run("SELECT SUM(CASE WHEN g = 1 THEN p ELSE 1 END) FROM a WHERE g < 3"), "3.30");
}

// The same answers with an index as without, whatever type the other side has.
TEST_F(SqlCorrectnessTest, DecimalIndexesAgreeWithScans) {
  Ok("CREATE TABLE s (id INTEGER PRIMARY KEY, p DECIMAL(6, 2), k INTEGER, b BIGINT, d DOUBLE)");
  std::string rows;
  for (int i = 0; i < 600; ++i) {
    const std::string cents = std::to_string(i % 7 * 125);
    const std::string number = std::to_string(i % 60 - 30) + "." + cents.substr(0, 2);
    rows += (i > 0 ? ", (" : "(") + std::to_string(i) + ", " + (i % 50 == 0 ? "NULL" : number) +
            ", " + std::to_string(i % 40 - 20) + ", " + std::to_string(i) + ", " + number + ")";
  }
  Ok("INSERT INTO s VALUES " + rows);
  std::vector<std::string> conditions;
  for (const std::string column : {"p", "k", "b", "d"}) {
    for (const std::string op : {"=", "<", "<=", ">", ">="}) {
      for (const std::string value :
           {"5", "5.00", "5.12", "5.125", "-3.251", "-3.25", "5.0e0", "0.1e0", "9999.99", "10000",
            "-10000.001", "99999999999999999999", "9223372036854775807.0", "1e300", "NULL"}) {
        conditions.push_back(column + " " + op + " " + value);
      }
    }
  }
  std::vector<std::string> without;
  for (const std::string& condition : conditions) {
    without.push_back(Run("SELECT id FROM s WHERE " + condition + " ORDER BY id"));
  }
  Ok("CREATE INDEX sp ON s (p, id)");
  Ok("CREATE INDEX sk ON s (k, id)");
  Ok("CREATE INDEX sb ON s (b)");
  Ok("CREATE INDEX sd ON s (d, id)");
  for (size_t i = 0; i < conditions.size(); ++i) {
    EXPECT_EQ(Run("SELECT id FROM s WHERE " + conditions[i] + " ORDER BY id"), without[i])
        << conditions[i];
  }
  EXPECT_NE(connection_->Explain("SELECT id FROM s WHERE p = 5.12").value().find("index"),
            std::string::npos);
  EXPECT_EQ(Run("SELECT p FROM s WHERE p < 0 ORDER BY p LIMIT 2"),
            Run("SELECT p FROM s WHERE p + 0 < 0 ORDER BY p + 0 LIMIT 2"));
  EXPECT_EQ(Run("SELECT COUNT(*) FROM s x JOIN s y ON x.p = y.d"),
            Run("SELECT COUNT(*) FROM s x JOIN s y ON x.p <= y.d AND x.p >= y.d"));
  Ok("CREATE TABLE u (p DECIMAL(5, 2) UNIQUE)");
  Ok("INSERT INTO u VALUES (1.5)");
  Fails("INSERT INTO u VALUES (1.499)", "u");
}

TEST_F(SqlCorrectnessTest, SmallFractionsStayDistinct) {
  Ok("CREATE TABLE d (x DOUBLE)");
  Ok("INSERT INTO d VALUES (0.0000001), (0.0000002), (1.0)");
  EXPECT_EQ(Run("SELECT x FROM d ORDER BY x"), "1e-07;2e-07;1");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM d GROUP BY x"), "1;1;1");
  EXPECT_EQ(Run("SELECT COUNT(DISTINCT x) FROM d"), "3");
}

TEST_F(SqlCorrectnessTest, JoinsMatchAcrossNumericTypes) {
  Ok("CREATE TABLE a (i INTEGER)");
  Ok("CREATE TABLE b (d DOUBLE)");
  Ok("INSERT INTO a VALUES (1), (2)");
  Ok("INSERT INTO b VALUES (1.0), (2.5)");
  EXPECT_EQ(Run("SELECT a.i, b.d FROM a JOIN b ON a.i = b.d"), "1|1");
}

TEST_F(SqlCorrectnessTest, GroupsDoNotRunTogether) {
  Ok("CREATE TABLE s (a VARCHAR(9), b VARCHAR(9), c BLOB)");
  Ok("INSERT INTO s VALUES ('x', 'yz', 'one'), ('xy', 'z', 'two')");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM s GROUP BY a, b"), "1;1");
  EXPECT_EQ(Run("SELECT COUNT(DISTINCT c) FROM s"), "2");
}

// --- the same question, through an index and without one ---------------------

TEST_F(SqlCorrectnessTest, AnIndexNeverChangesAnAnswer) {
  // Wide rows and few matches, so that the planner does pick the index.
  const std::string filler(300, 'x');
  for (const char* table : {"plain", "indexed"}) {
    const std::string name = table;
    Ok("CREATE TABLE " + name + " (i INTEGER, d DOUBLE, f FLOAT, day DATE, pad VARCHAR(400))");
    for (int batch = 0; batch < 20; ++batch) {
      std::string sql = "INSERT INTO " + name + " VALUES ";
      for (int k = 0; k < 100; ++k) {
        const int i = batch * 100 + k;
        const std::string n = std::to_string(i);
        sql += (k > 0 ? ",(" : "(") + n + "," + n + "," + n + ".1,'20" +
               std::to_string(10 + i % 80) + "-01-02','" + filler + "')";
      }
      Ok(sql);
    }
  }
  for (const char* column : {"i", "d", "f", "day"}) {
    Ok(std::string{"CREATE INDEX ix_"} + column + " ON indexed (" + column + ")");
  }
  int indexed = 0;
  for (const char* where :
       {"i = 5", "i = 5.0", "i = 5.5", "i = 4294967301", "i < 2.5", "i <= 2.5", "i > 1997.5",
        "i >= 1997.5", "i > 99999999999", "i > -99999999999 AND i < 3",
        "i BETWEEN 1.5 AND 3.5", "i = NULL", "i < NULL", "d = 7", "d < 3", "d BETWEEN 3 AND 5",
        "f = 7.1", "f < 3.1", "f >= 1998.1", "day = '2015-01-02'", "day < '2011-01-01'",
        "day > '2089-01-01 12:00:00'", "i = d AND i = 9", "i = d + 0 AND d < 4", "i = 1 + 1"}) {
    const std::string select = " WHERE " + std::string{where};
    const std::string scan = Run("SELECT COUNT(*), MIN(i), MAX(i) FROM plain" + select);
    EXPECT_EQ(Run("SELECT COUNT(*), MIN(i), MAX(i) FROM indexed" + select), scan) << where;
    EXPECT_FALSE(scan.starts_with("<")) << where << ": " << scan;
    if (Run("EXPLAIN SELECT pad FROM indexed" + select).find("index-scan") != std::string::npos) {
      ++indexed;
    }
  }
  EXPECT_GE(indexed, 10) << "too few of these used an index for the comparison to mean much";
}

// --- dates and booleans -------------------------------------------------------

TEST_F(SqlCorrectnessTest, DatesAreWrittenReadAndCompared) {
  Ok("CREATE TABLE e (d DATE, t TIMESTAMP)");
  Ok("INSERT INTO e VALUES ('2026-12-28', '2026-12-28 18:30:05.25')");
  Ok("INSERT INTO e VALUES ('1969-12-31', '1969-12-31 23:59:59')");
  EXPECT_EQ(Run("SELECT * FROM e ORDER BY d"),
            "1969-12-31|1969-12-31 23:59:59;2026-12-28|2026-12-28 18:30:05.250000");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM e WHERE d = '2026-12-28'"), "1");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM e WHERE d < '2000-01-01'"), "1");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM e WHERE d IN ('2026-12-28', '2001-01-01')"), "1");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM e WHERE t > d"), "2");
  EXPECT_EQ(Run("SELECT d + 4 FROM e WHERE d > '2026-01-01'"), "2027-01-01");
  EXPECT_EQ(Run("SELECT MAX(d) - MIN(d) FROM e"), "20816");
  Fails("INSERT INTO e (d) VALUES ('2026-02-30')", "not a date");
  Fails("INSERT INTO e (d) VALUES ('tomorrow')", "not a date");
  Fails("INSERT INTO e (t) VALUES ('2026-01-01 25:00:00')", "not a timestamp");
  Fails("SELECT d * 2 FROM e", "cannot apply");
}

TEST_F(SqlCorrectnessTest, BooleansCompare) {
  Ok("CREATE TABLE b (f BOOLEAN)");
  Ok("INSERT INTO b VALUES (TRUE), (FALSE), (NULL)");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM b WHERE f = TRUE"), "1");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM b WHERE f <> TRUE"), "1");
}

TEST_F(SqlCorrectnessTest, StringOperatorsNeedStrings) {
  Fails("SELECT 1 || 2", "needs strings");
  Fails("SELECT 1 LIKE 1", "needs strings");
  EXPECT_NE(Run("SELECT ? || 'x'", {Value::BigInt(1)}).find("needs strings"), std::string::npos);
}

// --- statements ---------------------------------------------------------------

TEST_F(SqlCorrectnessTest, ExplainDoesNotRunTheStatement) {
  Ok("CREATE TABLE t (id INTEGER)");
  Ok("INSERT INTO t VALUES (1), (2)");
  EXPECT_EQ(Run("EXPLAIN SELECT id FROM t"), "(project #0.0 (get t))");
  EXPECT_NE(Run("EXPLAIN DELETE FROM t").find("delete"), std::string::npos);
  Run("EXPLAIN DROP TABLE t");
  Run("EXPLAIN INSERT INTO t VALUES (3)");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM t"), "2");
}

TEST_F(SqlCorrectnessTest, OrderByPositionAndAlias) {
  Ok("CREATE TABLE t (id INTEGER, v INTEGER)");
  Ok("INSERT INTO t VALUES (1, 30), (2, 20), (3, 10)");
  EXPECT_EQ(Run("SELECT id FROM t ORDER BY 1 DESC"), "3;2;1");
  EXPECT_EQ(Run("SELECT * FROM t ORDER BY 2"), "3|10;2|20;1|30");
  EXPECT_EQ(Run("SELECT id, v * 2 AS twice FROM t ORDER BY twice"), "3|20;2|40;1|60");
  EXPECT_EQ(Run("SELECT v / 20 AS half, COUNT(*) FROM t GROUP BY half ORDER BY 1"), "0|1;1|2");
  Fails("SELECT id FROM t ORDER BY 2", "position 2");
  Fails("SELECT id FROM t ORDER BY 0", "position 0");
  Fails("SELECT DISTINCT v FROM t ORDER BY id", "DISTINCT");
  // An alias that hides the indexed column must not borrow the index's order.
  Ok("CREATE INDEX i ON t (id)");
  EXPECT_EQ(Run("SELECT -id AS id FROM t ORDER BY id LIMIT 3"), "-3;-2;-1");
}

TEST_F(SqlCorrectnessTest, UpdatesMayPassThroughEachOther) {
  Ok("CREATE TABLE t (id INTEGER, name VARCHAR(20))");
  Ok("CREATE UNIQUE INDEX u ON t (id)");
  Ok("INSERT INTO t VALUES (1, 'a'), (2, 'b'), (3, 'c')");
  Ok("UPDATE t SET id = id + 1");
  EXPECT_EQ(Run("SELECT id, name FROM t ORDER BY id"), "2|a;3|b;4|c");
  Fails("UPDATE t SET id = 9", "duplicate");
  EXPECT_EQ(Run("SELECT id FROM t ORDER BY id"), "2;3;4");
  Ok("UPDATE t SET name = name || '!' WHERE id IN (SELECT MAX(id) FROM t)");
  EXPECT_EQ(Run("SELECT name FROM t WHERE id = 4"), "c!");
}

TEST_F(SqlCorrectnessTest, SystemTablesAreReadOnly) {
  Ok("CREATE TABLE t (id INTEGER)");
  Fails("DELETE FROM slate_tables", "system table");
  Fails("UPDATE slate_columns SET name = 'x'", "system table");
  Fails("INSERT INTO slate_tables VALUES (9, 'x', 9)", "system table");
  Fails("CREATE INDEX i ON slate_tables (name)", "system table");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM slate_tables WHERE name = 't'"), "1");
}

// --- constraints and DDL ------------------------------------------------------

TEST_F(SqlCorrectnessTest, KeysAreEnforced) {
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, email VARCHAR(50) UNIQUE, a INTEGER, b INTEGER, "
     "UNIQUE (a, b))");
  Ok("INSERT INTO t VALUES (1, 'x', 1, 1), (2, NULL, 1, 2), (3, NULL, NULL, 2), (4, 'y', NULL, 2)");
  Fails("INSERT INTO t VALUES (1, 'z', 5, 5)", "duplicate key (1) in unique index 't_pkey'");
  Fails("INSERT INTO t VALUES (9, 'x', 5, 5)", "t_email_key");
  Fails("INSERT INTO t VALUES (9, 'z', 1, 2)", "t_a_b_key");
  Fails("INSERT INTO t VALUES (NULL, 'z', 5, 5)", "NOT NULL");
  Fails("INSERT INTO t (email) VALUES ('z')", "NOT NULL");
  Fails("UPDATE t SET id = 2 WHERE id = 1", "duplicate key");
  Fails("INSERT INTO t VALUES (7, 'q', 7, 7), (7, 'r', 8, 8)", "duplicate key");
  EXPECT_EQ(Run("SELECT id, email FROM t ORDER BY id"), "1|x;2|NULL;3|NULL;4|y");
  Fails("DROP INDEX t_pkey", "PRIMARY KEY");
  Fails("CREATE TABLE u (a INTEGER PRIMARY KEY, b INTEGER PRIMARY KEY)", "only one PRIMARY KEY");
  Fails("CREATE TABLE u (a INTEGER, PRIMARY KEY (z))", "unknown column");

  Shut();
  Open();
  Fails("INSERT INTO t VALUES (1, 'z', 5, 5)", "duplicate key");
  Ok("DELETE FROM t WHERE id = 1");
  Ok("INSERT INTO t VALUES (1, 'x', 1, 1)");
}

TEST_F(SqlCorrectnessTest, DefaultsAreApplied) {
  Ok("CREATE TABLE t (id INTEGER, n INTEGER DEFAULT 5 * 2, s VARCHAR(20) DEFAULT 'it''s', "
     "d DOUBLE NOT NULL DEFAULT -0.1, b BOOLEAN DEFAULT TRUE, day DATE DEFAULT '2026-12-28', "
     "e TEXT DEFAULT '', z INTEGER DEFAULT NULL)");
  const std::string row = "10|it's|-0.1|true|2026-12-28||NULL";
  Ok("INSERT INTO t (id) VALUES (1)");
  Shut();
  Open();
  Ok("INSERT INTO t (id) VALUES (2)");
  Ok("INSERT INTO t (id) SELECT id + 2 FROM t WHERE id = 1");
  Ok("INSERT INTO t (id, n) VALUES (4, NULL)");
  EXPECT_EQ(Run("SELECT * FROM t ORDER BY id"), "1|" + row + ";2|" + row + ";3|" + row +
                                                    ";4|NULL" + row.substr(2));
  Fails("CREATE TABLE u (a INTEGER DEFAULT 'x')", "DEFAULT");
  Fails("CREATE TABLE u (a INTEGER DEFAULT b, b INTEGER)", "b");
  Fails("CREATE TABLE u (a INTEGER DEFAULT 99999999999)", "out of range");
}

TEST_F(SqlCorrectnessTest, DroppingAndRecreating) {
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY)");
  Ok("CREATE INDEX extra ON t (id)");
  Ok("DROP TABLE t");
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY)");   // its index names are free again
  Ok("CREATE INDEX extra ON t (id)");
  Ok("DROP INDEX extra");
  Fails("DROP INDEX extra", "no such index");
  Ok("DROP INDEX IF EXISTS extra");
  Ok("DROP TABLE IF EXISTS nothing");
  Ok("CREATE TABLE IF NOT EXISTS t (other INTEGER)");
  Ok("CREATE INDEX IF NOT EXISTS t_pkey ON t (id)");
  Fails("CREATE TABLE t (id INTEGER)", "already exists");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM slate_indexes"), "1");
  Fails("DROP TABLE slate_tables", "system table");
  Ok("CREATE TABLE if (id INTEGER)");
  Ok("DROP TABLE if");
}

// --- several connections --------------------------------------------------------

TEST_F(SqlCorrectnessTest, ConnectionsDoNotSeeEachOthersUnfinishedWork) {
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER)");
  Ok("INSERT INTO t VALUES (1, 0)");
  // Read, then write what was read plus one. Without locks held to the end of
  // the transaction, some increments overwrite others.
  constexpr int kThreads = 4;
  constexpr int kEach = 25;
  std::atomic<int> unexpected{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      auto connection = database_->Connect().value();
      for (int done = 0; done < kEach;) {
        const std::vector<std::string> steps = {
            "BEGIN", "INSERT INTO t VALUES (" + std::to_string(1000 * (t + 1) + done) + ", 1)",
            "SELECT v FROM t WHERE id = 1", "UPDATE t SET v = v + 1 WHERE id = 1",
            "COMMIT"};
        bool ok = true;
        for (const std::string& sql : steps) {
          const Status s = connection->Execute(sql).status();
          if (s.ok()) continue;
          ok = false;
          if (s.code() != StatusCode::kDeadlock && s.code() != StatusCode::kTxnAborted) {
            ++unexpected;
          }
          break;
        }
        if (connection->in_transaction()) (void)connection->Rollback();
        if (ok) ++done;
      }
    });
  }
  // Someone else changing the schema meanwhile.
  for (int i = 0; i < 10; ++i) {
    Ok("CREATE TABLE side (n INTEGER PRIMARY KEY)");
    Ok("DROP TABLE side");
  }
  for (std::thread& thread : threads) thread.join();
  EXPECT_EQ(unexpected.load(), 0);
  EXPECT_EQ(Run("SELECT v FROM t WHERE id = 1"), "100");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM t"), "101");
}

TEST_F(SqlCorrectnessTest, ADeadlockRollsBackOneSideCompletely) {
  Ok("CREATE TABLE a (n INTEGER)");
  Ok("CREATE TABLE b (n INTEGER)");
  auto other = database_->Connect().value();
  Ok("BEGIN");
  Ok("INSERT INTO a VALUES (1)");
  ASSERT_TRUE(other->Execute("BEGIN").ok());
  ASSERT_TRUE(other->Execute("INSERT INTO b VALUES (2)").ok());
  Status theirs;
  std::thread thread([&] {
    theirs = other->Execute("INSERT INTO a VALUES (2)").status();
    if (theirs.ok()) theirs = other->Execute("COMMIT").status();
  });
  const Status ours = connection_->Execute("INSERT INTO b VALUES (1)").status();
  if (ours.ok()) Ok("COMMIT");
  thread.join();
  EXPECT_NE(ours.ok(), theirs.ok()) << ours.ToString() << " / " << theirs.ToString();
  const std::string survivor = ours.ok() ? "1" : "2";
  EXPECT_EQ(Run("SELECT n FROM a"), survivor);
  EXPECT_EQ(Run("SELECT n FROM b"), survivor);
}

// --- functions and CAST ----------------------------------------------------

TEST_F(SqlCorrectnessTest, StringFunctionsCountCharactersNotBytes) {
  EXPECT_EQ(Run("SELECT UPPER('abc'), lower('ABC'), LENGTH('héé'), TRIM('  a b ')"),
            "ABC|abc|3|a b");
  EXPECT_EQ(Run("SELECT SUBSTR('héllo', 2, 3), SUBSTRING('hello', 4), SUBSTR('hello', 0, 3), "
                "SUBSTR('hello', 9)"),
            "éll|lo|he|");
  EXPECT_EQ(Run("SELECT REPLACE('a-b-c', '-', '--'), REPLACE('abc', '', 'x')"), "a--b--c|abc");
  EXPECT_EQ(Run("SELECT 'é' LIKE '_', 'aéb' LIKE 'a%b', '%x' LIKE '%x', 'é' LIKE '__'"),
            "true|true|true|false");
  Fails("SELECT SUBSTR('hello', 1, -1)", "negative");
  Fails("SELECT UPPER(1)", "needs a string");
  Fails("SELECT UPPER()", "wrong number of arguments");
  Fails("SELECT NO_SUCH(1)", "no such function");
}

TEST_F(SqlCorrectnessTest, NumberFunctions) {
  EXPECT_EQ(Run("SELECT ABS(-3), ABS(-2.5), ROUND(2.5), ROUND(2.345, 1), ROUND(1250, -2), "
                "ROUND(-1250, -2), FLOOR(-1.5), CEIL(-1.5), FLOOR(7)"),
            "3|2.5|3|2.3|1300|-1300|-2|-1|7");
  Fails("SELECT ABS(-9223372036854775807 - 1)", "out of range");
  Fails("SELECT ROUND(9223372036854775807, -1)", "out of range");
}

TEST_F(SqlCorrectnessTest, FunctionsPassNullThroughExceptTheOnesAboutNull) {
  EXPECT_EQ(Run("SELECT UPPER(NULL), ABS(NULL), COALESCE(NULL, NULL, 3), COALESCE(NULL, NULL), "
                "NULLIF(1, 1), NULLIF(1, 2), CAST(NULL AS INTEGER)"),
            "NULL|NULL|3|NULL|NULL|1|NULL");
  // The second argument is an error that must never be worked out.
  EXPECT_EQ(Run("SELECT COALESCE(1, 1 / 0)"), "1");
  Fails("SELECT COALESCE(1, 'a')", "");
}

TEST_F(SqlCorrectnessTest, CastConvertsOrSaysWhyNot) {
  EXPECT_EQ(Run("SELECT CAST('42' AS INTEGER) + 1, CAST(42 AS VARCHAR(10)) || '!', "
                "CAST('abcdef' AS VARCHAR(3)), CAST(TRUE AS INTEGER), CAST(0 AS BOOLEAN)"),
            "43|42!|abc|1|false");
  EXPECT_EQ(Run("SELECT CAST('2026-12-28' AS DATE), DATE '2026-12-28' + 4, "
                "YEAR(DATE '2026-12-28'), MONTH('2026-12-28'), DAY('2026-12-28')"),
            "2026-12-28|2027-01-01|2026|12|28");
  Fails("SELECT CAST('4x' AS INTEGER)", "");
  Fails("SELECT CAST('2026-02-30' AS DATE)", "");
  Fails("SELECT CAST(99999999999 AS INTEGER)", "out of range");
  Fails("SELECT CAST(DATE '2026-12-28' AS BOOLEAN)", "cannot CAST");
}

TEST_F(SqlCorrectnessTest, FunctionsWorkEverywhereAnExpressionDoes) {
  Ok("CREATE TABLE p (id INTEGER PRIMARY KEY, name VARCHAR(5), n INTEGER)");
  Ok("INSERT INTO p VALUES (1, 'Ann', 5), (2, 'ann', -7), (3, 'Bob', NULL)");
  Ok("INSERT INTO p VALUES (4, 'ééééé', 0)");   // five characters, ten bytes
  Fails("INSERT INTO p VALUES (5, 'éééééé', 0)", "VARCHAR");
  EXPECT_EQ(Run("SELECT LOWER(name), COUNT(*), SUM(ABS(n)) FROM p WHERE id < 4 "
                "GROUP BY LOWER(name) HAVING MAX(LENGTH(name)) = 3 ORDER BY LOWER(name)"),
            "ann|2|12;bob|1|NULL");
  EXPECT_EQ(Run("SELECT ROUND(AVG(n), 2) FROM p"), "-0.67");
  EXPECT_EQ(Run("SELECT name FROM p WHERE id = CAST('3' AS INTEGER)"), "Bob");
  EXPECT_EQ(Run("SELECT id FROM p WHERE id = ABS(n) - 3"), "");
  Ok("UPDATE p SET name = UPPER(name) WHERE COALESCE(n, 0) = 0");
  EXPECT_EQ(Run("SELECT name FROM p WHERE id = 3"), "BOB");
  EXPECT_EQ(Run("SELECT UPPER(?), ABS(?)", {Value::Varchar("q"), Value::BigInt(-4)}), "Q|4");
  Fails("SELECT SUM(COUNT(*)) FROM p", "nested");
}

TEST_F(SqlCorrectnessTest, OtherNamesForTypes) {
  Ok("CREATE TABLE y (a SMALLINT, b REAL, c BOOL, d CHAR(2))");
  Ok("INSERT INTO y VALUES (1, 1.5, TRUE, 'ab')");
  EXPECT_EQ(Run("SELECT * FROM y"), "1|1.5|true|ab");
  Fails("CREATE TABLE z (a MONEY)", "no such type");
}

// --- joins and nested queries ----------------------------------------------

// A hash join finds pairs by their equal keys. It used to stop there, and the rest
// of the ON condition was never looked at.
TEST_F(SqlCorrectnessTest, AJoinAppliesItsWholeCondition) {
  Ok("CREATE TABLE a (id INTEGER, x INTEGER)");
  Ok("CREATE TABLE b (id INTEGER, y INTEGER)");
  Ok("INSERT INTO a VALUES (1, 10), (2, 20), (3, 30)");
  Ok("INSERT INTO b VALUES (1, 5), (1, 50), (2, 5), (4, 5)");
  EXPECT_EQ(Run("SELECT a.id, b.y FROM a JOIN b ON a.id = b.id AND b.y > 10"), "1|50");
  EXPECT_EQ(Run("SELECT a.id, b.y FROM a LEFT JOIN b ON a.id = b.id AND b.y > 10 ORDER BY 1"),
            "1|50;2|NULL;3|NULL");
  EXPECT_EQ(Run("SELECT a.id, b.id, b.y FROM a RIGHT JOIN b ON a.id = b.id AND b.y > 10 "
                "ORDER BY 2, 3"),
            "NULL|1|5;1|1|50;NULL|2|5;NULL|4|5");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM a FULL JOIN b ON a.id = b.id AND a.x < b.y"), "6");
}

// The inner query's groups used to mix with the outer's.
TEST_F(SqlCorrectnessTest, AGroupedSubqueryInsideAGroupedQuery) {
  Ok("CREATE TABLE t (d INTEGER, x INTEGER)");
  Ok("CREATE TABLE u (k INTEGER, y INTEGER)");
  Ok("INSERT INTO t VALUES (1, 10), (1, 20), (2, 30)");
  Ok("INSERT INTO u VALUES (7, 100), (7, 200), (8, 300)");
  EXPECT_EQ(Run("SELECT d, SUM(x) FROM t WHERE d IN (SELECT k - 6 FROM u GROUP BY k) "
                "GROUP BY d ORDER BY d"),
            "1|30;2|30");
  EXPECT_EQ(Run("SELECT d, (SELECT COUNT(*) FROM u GROUP BY k ORDER BY k LIMIT 1), x FROM t "
                "GROUP BY d, x ORDER BY x"),
            "1|2|10;1|2|20;2|2|30");
  EXPECT_EQ(Run("SELECT x FROM t WHERE x = (SELECT MAX(x) FROM t WHERE x < "
                "(SELECT MAX(x) FROM t))"),
            "20");
}

TEST_F(SqlCorrectnessTest, SubqueriesReadTheRowAroundThem) {
  Ok("CREATE TABLE c (id INTEGER PRIMARY KEY, name VARCHAR(10))");
  Ok("CREATE TABLE o (id INTEGER PRIMARY KEY, cust INTEGER, amt INTEGER)");
  Ok("INSERT INTO c VALUES (1, 'ann'), (2, 'bob'), (3, 'cy')");
  Ok("INSERT INTO o VALUES (3, 1, 10), (4, 1, 20), (5, 2, 5)");
  EXPECT_EQ(Run("SELECT name FROM c WHERE NOT EXISTS (SELECT 1 FROM o WHERE cust = c.id)"), "cy");
  EXPECT_EQ(Run("SELECT name, (SELECT SUM(amt) FROM o WHERE cust = c.id) FROM c ORDER BY id"),
            "ann|30;bob|5;cy|NULL");
  // `c.id` is the outer one although `o` has an indexed id too.
  EXPECT_EQ(Run("SELECT name FROM c WHERE EXISTS (SELECT 1 FROM o WHERE c.id = 3)"), "cy");
  EXPECT_EQ(Run("SELECT cust, SUM(amt), (SELECT name FROM c WHERE c.id = o.cust) FROM o "
                "GROUP BY cust ORDER BY cust"),
            "1|30|ann;2|5|bob");
  Fails("SELECT cust, (SELECT name FROM c WHERE c.id = o.amt) FROM o GROUP BY cust", "GROUP BY");
  Fails("SELECT (SELECT amt FROM o WHERE cust = c.id) FROM c", "more than one row");
  Ok("UPDATE c SET name = (SELECT 'n' || CAST(MAX(amt) AS TEXT) FROM o WHERE cust = c.id) "
     "WHERE id IN (SELECT cust FROM o)");
  EXPECT_EQ(Run("SELECT name FROM c ORDER BY id"), "n20;n5;cy");
  Ok("DELETE FROM c WHERE NOT EXISTS (SELECT 1 FROM o WHERE cust = c.id)");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM c"), "2");
  // Both rows see the table as it was before the statement.
  Ok("INSERT INTO o VALUES ((SELECT MAX(id) FROM o) + 1, 9, (SELECT COUNT(*) FROM o)), "
     "((SELECT MAX(id) FROM o) + 2, 9, (SELECT COUNT(*) FROM o))");
  EXPECT_EQ(Run("SELECT id, amt FROM o WHERE cust = 9 ORDER BY id"), "6|3;7|3");
}

TEST_F(SqlCorrectnessTest, QueriesAsTables) {
  Ok("CREATE TABLE t (d INTEGER, x INTEGER)");
  Ok("INSERT INTO t VALUES (1, 10), (1, 20), (2, 30)");
  EXPECT_EQ(Run("SELECT s.d, s.total FROM (SELECT d, SUM(x) AS total FROM t GROUP BY d) s "
                "WHERE s.total > 5 ORDER BY s.d DESC"),
            "2|30;1|30");
  EXPECT_EQ(Run("SELECT MAX(n) FROM (SELECT COUNT(*) FROM t GROUP BY d) AS g (n)"), "2");
  EXPECT_EQ(Run("SELECT * FROM (SELECT x FROM t ORDER BY d DESC, x LIMIT 2) s"), "30;10");
  EXPECT_EQ(Run("WITH big AS (SELECT * FROM t WHERE x > 10), n (c) AS (SELECT COUNT(*) FROM big) "
                "SELECT big.x, n.c FROM big CROSS JOIN n ORDER BY 1"),
            "20|2;30|2");
  Fails("SELECT d FROM (SELECT d, x AS d FROM t) s", "ambiguous");
  Fails("SELECT * FROM (SELECT 1) AS s (a, b)", "columns");
  Fails("WITH a AS (SELECT * FROM a) SELECT * FROM a", "no such table");
  Fails("WITH RECURSIVE r AS (SELECT 1) SELECT * FROM r", "not supported");
}

TEST_F(SqlCorrectnessTest, SetOperations) {
  Ok("CREATE TABLE p (n INTEGER)");
  Ok("CREATE TABLE q (n INTEGER, s VARCHAR(5))");
  Ok("INSERT INTO p VALUES (1), (2), (2), (NULL)");
  Ok("INSERT INTO q VALUES (2, 'a'), (3, 'b'), (NULL, 'c')");
  EXPECT_EQ(Run("SELECT n FROM p UNION SELECT n FROM q ORDER BY n"), "NULL;1;2;3");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM (SELECT n FROM p UNION ALL SELECT n FROM q) u"), "7");
  EXPECT_EQ(Run("SELECT n FROM p EXCEPT SELECT n FROM q"), "1");
  EXPECT_EQ(Run("SELECT n FROM p INTERSECT SELECT n FROM q ORDER BY 1 DESC LIMIT 1"), "2");
  // INTERSECT first, whatever the order they are written in.
  EXPECT_EQ(Run("SELECT 1 UNION SELECT 2 INTERSECT SELECT 3"), "1");
  EXPECT_EQ(Run("SELECT 1 UNION ALL SELECT 2.5 ORDER BY 1"), "1;2.5");
  EXPECT_EQ(Run("SELECT x FROM (SELECT 2 AS x UNION SELECT NULL) u WHERE x = 2"), "2");
  Ok("INSERT INTO p SELECT n FROM q UNION SELECT 9");
  EXPECT_EQ(Run("SELECT COUNT(*), MAX(n) FROM p"), "8|9");
  Fails("SELECT n FROM p UNION SELECT n, s FROM q", "same number of columns");
  Fails("SELECT n FROM p UNION SELECT s FROM q", "cannot combine");
}

TEST_F(SqlCorrectnessTest, UpdateAndDeleteFindRowsThroughAnIndex) {
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER)");
  std::string sql = "INSERT INTO t VALUES (0, 0)";
  for (int i = 1; i < 2000; ++i) sql += ", (" + std::to_string(i) + ", 0)";
  Ok(sql);
  EXPECT_NE(connection_->Explain("UPDATE t SET v = 1 WHERE id = 7").value().find("index-scan"),
            std::string::npos);
  Ok("UPDATE t SET v = 1 WHERE id = 7");
  Ok("UPDATE t SET id = id + 5000 WHERE id >= 1990 AND id < 1995");   // moves its own key
  Ok("DELETE FROM t WHERE id = 8");
  EXPECT_EQ(Run("SELECT COUNT(*), SUM(v), MAX(id) FROM t"), "1999|1|6994");
  EXPECT_EQ(Run("SELECT id FROM t WHERE v = 1"), "7");
}

TEST_F(SqlCorrectnessTest, DeepNestingIsAnErrorOnAnyThread) {
  Ok("CREATE TABLE t (id INTEGER)");
  Ok("INSERT INTO t VALUES (1)");
  std::vector<std::string> statements;
  for (const int depth : {100, 1000, 20000}) {
    std::string minus = "SELECT ";
    std::string either = "SELECT id FROM t WHERE id = 0";
    std::string nested = "SELECT 1";
    for (int i = 0; i < depth; ++i) minus += "-(";
    minus += "id" + std::string(static_cast<size_t>(depth), ')') + " FROM t";
    for (int i = 0; i < depth; ++i) either += " OR id = 1";
    std::string open;
    for (int i = 0; i < depth; ++i) open += "SELECT id FROM t WHERE id IN (";
    nested = open + nested + std::string(static_cast<size_t>(depth), ')');
    statements.insert(statements.end(), {minus, either, nested});
  }
  const auto run_all = [&] {
    for (const std::string& sql : statements) {
      auto result = connection_->Execute(sql);
      if (!result.ok()) {
        EXPECT_TRUE(result.status().ToString().find("nested") != std::string::npos ||
                    result.status().ToString().find("too many") != std::string::npos)
            << result.status().ToString();
      }
    }
  };
  run_all();
  std::thread(run_all).join();   // on macOS, with a sixteenth of the stack
}

// --- ALTER TABLE -----------------------------------------------------------

TEST_F(SqlCorrectnessTest, AlterTableAddsAndDropsColumns) {
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, a INTEGER, b VARCHAR(10) UNIQUE, c INTEGER)");
  Ok("CREATE INDEX t_c ON t (c)");
  Ok("INSERT INTO t VALUES (1, 10, 'x', 100), (2, 20, NULL, 200)");
  Ok("ALTER TABLE t ADD COLUMN d VARCHAR(5) NOT NULL DEFAULT 'new'");
  Ok("ALTER TABLE t ADD e INTEGER");
  Ok("INSERT INTO t (id) VALUES (3)");
  EXPECT_EQ(Run("SELECT * FROM t ORDER BY id"),
            "1|10|x|100|new|NULL;2|20|NULL|200|new|NULL;3|NULL|NULL|NULL|new|NULL");
  Ok("ALTER TABLE t DROP COLUMN a");
  EXPECT_EQ(Run("SELECT * FROM t WHERE c = 200"), "2|NULL|200|new|NULL");
  // The indexes came along, and point at the right columns.
  Fails("INSERT INTO t (id) VALUES (3)", "duplicate");
  Fails("INSERT INTO t (id, b) VALUES (4, 'x')", "duplicate");
  EXPECT_EQ(Run("SELECT c FROM t ORDER BY c LIMIT 100"), "NULL;100;200");
  EXPECT_NE(connection_->Explain("SELECT c FROM t ORDER BY c LIMIT 100").value().find("t_c"),
            std::string::npos);

  Fails("ALTER TABLE t DROP COLUMN id", "PRIMARY KEY");
  Fails("ALTER TABLE t DROP COLUMN c", "t_c");
  Fails("ALTER TABLE t DROP COLUMN nope", "no such column");
  Fails("ALTER TABLE t ADD COLUMN c INTEGER", "c");
  Fails("ALTER TABLE t ADD COLUMN f INTEGER NOT NULL", "DEFAULT");
  Fails("ALTER TABLE t ADD COLUMN f INTEGER UNIQUE", "UNIQUE INDEX");
  Fails("ALTER TABLE slate_tables ADD COLUMN f INTEGER", "system table");
  Fails("ALTER TABLE t FROB", "ADD, DROP or RENAME");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM slate_tables WHERE name LIKE 't%'"), "1");
  Shut();
  Open();
  EXPECT_EQ(Run("SELECT * FROM t WHERE id = 1"), "1|x|100|new|NULL");
}

TEST_F(SqlCorrectnessTest, AlterTableRenames) {
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, a INTEGER, add INTEGER)");
  Ok("CREATE TABLE other (x INTEGER)");
  Ok("INSERT INTO t VALUES (1, 10, 0)");
  Ok("ALTER TABLE t RENAME COLUMN a TO b");
  Ok("ALTER TABLE t RENAME add TO to");
  Ok("ALTER TABLE t RENAME TO people");
  EXPECT_EQ(Run("SELECT b, to FROM people WHERE id = 1"), "10|0");
  Fails("SELECT * FROM t", "no such table");
  Fails("SELECT a FROM people", "no such column");
  Fails("ALTER TABLE people RENAME TO OTHER", "already exists");
  Fails("ALTER TABLE people RENAME TO slate_tables", "slate_tables");
  Fails("ALTER TABLE people RENAME COLUMN b TO ID", "ID");
  Ok("ALTER TABLE people RENAME TO People");
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY)");   // the old name is free again
  Shut();
  Open();
  EXPECT_EQ(Run("SELECT b FROM people"), "10");
}

TEST_F(SqlCorrectnessTest, AlterTableRollsBack) {
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, a INTEGER)");
  Ok("CREATE INDEX t_a ON t (a)");
  Ok("INSERT INTO t VALUES (1, 10), (2, 20)");
  Ok("BEGIN");
  Ok("INSERT INTO t VALUES (3, 30)");
  Ok("ALTER TABLE t ADD COLUMN b INTEGER DEFAULT 7");
  Ok("INSERT INTO t VALUES (4, 40, 8)");
  Fails("ALTER TABLE t ADD COLUMN c INTEGER NOT NULL", "DEFAULT");   // undoes only itself
  Ok("ALTER TABLE t RENAME TO u");
  Ok("ALTER TABLE u RENAME COLUMN a TO z");
  EXPECT_EQ(Run("SELECT z, b FROM u ORDER BY z"), "10|7;20|7;30|7;40|8");
  Ok("ROLLBACK");
  EXPECT_EQ(Run("SELECT * FROM t ORDER BY a LIMIT 100"), "1|10;2|20");
  Fails("INSERT INTO t VALUES (1, 1)", "duplicate");
  Ok("INSERT INTO t VALUES (3, 30)");
  Shut();
  Open();
  EXPECT_EQ(Run("SELECT * FROM t ORDER BY a LIMIT 100"), "1|10;2|20;3|30");
}

// A rename moves no storage, and undoing one used to be forgotten for that reason.
TEST_F(SqlCorrectnessTest, RenamesAloneRollBack) {
  Ok("CREATE TABLE t (id INTEGER, a INTEGER)");
  Ok("INSERT INTO t VALUES (1, 10)");
  Ok("BEGIN");
  Ok("ALTER TABLE t RENAME COLUMN a TO b");
  Ok("ROLLBACK");
  EXPECT_EQ(Run("SELECT a FROM t"), "10");
  Fails("SELECT b FROM t", "no such column");
  Ok("BEGIN");
  Ok("ALTER TABLE t RENAME TO u");
  Ok("ROLLBACK");
  EXPECT_EQ(Run("SELECT a FROM t"), "10");
  Fails("SELECT a FROM u", "no such table");
}

// --- closing ---------------------------------------------------------------

// Closing used to keep whatever an open transaction had done so far.
TEST_F(SqlCorrectnessTest, ClosingRollsBackOpenTransactions) {
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER)");
  Ok("INSERT INTO t VALUES (1, 1), (2, 2)");
  Ok("BEGIN");
  Ok("DELETE FROM t WHERE id = 1");
  Ok("UPDATE t SET v = 99");
  Ok("CREATE TABLE unfinished (x INTEGER)");
  ASSERT_TRUE(database_->Close().ok());
  EXPECT_FALSE(connection_->in_transaction());
  // The connection outlives what it was connected to, and says so.
  Fails("SELECT * FROM t", "closed");
  EXPECT_FALSE(connection_->Begin().ok());
  EXPECT_FALSE(database_->Connect().ok());
  database_.reset();
  Fails("SELECT * FROM t", "closed");
  Open();
  EXPECT_EQ(Run("SELECT * FROM t ORDER BY id"), "1|1;2|2");
  Fails("SELECT * FROM unfinished", "no such table");
}

// One connection holds a lock, another waits for it, and the database closes.
TEST_F(SqlCorrectnessTest, ClosingDoesNotWaitOnItself) {
  Ok("CREATE TABLE t (id INTEGER)");
  Ok("BEGIN");
  Ok("INSERT INTO t VALUES (1)");
  auto other = database_->Connect().value();
  std::atomic<bool> started{false};
  std::thread waiter([&] {
    started = true;
    (void)other->Execute("INSERT INTO t VALUES (2)");
  });
  while (!started) std::this_thread::yield();
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  const auto begin = std::chrono::steady_clock::now();
  EXPECT_TRUE(database_->Close().ok());
  EXPECT_LT(std::chrono::steady_clock::now() - begin, std::chrono::seconds(10));
  waiter.join();
  other.reset();
  Shut();
  Open();
  const std::string rows = Run("SELECT id FROM t");
  EXPECT_TRUE(rows.empty() || rows == "2") << rows;   // never the unfinished 1
}

// --- the log ---------------------------------------------------------------

TEST_F(SqlCorrectnessTest, TheLogDoesNotGrowForever) {
  Shut();
  DatabaseOptions options;
  options.synchronous = false;
  options.log_limit_bytes = 64 * 1024;
  const auto open = [&] {
    auto database = Database::Open(dir_ / "s.slate", options);
    ASSERT_TRUE(database.ok()) << database.status().ToString();
    database_ = std::move(database).value();
    connection_ = database_->Connect().value();
  };
  // Every file but the database itself.
  const auto log_bytes = [&] {
    uintmax_t bytes = 0;
    for (const auto& file : fs::directory_iterator(dir_)) {
      if (file.path().filename() != "s.slate") bytes += file.file_size();
    }
    return bytes;
  };
  open();
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, v VARCHAR(200))");
  Ok("INSERT INTO t VALUES (0, '')");
  uintmax_t largest = 0;
  for (int i = 1; i <= 2000; ++i) {
    Ok("INSERT INTO t VALUES (" + std::to_string(i) + ", '" + std::string(150, 'x') + "')");
    largest = std::max(largest, log_bytes());
  }
  EXPECT_LT(largest, 256u * 1024);

  // An open transaction still needs the log, however long it gets.
  Ok("BEGIN");
  for (int i = 0; i < 1000; ++i) Ok("UPDATE t SET v = 'changed' WHERE id = " + std::to_string(i));
  Ok("ROLLBACK");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM t WHERE v = 'changed'"), "0");

  Shut();
  EXPECT_LT(log_bytes(), 4096u);
  open();
  EXPECT_EQ(Run("SELECT COUNT(*), MIN(id), MAX(id) FROM t"), "2001|0|2000");
  Ok("INSERT INTO t VALUES (2001, 'after')");
  Shut();
  open();
  EXPECT_EQ(Run("SELECT v FROM t WHERE id = 2001"), "after");
}

TEST_F(SqlCorrectnessTest, ReadingDoesNotWriteToTheLog) {
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, v INTEGER)");
  Ok("INSERT INTO t VALUES (1, 10), (2, 20)");
  const auto log_size = [&] {
    // The log is written behind the scenes; closing would empty it, so wait.
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    return fs::file_size(dir_ / "s.slate.wal");
  };
  const uint64_t before = log_size();
  for (int i = 0; i < 200; ++i) {
    ASSERT_EQ(Run("SELECT v FROM t WHERE id = 2"), "20");
    ASSERT_EQ(Run("SELECT SUM(v) FROM t"), "30");
  }
  Ok("BEGIN");
  ASSERT_EQ(Run("SELECT COUNT(*) FROM t"), "2");
  Ok("COMMIT");
  EXPECT_EQ(log_size(), before);
}

// Money moves between accounts while others add it all up. A sum that is ever
// off means a reader was let in beside a writer.
TEST_F(SqlCorrectnessTest, ConcurrentReadersSeeOnlyWholeTransactions) {
  Ok("CREATE TABLE a (id INTEGER PRIMARY KEY, v INTEGER)");
  Ok("CREATE TABLE b (id INTEGER PRIMARY KEY, v INTEGER)");
  Ok("INSERT INTO a VALUES (1, 500), (2, 500)");
  Ok("INSERT INTO b VALUES (1, 500), (2, 500)");

  std::atomic<int> wrong{0}, moved{0}, unexpected{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 8; ++t) {
    threads.emplace_back([&, t] {
      auto connection = database_->Connect().value();
      for (int i = 0; i < 30; ++i) {
        if (t % 4 != 0) {   // a reader
          auto sum = connection->Execute(
              "SELECT (SELECT SUM(v) FROM a) + (SELECT SUM(v) FROM b)");
          // It may lose a deadlock against a writer, but nothing else.
          if (!sum.ok()) unexpected += sum.status().code() != StatusCode::kDeadlock;
          else if (sum.value().rows[0].values[0].ToString() != "2000") ++wrong;
          continue;
        }
        // The two writers take the tables in opposite orders, so they deadlock
        // now and then, with each other or with a reader. The loser is rolled back
        // whole, which is fine.
        const std::string from = t == 0 ? "a" : "b", to = t == 0 ? "b" : "a";
        if (!connection->Execute("BEGIN").ok()) ++unexpected;
        const bool ok = connection->Execute("UPDATE " + from + " SET v = v - 1 WHERE id = 1").ok() &&
                        connection->Execute("UPDATE " + to + " SET v = v + 1 WHERE id = 2").ok();
        if (ok && connection->Execute("COMMIT").ok()) ++moved;
      }
    });
  }
  for (auto& thread : threads) thread.join();
  EXPECT_EQ(wrong, 0);
  EXPECT_EQ(unexpected, 0);
  EXPECT_GT(moved, 0);
  EXPECT_EQ(Run("SELECT (SELECT SUM(v) FROM a) + (SELECT SUM(v) FROM b)"), "2000");
}

// Looking a table up takes no lock of its own, so this rests on what a statement
// locks first. If that ever let a reader in beside DDL, TSan would say so here,
// and most likely the answers would too.
TEST_F(SqlCorrectnessTest, ConcurrentReadersWhileTheCatalogChanges) {
  Ok("CREATE TABLE kept (id INTEGER PRIMARY KEY, v INTEGER)");
  Ok("INSERT INTO kept VALUES (1, 10), (2, 20), (3, 30)");
  Ok("CREATE VIEW big AS SELECT id FROM kept WHERE v > 15");

  std::atomic<int> wrong{0}, changed{0};
  std::atomic<bool> stop{false};
  std::vector<std::thread> threads;
  for (int t = 0; t < 2; ++t) {
    threads.emplace_back([&, t] {
      auto connection = database_->Connect().value();
      const std::string n = std::to_string(t);
      const auto run = [&](const std::string& sql) {
        const auto result = connection->Execute(sql);
        // Losing a deadlock, or to another upgrade, is the only excuse.
        if (!result.ok() && result.status().code() != StatusCode::kDeadlock &&
            result.status().code() != StatusCode::kTxnAborted) {
          ++wrong;
          ADD_FAILURE() << sql << ": " << result.status().ToString();
        }
        if (result.ok()) ++changed;
        return result.ok();
      };
      const auto must = [&](const std::string& sql) {
        for (int tries = 0; !run(sql) && tries < 50; ++tries) {
        }
      };
      for (int i = 0; i < 12; ++i) {
        must("CREATE TABLE t" + n + " (id INTEGER PRIMARY KEY, v INTEGER)");
        must("INSERT INTO t" + n + " VALUES (1, 1), (2, 2)");
        must("CREATE INDEX i" + n + " ON t" + n + " (v)");
        must("CREATE VIEW w" + n + " AS SELECT id FROM t" + n);
        must("DROP VIEW w" + n);
        must("ALTER TABLE t" + n + " RENAME COLUMN v TO x");
        // Rolling back reloads the whole catalog, readers' tables included.
        if (run("BEGIN") && run("SELECT COUNT(*) FROM kept") && run("DROP TABLE t" + n) &&
            run("CREATE TABLE u" + n + " (id INTEGER)")) {
          (void)run("ROLLBACK");
        }
        must("DROP TABLE t" + n);
      }
    });
  }
  for (int t = 0; t < 6; ++t) {
    threads.emplace_back([&, t] {
      auto connection = database_->Connect().value();
      while (!stop) {
        const auto sum = connection->Execute(t % 2 == 0 ? "SELECT SUM(v) FROM kept"
                                                        : "SELECT SUM(id) FROM big");
        if (sum.ok()) {
          if (sum.value().rows[0].values[0].ToString() != (t % 2 == 0 ? "60" : "5")) ++wrong;
        } else if (sum.status().code() != StatusCode::kDeadlock) {
          ++wrong;
        }
      }
    });
  }
  threads[0].join();
  threads[1].join();
  stop = true;
  for (size_t t = 2; t < threads.size(); ++t) threads[t].join();
  EXPECT_EQ(wrong, 0);
  EXPECT_GT(changed, 100);
  EXPECT_EQ(Run("SELECT name FROM slate_tables WHERE table_oid >= 100"), "kept");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM slate_views"), "1");
}

// A table that is changed all the time, next to one that keeps pushing it out of
// a small cache, which is what it takes for two threads to miss the same page
// while a third page is written out. One of the two copies was then forgotten,
// and committed changes with it.
TEST(ConcurrentSql, NoChangeIsLostWhenTheCacheIsTooSmall) {
  namespace fs = std::filesystem;
  const fs::path dir = fs::temp_directory_path() / ("slate_small_" + std::to_string(::getpid()));
  fs::create_directories(dir);
  {
    DatabaseOptions options;
    options.buffer_pool_bytes = 512 * 1024;
    auto opened = Database::Open((dir / "t.slate").string(), options);
    ASSERT_TRUE(opened.ok()) << opened.status().ToString();
    Database& database = *opened.value();
    constexpr int kSmall = 240, kLarge = 3000;
    {
      auto c = database.Connect().value();
      for (const auto& [name, count] : {std::pair{"small", kSmall}, std::pair{"large", kLarge}}) {
        const std::string table = name;
        ASSERT_TRUE(c->Execute("CREATE TABLE " + table + " (n INTEGER, s VARCHAR(400))").ok());
        std::string sql = "INSERT INTO " + table + " VALUES ";
        for (int i = 0; i < count; ++i) {
          sql += (i > 0 ? ", (0, '" : "(0, '") + std::string(300, 'a') + "')";
        }
        ASSERT_TRUE(c->Execute(sql).ok());
      }
    }

    std::atomic<bool> stop{false};
    std::atomic<int> committed{0}, scans{0}, wrong{0}, failed{0};
    std::vector<std::thread> threads;
    for (const bool small : {true, false}) {
      threads.emplace_back([&, small] {
        auto c = database.Connect().value();
        const std::string sql =
            std::string{"UPDATE "} + (small ? "small" : "large") + " SET n = n + 1";
        while (!stop) {
          if (!c->Execute(sql).ok()) ++failed;
          else if (small) ++committed;
          std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
      });
    }
    for (int t = 0; t < 6; ++t) {
      threads.emplace_back([&] {
        auto c = database.Connect().value();
        while (!stop) {
          const int least = committed;
          auto result = c->Execute("SELECT COUNT(*), MIN(n), MAX(n) FROM small");
          if (!result.ok()) {
            ++failed;
            continue;
          }
          const auto& values = result.value().rows[0].values;
          if (values[0].AsBigInt() != kSmall || values[1].AsInteger() != values[2].AsInteger() ||
              values[1].AsInteger() < least) {
            ++wrong;
            stop = true;
          }
          ++scans;
        }
      });
    }
    for (int i = 0; i < 300 && !stop; ++i) {
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    stop = true;
    for (auto& thread : threads) thread.join();
    EXPECT_EQ(wrong, 0) << "after " << committed << " updates and " << scans << " scans";
    EXPECT_EQ(failed, 0);
    EXPECT_GT(committed, 0);
    EXPECT_GT(scans, 0);
  }
  std::error_code ec;
  fs::remove_all(dir, ec);
}

}  // namespace
}  // namespace slate
