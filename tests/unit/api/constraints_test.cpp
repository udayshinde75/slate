// CHECK, FOREIGN KEY and views, through SQL.
#include "sql_fixture.h"

#include <thread>

namespace slate {
namespace {

class CheckTest : public SqlTest {};
class ForeignKeyTest : public SqlTest {
 protected:
  void Reopen() {
    Shut();
    Open();
  }
};
class ViewTest : public ForeignKeyTest {};

// --- CHECK -------------------------------------------------------------------

TEST_F(CheckTest, HoldsForInsertAndUpdate) {
  Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, price DECIMAL(8, 2) DEFAULT 5 NOT NULL "
     "CHECK (price >= 0), low INTEGER, high INTEGER, CONSTRAINT ordered CHECK (low <= high), "
     "kind VARCHAR(5) CHECK (kind IN ('a', 'it''s')))");
  Ok("INSERT INTO t VALUES (1, 1.5, 1, 2, 'a'), (2, 0, NULL, 1, NULL), (3, 9, 3, 3, 'it''s')");
  Fails("INSERT INTO t VALUES (4, -0.01, 1, 2, 'a')", "t_price_check");
  Fails("INSERT INTO t VALUES (4, 1, 2, 1, 'a')", "'ordered'");
  Fails("INSERT INTO t VALUES (4, 1, 1, 2, 'b')", "t_kind_check");
  Fails("INSERT INTO t VALUES (4, 1, 1, 2, 'a'), (5, 1, 2, 1, 'a')", "ordered");
  Fails("INSERT INTO t SELECT id + 10, price, high + 1, low, kind FROM t", "ordered");
  Fails("UPDATE t SET low = 9 WHERE id = 1", "ordered");
  Fails("UPDATE t SET price = price - 1", "t_price_check");
  Ok("UPDATE t SET low = 9, high = 9 WHERE id = 1");
  EXPECT_EQ(Run("SELECT * FROM t ORDER BY id"),
            "1|1.50|9|9|a;2|0.00|NULL|1|NULL;3|9.00|3|3|it's");
  // Judged on the value as stored: -0.001 is 0.00 by then.
  Ok("INSERT INTO t (id, price) VALUES (4, -0.001)");
  Shut();
  Open();
  Fails("UPDATE t SET low = 10 WHERE id = 1", "ordered");
}

TEST_F(CheckTest, RefusesWhatItCannotJudge) {
  Ok("CREATE TABLE o (a INTEGER)");
  Fails("CREATE TABLE t (a INTEGER CHECK (a + 1))", "requires BOOLEAN");
  Fails("CREATE TABLE t (a INTEGER CHECK (b > 1))", "no such column");
  Fails("CREATE TABLE t (a INTEGER CHECK (a IN (SELECT a FROM o)))", "subquery");
  Fails("CREATE TABLE t (a INTEGER CHECK (SUM(a) > 1))", "aggregate");
  Fails("CREATE TABLE t (a INTEGER CHECK (a > ?))", "parameter");
  Fails("CREATE TABLE t (a INTEGER, CONSTRAINT c CHECK (a > 1), CONSTRAINT C CHECK (a > 2))",
        "already has");
  Fails("CREATE TABLE t (a INTEGER CONSTRAINT x)", "expected a constraint");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM slate_constraints"), "0");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM slate_tables WHERE name = 't'"), "0");
}

TEST_F(CheckTest, FollowsAlterTable) {
  Ok("CREATE TABLE t (id INTEGER, a INTEGER, b INTEGER, CONSTRAINT c CHECK (t.b > 0 AND "
     "CAST(b AS INTEGER) < 100 AND b <> 50))");
  Ok("INSERT INTO t VALUES (1, 2, 3)");
  Fails("ALTER TABLE t DROP COLUMN b", "'c'");
  Ok("ALTER TABLE t DROP COLUMN a");
  Fails("INSERT INTO t VALUES (2, 0)", "'c'");
  Ok("ALTER TABLE t RENAME COLUMN b TO \"big \"\"b\"\"\"");
  Fails("INSERT INTO t VALUES (2, 50)", "'c'");
  Ok("ALTER TABLE t RENAME TO u");
  Shut();
  Open();
  Fails("INSERT INTO u VALUES (2, 100)", "'c'");
  Ok("INSERT INTO u VALUES (2, 99)");

  Fails("ALTER TABLE u ADD CHECK (id < 2)", "u_check");
  Ok("INSERT INTO u VALUES (3, 5)");   // so the failed one is gone
  Ok("ALTER TABLE u ADD CONSTRAINT small CHECK (id < 10)");
  Fails("INSERT INTO u VALUES (10, 5)", "small");
  Fails("ALTER TABLE u ADD COLUMN n INTEGER DEFAULT 0 CHECK (n > 0)", "u_n_check");
  EXPECT_EQ(Run("SELECT * FROM u ORDER BY id"), "1|3;2|99;3|5");
  Ok("ALTER TABLE u ADD COLUMN n INTEGER DEFAULT 1 CHECK (n > 0)");
  Fails("INSERT INTO u VALUES (4, 5, 0)", "u_n_check");
  Fails("INSERT INTO u VALUES (4, 0, 1)", "'c'");
  Ok("ALTER TABLE u DROP CONSTRAINT SMALL");
  Ok("INSERT INTO u VALUES (10, 5, 1)");
  Fails("ALTER TABLE u DROP CONSTRAINT small", "no CHECK or FOREIGN KEY");
  Ok("DROP TABLE u");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM slate_constraints"), "0");
}

TEST_F(CheckTest, ComesAndGoesWithItsTransaction) {
  Ok("CREATE TABLE t (a INTEGER)");
  Ok("BEGIN");
  Ok("ALTER TABLE t ADD CONSTRAINT c CHECK (a > 0)");
  Fails("INSERT INTO t VALUES (0)", "'c'");
  Ok("ROLLBACK");
  Ok("INSERT INTO t VALUES (0)");
  Ok("DELETE FROM t");
  Ok("ALTER TABLE t ADD CONSTRAINT c CHECK (a > 0)");
  Ok("BEGIN");
  Ok("ALTER TABLE t DROP CONSTRAINT c");
  Ok("INSERT INTO t VALUES (0)");
  Ok("ROLLBACK");
  Fails("INSERT INTO t VALUES (0)", "'c'");
}

TEST_F(CheckTest, KeysCanBeNamed) {
  Ok("CREATE TABLE t (a INTEGER CONSTRAINT pk PRIMARY KEY, b INTEGER, c INTEGER, "
     "CONSTRAINT bc UNIQUE (b, c))");
  EXPECT_EQ(Run("SELECT name FROM slate_indexes ORDER BY name"), "bc;pk");
  Ok("INSERT INTO t VALUES (1, 1, 1)");
  Fails("INSERT INTO t VALUES (1, 2, 2)", "'pk'");
  Fails("INSERT INTO t VALUES (2, 1, 1)", "'bc'");
  Fails("CREATE TABLE u (a INTEGER, CONSTRAINT bc UNIQUE (a))", "already exists");
}

// --- FOREIGN KEY -------------------------------------------------------------

TEST_F(ForeignKeyTest, RefusesRowsThatReferToNothing) {
  Ok("CREATE TABLE p (id INTEGER PRIMARY KEY, code VARCHAR(5) UNIQUE)");
  Ok("CREATE TABLE c (id INTEGER, pid INTEGER REFERENCES p, code TEXT REFERENCES p (code))");
  Fails("INSERT INTO c VALUES (1, 1, NULL)", "c_pid_fkey");
  Ok("INSERT INTO p VALUES (1, 'one'), (2, 'two')");
  Ok("INSERT INTO c VALUES (1, 1, 'one'), (2, NULL, 'two'), (3, 2, NULL)");
  Fails("INSERT INTO c VALUES (4, 3, NULL)", "(3)");
  Fails("INSERT INTO c VALUES (4, 1, 'six')", "c_code_fkey");
  Fails("INSERT INTO c SELECT id + 10, id, NULL FROM c", "c_pid_fkey");
  Fails("UPDATE c SET pid = 9 WHERE id = 1", "(9)");
  Fails("DELETE FROM p WHERE id = 1", "refers to");
  Fails("UPDATE p SET id = 5 WHERE id = 2", "refers to");
  Ok("UPDATE p SET id = id WHERE id = 2");
  Reopen();
  Fails("DELETE FROM p WHERE id = 1", "refers to");
  Ok("DELETE FROM c WHERE id = 1");
  Ok("DELETE FROM p WHERE id = 1");
  EXPECT_EQ(Run("SELECT id FROM p"), "2");
  EXPECT_EQ(Run("SELECT id FROM c ORDER BY id"), "2;3");
}

TEST_F(ForeignKeyTest, JudgesTheWholeStatement) {
  Ok("CREATE TABLE e (id INTEGER PRIMARY KEY, boss INTEGER REFERENCES e)");
  Ok("INSERT INTO e VALUES (1, 2), (2, 1), (3, 3)");
  Fails("DELETE FROM e WHERE id = 1", "refers to");
  Ok("DELETE FROM e WHERE id < 3");
  Ok("DELETE FROM e");
  Ok("CREATE TABLE p (id INTEGER PRIMARY KEY)");
  Ok("CREATE TABLE c (pid INTEGER REFERENCES p, qid INTEGER REFERENCES p ON UPDATE RESTRICT)");
  Ok("INSERT INTO p VALUES (1), (2), (3)");
  Ok("INSERT INTO c VALUES (1, NULL), (2, NULL)");
  Ok("UPDATE p SET id = 3 - id WHERE id < 3");   // 1 and 2 swap: both are still there
  Ok("INSERT INTO c VALUES (NULL, 1)");
  Fails("UPDATE p SET id = 3 - id WHERE id < 3", "c_qid_fkey");   // but RESTRICT does not wait
}

TEST_F(ForeignKeyTest, CarriesChangesOver) {
  Ok("CREATE TABLE p (id INTEGER PRIMARY KEY)");
  Ok("CREATE TABLE a (id INTEGER PRIMARY KEY, pid INTEGER, "
     "FOREIGN KEY (pid) REFERENCES p (id) ON DELETE CASCADE ON UPDATE CASCADE)");
  Ok("CREATE TABLE b (aid INTEGER REFERENCES a ON DELETE CASCADE, "
     "n INTEGER REFERENCES p ON DELETE SET NULL ON UPDATE SET DEFAULT, "
     "d INTEGER DEFAULT 9 REFERENCES p ON DELETE SET DEFAULT ON UPDATE CASCADE)");
  Ok("INSERT INTO p VALUES (1), (2), (3), (9)");
  Ok("INSERT INTO a VALUES (10, 1), (11, 1), (20, 2)");
  Ok("INSERT INTO b VALUES (10, 1, 2), (11, 2, 2), (20, 1, 1), (NULL, 3, 3)");
  auto deleted = connection_->Execute("DELETE FROM p WHERE id = 1");
  ASSERT_TRUE(deleted.ok()) << deleted.status().ToString();
  EXPECT_EQ(deleted.value().rows_affected, 1u);   // its own rows only
  EXPECT_EQ(Run("SELECT * FROM a"), "20|2");
  EXPECT_EQ(Run("SELECT * FROM b ORDER BY aid"), "NULL|3|3;20|NULL|9");
  Ok("UPDATE p SET id = id + 10 WHERE id < 4");
  EXPECT_EQ(Run("SELECT * FROM a"), "20|12");
  EXPECT_EQ(Run("SELECT * FROM b ORDER BY aid"), "NULL|NULL|13;20|NULL|9");
  Fails("DELETE FROM p WHERE id = 9 OR id = 13", "b_d_fkey");   // the default is gone too
  EXPECT_EQ(Run("SELECT COUNT(*) FROM p"), "3");
}

// One row held by two keys: what CASCADE would remove still stands in the way.
TEST_F(ForeignKeyTest, RestrictIsJudgedBeforeAnythingCascades) {
  Ok("CREATE TABLE p (id INTEGER PRIMARY KEY)");
  Ok("CREATE TABLE c (x INTEGER REFERENCES p ON DELETE CASCADE ON UPDATE CASCADE, "
     "y INTEGER REFERENCES p ON DELETE RESTRICT ON UPDATE RESTRICT)");
  Ok("INSERT INTO p VALUES (1), (2)");
  Ok("INSERT INTO c VALUES (1, 1), (2, NULL)");
  Fails("DELETE FROM p WHERE id = 1", "c_y_fkey");
  Fails("UPDATE p SET id = 5 WHERE id = 1", "c_y_fkey");
  EXPECT_EQ(Run("SELECT * FROM c ORDER BY x"), "1|1;2|NULL");
  Ok("DELETE FROM p WHERE id = 2");
  EXPECT_EQ(Run("SELECT * FROM c"), "1|1");
}

TEST_F(ForeignKeyTest, CascadesObeyTheOtherConstraints) {
  Ok("CREATE TABLE p (id INTEGER PRIMARY KEY)");
  Ok("CREATE TABLE c (pid INTEGER UNIQUE REFERENCES p ON UPDATE CASCADE CHECK (pid < 100))");
  Ok("CREATE TABLE d (pid INTEGER REFERENCES c (pid))");
  Ok("INSERT INTO p VALUES (1), (2)");
  Ok("INSERT INTO c VALUES (1), (2)");
  Fails("UPDATE p SET id = 100 WHERE id = 1", "c_pid_check");
  Ok("UPDATE p SET id = 3 - id");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM c"), "2");
  Ok("INSERT INTO d VALUES (1)");
  Fails("UPDATE p SET id = 7 WHERE id = 1", "d_pid_fkey");
  EXPECT_EQ(Run("SELECT pid FROM c ORDER BY pid"), "1;2");
}

TEST_F(ForeignKeyTest, LongChainsAndCircles) {
  Ok("CREATE TABLE n (id INTEGER PRIMARY KEY, up INTEGER REFERENCES n ON DELETE CASCADE)");
  Ok("CREATE INDEX n_up ON n (up)");
  std::string rows = "(0, NULL)";
  for (int i = 1; i < 3000; ++i) rows += ", (" + std::to_string(i) + ", " + std::to_string(i - 1) + ")";
  Ok("INSERT INTO n VALUES " + rows);
  Ok("DELETE FROM n WHERE id = 1");
  EXPECT_EQ(Run("SELECT * FROM n"), "0|NULL");
  Ok("INSERT INTO n VALUES (1, 3), (2, 1), (3, 2)");
  Ok("DELETE FROM n WHERE id = 2");
  EXPECT_EQ(Run("SELECT * FROM n"), "0|NULL");
}

TEST_F(ForeignKeyTest, CompositeKeysInAnyOrder) {
  Ok("CREATE TABLE p (a INTEGER, b VARCHAR(5), c DECIMAL(4, 1), PRIMARY KEY (a, b), "
     "UNIQUE (c, a))");
  Ok("CREATE TABLE f (x VARCHAR(5), y BIGINT, z DECIMAL(6, 3), "
     "FOREIGN KEY (x, y) REFERENCES p (b, a) ON UPDATE CASCADE, "
     "FOREIGN KEY (y, z) REFERENCES p (a, c))");
  Ok("INSERT INTO p VALUES (1, 'q', 1.5), (2, 'r', 2.5)");
  Ok("INSERT INTO f VALUES ('q', 1, 1.500), ('r', NULL, 77), ('zz', NULL, NULL)");
  Fails("INSERT INTO f VALUES ('q', 2, NULL)", "f_x_y_fkey");
  Fails("INSERT INTO f VALUES (NULL, 1, 1.501)", "f_y_z_fkey");
  Ok("UPDATE p SET b = 'new' WHERE a = 1");
  EXPECT_EQ(Run("SELECT x FROM f WHERE y = 1"), "new");
}

TEST_F(ForeignKeyTest, RefusesKeysThatCannotWork) {
  Ok("CREATE TABLE p (id INTEGER PRIMARY KEY, n INTEGER, s VARCHAR(5) UNIQUE)");
  Ok("CREATE TABLE q (n INTEGER)");
  Fails("CREATE TABLE c (a INTEGER REFERENCES nope)", "no such table");
  Fails("CREATE TABLE c (a INTEGER REFERENCES q)", "no PRIMARY KEY");
  Fails("CREATE TABLE c (a INTEGER REFERENCES p (n))", "not a PRIMARY KEY or UNIQUE");
  Fails("CREATE TABLE c (a INTEGER REFERENCES p (zz))", "no column 'zz'");
  Fails("CREATE TABLE c (a INTEGER REFERENCES p (s))", "is INTEGER but 's' is VARCHAR");
  Fails("CREATE TABLE c (a INTEGER, b INTEGER, FOREIGN KEY (a, b) REFERENCES p)", "refers to 1");
  Fails("CREATE TABLE c (a INTEGER NOT NULL REFERENCES p ON DELETE SET NULL)", "NOT NULL");
  Fails("CREATE TABLE c (a INTEGER REFERENCES slate_tables (table_oid))", "system table");
  Fails("CREATE TABLE c (a INTEGER REFERENCES c)", "no PRIMARY KEY");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM slate_constraints"), "0");
}

TEST_F(ForeignKeyTest, ProtectsAndFollowsWhatItRefersTo) {
  Ok("CREATE TABLE p (x INTEGER, id INTEGER PRIMARY KEY, code INTEGER)");
  Ok("CREATE UNIQUE INDEX p_code ON p (code)");
  Ok("CREATE TABLE c (junk INTEGER, pid INTEGER REFERENCES p, code INTEGER REFERENCES p (code))");
  Ok("INSERT INTO p VALUES (0, 1, 7)");
  Ok("INSERT INTO c VALUES (0, 1, 7)");
  Fails("DROP TABLE p", "'c_pid_fkey'");
  Fails("DROP INDEX p_code", "'c_code_fkey'");
  Fails("ALTER TABLE p DROP COLUMN id", "PRIMARY KEY");
  Fails("ALTER TABLE c DROP COLUMN pid", "c_pid_fkey");
  // Each of these gives a table a new number or moves its columns.
  Ok("ALTER TABLE p DROP COLUMN x");
  Ok("ALTER TABLE c DROP COLUMN junk");
  Ok("ALTER TABLE p ADD COLUMN y INTEGER DEFAULT 3");
  Ok("ALTER TABLE p RENAME COLUMN id TO ident");
  Ok("ALTER TABLE p RENAME TO parent");
  for (int i = 0; i < 2; ++i) {
    Fails("INSERT INTO c VALUES (2, 7)", "c_pid_fkey");
    Fails("INSERT INTO c VALUES (1, 8)", "c_code_fkey");
    Fails("DELETE FROM parent", "refers to");
    Reopen();
  }
  Ok("ALTER TABLE c DROP CONSTRAINT c_code_fkey");
  Ok("DROP INDEX p_code");
  Ok("UPDATE parent SET code = 100");
  Fails("ALTER TABLE c ADD CONSTRAINT again FOREIGN KEY (code) REFERENCES parent", "again");
  Ok("UPDATE c SET code = 1");
  Ok("ALTER TABLE c ADD CONSTRAINT again FOREIGN KEY (code) REFERENCES parent");
  Fails("UPDATE c SET code = 7", "again");
  Fails("ALTER TABLE c ADD COLUMN e INTEGER DEFAULT 5 REFERENCES parent", "c_e_fkey");
  Ok("ALTER TABLE c ADD COLUMN e INTEGER DEFAULT 1 REFERENCES parent");
  EXPECT_EQ(Run("SELECT * FROM c"), "1|1|1");
  Ok("DROP TABLE c");
  Ok("DROP TABLE parent");
}

TEST_F(ForeignKeyTest, ATableThatRefersToItselfCanBeAltered) {
  Ok("CREATE TABLE e (x INTEGER, id INTEGER PRIMARY KEY, boss INTEGER REFERENCES e)");
  Ok("INSERT INTO e VALUES (0, 1, NULL), (0, 2, 1)");
  Ok("ALTER TABLE e DROP COLUMN x");
  Fails("DELETE FROM e WHERE id = 1", "refers to");
  Ok("ALTER TABLE e ADD COLUMN y INTEGER REFERENCES e (id)");
  Fails("INSERT INTO e VALUES (3, 1, 9)", "e_y_fkey");
  Reopen();
  Ok("INSERT INTO e VALUES (3, 1, 3)");
  Fails("DELETE FROM e WHERE id = 1", "refers to");
  Ok("DROP TABLE e");
}

TEST_F(ForeignKeyTest, UndoneWithItsTransaction) {
  Ok("CREATE TABLE p (id INTEGER PRIMARY KEY)");
  Ok("CREATE TABLE c (id INTEGER, pid INTEGER REFERENCES p ON DELETE CASCADE ON UPDATE CASCADE)");
  Ok("CREATE INDEX c_pid ON c (pid)");
  Ok("INSERT INTO p VALUES (1), (2)");
  Ok("INSERT INTO c VALUES (1, 1), (2, 2)");
  Ok("BEGIN");
  Ok("DELETE FROM p WHERE id = 1");
  Ok("UPDATE p SET id = 5");
  EXPECT_EQ(Run("SELECT * FROM c"), "2|5");
  Fails("INSERT INTO c VALUES (3, 1)", "c_pid_fkey");
  Ok("ROLLBACK");
  EXPECT_EQ(Run("SELECT * FROM c WHERE pid = 1"), "1|1");
  EXPECT_EQ(Run("SELECT * FROM c ORDER BY id"), "1|1;2|2");
}

// Two sessions, one taking away the row the other is about to refer to.
TEST_F(ForeignKeyTest, HoldsBetweenSessions) {
  Ok("CREATE TABLE p (id INTEGER PRIMARY KEY)");
  Ok("CREATE TABLE c (pid INTEGER REFERENCES p)");
  for (int round = 0; round < 20; ++round) {
    Ok("DELETE FROM c");
    Ok("DELETE FROM p");
    Ok("INSERT INTO p VALUES (1)");
    std::thread other([&] {
      auto session = database_->Connect().value();
      (void)session->Execute("DELETE FROM p WHERE id = 1");
    });
    (void)connection_->Execute("INSERT INTO c VALUES (1)");
    other.join();
    EXPECT_EQ(Run("SELECT COUNT(*) FROM c WHERE pid NOT IN (SELECT id FROM p)"), "0");
  }
}

TEST_F(ForeignKeyTest, NumbersOfDifferentTypesRefer) {
  Ok("CREATE TABLE p (id INTEGER PRIMARY KEY, d DECIMAL(6, 2) UNIQUE, f DOUBLE UNIQUE, "
     "w VARCHAR(3) UNIQUE)");
  Ok("INSERT INTO p VALUES (1, 1.5, 0.5, 'abc'), (2, 7, 7, 'x')");
  Ok("CREATE TABLE c (a DECIMAL(5, 1) REFERENCES p, b DOUBLE REFERENCES p, "
     "e BIGINT REFERENCES p (d) ON UPDATE CASCADE, f INTEGER REFERENCES p (f), "
     "w TEXT REFERENCES p (w))");
  Ok("INSERT INTO c VALUES (1.0, 2, 7, 7, 'abc')");
  Fails("INSERT INTO c (a) VALUES (1.5)", "c_a_fkey");
  Fails("INSERT INTO c (b) VALUES (1.25)", "c_b_fkey");
  Fails("INSERT INTO c (b) VALUES (1e300)", "c_b_fkey");
  Fails("INSERT INTO c (e) VALUES (9223372036854775807)", "c_e_fkey");
  Fails("INSERT INTO c (e) VALUES (2)", "c_e_fkey");
  Fails("INSERT INTO c (w) VALUES ('abcd')", "c_w_fkey");
  Fails("DELETE FROM p WHERE id = 1", "refers to");
  Fails("UPDATE p SET f = 7.5 WHERE id = 2", "c_f_fkey");
  Ok("UPDATE p SET d = 8 WHERE id = 2");
  EXPECT_EQ(Run("SELECT e FROM c"), "8");
  (void)connection_->Execute("UPDATE p SET d = 8.5 WHERE id = 2");   // a BIGINT cannot follow
  EXPECT_EQ(Run("SELECT COUNT(*) FROM c JOIN p ON c.e = p.d"), "1");
}

// The file is one that version 1.0 wrote, before there were constraints or views.
TEST_F(ForeignKeyTest, OpensFilesFromVersion1) {
  Shut();
  std::filesystem::copy_file(std::string{SLATE_TEST_DATA} + "/format-version-2.db",
                             dir_ / "s.slate",
                             std::filesystem::copy_options::overwrite_existing);
  std::filesystem::remove(dir_ / "s.slate.wal");
  Open();
  EXPECT_EQ(Run("SELECT * FROM p ORDER BY id"), "1|a|0.1;2|b|2.5");
  EXPECT_EQ(Run("SELECT name FROM slate_tables WHERE table_oid < 100 ORDER BY table_oid"),
            "slate_tables;slate_columns;slate_indexes;slate_constraints;slate_views");
  Ok("CREATE TABLE c (pid INTEGER REFERENCES p CHECK (pid < 5))");
  Ok("CREATE VIEW v AS SELECT n FROM p");
  for (int i = 0; i < 2; ++i) {
    Fails("INSERT INTO c VALUES (3)", "c_pid_fkey");
    Fails("INSERT INTO c VALUES (5)", "c_pid_check");
    EXPECT_EQ(Run("SELECT * FROM v ORDER BY n"), "a;b");
    Fails("INSERT INTO p VALUES (3, 'a', 0)", "p_n");
    Reopen();
  }
}

// --- views -------------------------------------------------------------------

TEST_F(ViewTest, NestOnlySoFar) {
  Ok("CREATE TABLE v0 (a INTEGER)");
  Ok("INSERT INTO v0 VALUES (1)");
  int depth = 1;
  for (; depth < 200; ++depth) {
    const std::string sql = "CREATE VIEW v" + std::to_string(depth) + " AS SELECT * FROM v" +
                            std::to_string(depth - 1);
    if (!connection_->Execute(sql).ok()) break;
  }
  EXPECT_EQ(depth, 51);
  EXPECT_EQ(Run("SELECT a FROM v50"), "1");
  Fails("CREATE VIEW v51 AS SELECT * FROM v50", "nested more than");
}

TEST_F(ViewTest, StandsForItsQuery) {
  Ok("CREATE TABLE t (id INTEGER, g VARCHAR(5), p DECIMAL(6, 2))");
  Ok("INSERT INTO t VALUES (1, 'a', 1.50), (2, 'a', 2.50), (3, 'b', 4)");
  Ok("CREATE VIEW totals (name, total) AS SELECT g, SUM(p) FROM t GROUP BY g");
  Ok("CREATE VIEW big AS SELECT name FROM totals WHERE total >= 4 -- the larger ones");
  EXPECT_EQ(Run("SELECT * FROM totals ORDER BY name"), "a|4.00;b|4.00");
  Ok("INSERT INTO t VALUES (4, 'c', 0.1)");
  Reopen();
  EXPECT_EQ(Run("SELECT x.total, b.name FROM totals x LEFT JOIN big b ON b.name = x.name "
                "ORDER BY x.name"),
            "4.00|a;4.00|b;0.10|NULL");
  EXPECT_EQ(Run("SELECT total FROM totals WHERE name = (SELECT MAX(name) FROM big)"), "4.00");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM big a, big b"), "4");
  // Names around the view mean nothing inside it.
  EXPECT_EQ(Run("WITH t AS (SELECT 1 AS z) SELECT COUNT(*) FROM totals, t"), "3");
  EXPECT_EQ(Run("SELECT (SELECT COUNT(*) FROM big WHERE name = t.g) FROM t ORDER BY id"),
            "1;1;1;0");
  Ok("CREATE TABLE copy (name VARCHAR(5), total DECIMAL(9, 2))");
  Ok("INSERT INTO copy SELECT * FROM totals");
  EXPECT_EQ(Run("SELECT SUM(total) FROM copy"), "8.10");
}

TEST_F(ViewTest, RefusesWhatItCannotBe) {
  Ok("CREATE TABLE t (a INTEGER, b INTEGER)");
  Ok("CREATE VIEW v AS SELECT a FROM t");
  Fails("CREATE VIEW v AS SELECT b FROM t", "already exists");
  Ok("CREATE VIEW IF NOT EXISTS v AS SELECT b FROM t");
  Fails("CREATE VIEW t AS SELECT 1", "already exists");
  Fails("CREATE TABLE v (a INTEGER)", "already exists");
  Fails("CREATE VIEW w AS SELECT a, a FROM t", "two columns");
  Fails("CREATE VIEW w (x) AS SELECT a, b FROM t", "names 1");
  Fails("CREATE VIEW w AS SELECT zz FROM t", "no such column");
  Fails("CREATE VIEW w AS SELECT * FROM w", "no such table");
  Fails("CREATE VIEW w AS SELECT a FROM t WHERE a = ?", "parameter");
  Fails("CREATE VIEW w AS DELETE FROM t", "expected a query");
  Fails("INSERT INTO v VALUES (1)", "is a view");
  Fails("UPDATE v SET a = 1", "is a view");
  Fails("DELETE FROM v", "is a view");
  Fails("DROP TABLE v", "is a view");
  Fails("DROP VIEW t", "is a table");
  Fails("CREATE INDEX i ON v (a)", "is a view");
  Fails("ALTER TABLE t RENAME TO v", "already exists");
  Fails("DROP VIEW nope", "no such view");
  Ok("DROP VIEW IF EXISTS nope");
  Ok("DROP VIEW v");
  Fails("SELECT * FROM v", "no such table");
}

TEST_F(ViewTest, NothingIsTakenFromUnderIt) {
  Ok("CREATE TABLE t (a INTEGER, b INTEGER, c INTEGER)");
  Ok("CREATE TABLE u (a INTEGER, b INTEGER, c INTEGER)");
  Ok("CREATE VIEW v AS SELECT a FROM t WHERE b > 0");
  Ok("CREATE VIEW w AS SELECT * FROM v");
  Ok("CREATE VIEW both_ AS SELECT * FROM t UNION ALL SELECT * FROM u");
  Fails("DROP TABLE t", "'v' uses 't'");
  Fails("ALTER TABLE t RENAME TO s", "'v'");
  Fails("ALTER TABLE t DROP COLUMN b", "'v' uses 'b'");
  Fails("ALTER TABLE t RENAME COLUMN a TO z", "'v'");
  Fails("DROP VIEW v", "'w' uses 'v'");
  Fails("ALTER TABLE t ADD COLUMN d INTEGER", "both_");   // the two sides would differ
  EXPECT_EQ(Run("SELECT COUNT(*) FROM slate_columns c JOIN slate_tables t "
                "ON t.table_oid = c.table_oid WHERE t.name = 't'"), "3");
  Ok("DROP VIEW both_");
  Ok("ALTER TABLE t ADD COLUMN d INTEGER");
  Ok("ALTER TABLE t DROP COLUMN c");
  Ok("INSERT INTO t VALUES (1, 1, 1), (2, 0, 1)");
  EXPECT_EQ(Run("SELECT * FROM w"), "1");
  Ok("DROP VIEW w");
  Ok("DROP VIEW v");
  Ok("DROP TABLE t");
}

TEST_F(ViewTest, ComesAndGoesWithItsTransaction) {
  Ok("CREATE TABLE t (a INTEGER)");
  Ok("BEGIN");
  Ok("CREATE VIEW v AS SELECT a FROM t");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM v"), "0");
  Ok("ROLLBACK");
  Fails("SELECT * FROM v", "no such table");
  Ok("CREATE VIEW v AS SELECT a FROM t");
  Ok("BEGIN");
  Ok("DROP VIEW v");
  Ok("ROLLBACK");
  EXPECT_EQ(Run("SELECT COUNT(*) FROM v"), "0");
}

}  // namespace
}  // namespace slate
