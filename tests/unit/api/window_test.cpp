// Window functions, through SQL.
#include "sql_fixture.h"

namespace slate {
namespace {

class WindowTest : public SqlTest {
 protected:
  void Fill() {
    Ok("CREATE TABLE t (id INTEGER PRIMARY KEY, g VARCHAR(40), v INTEGER, p DECIMAL(6, 2))");
    Ok("INSERT INTO t VALUES (1, 'a', 5, 1.5), (2, 'b', 3, 2.25), (3, 'a', 5, 3), "
       "(4, 'a', 1, NULL), (5, 'b', 9, 1), (6, NULL, 2, 4)");
  }
};

TEST_F(WindowTest, NumbersRows) {
  Fill();
  EXPECT_EQ(Run("SELECT id, ROW_NUMBER() OVER (PARTITION BY g ORDER BY v DESC, id), "
                "RANK() OVER (ORDER BY v), DENSE_RANK() OVER (ORDER BY v), "
                "NTILE(4) OVER (ORDER BY id) FROM t ORDER BY id"),
            "1|1|4|4|1;2|2|3|3|1;3|2|4|4|2;4|3|1|1|2;5|1|6|5|3;6|1|2|2|4");
  EXPECT_EQ(Run("SELECT v, PERCENT_RANK() OVER (ORDER BY v), CUME_DIST() OVER (ORDER BY v) "
                "FROM t WHERE g = 'a' ORDER BY id"),
            "5|0.5|1;5|0.5|1;1|0|0.3333333333333333");
  EXPECT_EQ(Run("SELECT RANK() OVER () FROM t WHERE id < 3"), "1;1");
}

TEST_F(WindowTest, AggregatesOverPartitionsAndFrames) {
  Fill();
  EXPECT_EQ(Run("SELECT id, SUM(p) OVER (PARTITION BY g), SUM(p) OVER (PARTITION BY g ORDER BY id), "
                "COUNT(*) OVER (), COUNT(p) OVER (ORDER BY id) FROM t ORDER BY id"),
            "1|4.50|1.50|6|1;2|3.25|2.25|6|2;3|4.50|4.50|6|3;4|4.50|4.50|6|3;5|3.25|3.25|6|4;"
            "6|4.00|4.00|6|5");
  // Without ROWS, rows that ORDER BY cannot tell apart are taken together.
  EXPECT_EQ(Run("SELECT id, SUM(v) OVER (ORDER BY v), "
                "SUM(v) OVER (ORDER BY v, id ROWS UNBOUNDED PRECEDING) FROM t ORDER BY v, id"),
            "4|1|1;6|3|3;2|6|6;1|16|11;3|16|16;5|25|25");
  EXPECT_EQ(Run("SELECT SUM(v) OVER (ORDER BY id ROWS BETWEEN 1 PRECEDING AND 1 FOLLOWING), "
                "MIN(v) OVER (ORDER BY id ROWS BETWEEN 2 PRECEDING AND CURRENT ROW), "
                "MAX(v) OVER (ORDER BY id ROWS BETWEEN 1 FOLLOWING AND UNBOUNDED FOLLOWING), "
                "COUNT(*) OVER (ORDER BY id ROWS BETWEEN 3 PRECEDING AND 2 PRECEDING), "
                "AVG(v) OVER (ORDER BY id ROWS BETWEEN 99999999999 PRECEDING AND 99999999999 "
                "FOLLOWING) FROM t ORDER BY id"),
            "8|5|9|0|4.166666666666667;13|3|9|0|4.166666666666667;9|3|9|1|4.166666666666667;"
            "15|1|9|2|4.166666666666667;12|1|2|2|4.166666666666667;11|1|NULL|2|4.166666666666667");
}

TEST_F(WindowTest, ReachesOtherRows) {
  Fill();
  EXPECT_EQ(Run("SELECT LAG(g) OVER (ORDER BY id), LEAD(g, 2, 'none') OVER (ORDER BY id), "
                "LAG(v, 1, 0.5) OVER (ORDER BY id), LEAD(v, 0) OVER (ORDER BY id), "
                "LAG(v, -1) OVER (ORDER BY id) FROM t ORDER BY id"),
            "NULL|a|0.5|5|3;a|a|5|3|5;b|b|3|5|1;a|NULL|5|1|9;a|none|1|9|2;b|none|9|2|NULL");
  EXPECT_EQ(Run("SELECT FIRST_VALUE(id) OVER (PARTITION BY g ORDER BY id), "
                "LAST_VALUE(id) OVER (PARTITION BY g ORDER BY id), "
                "LAST_VALUE(id) OVER (PARTITION BY g ORDER BY id RANGE BETWEEN CURRENT ROW AND "
                "UNBOUNDED FOLLOWING), NTH_VALUE(id, 2) OVER (PARTITION BY g ORDER BY id) "
                "FROM t ORDER BY id"),
            "1|1|4|NULL;2|2|5|NULL;1|3|4|3;1|4|4|3;2|5|5|5;6|6|6|NULL");
}

// A row's string can come from a row that has already been handed out.
TEST_F(WindowTest, StringsOutliveTheirRows) {
  Ok("CREATE TABLE s (id INTEGER, w VARCHAR(100))");
  std::string rows;
  std::string wanted;
  for (int i = 0; i < 300; ++i) {
    const std::string word = std::to_string(i) + std::string(60, 'x');
    rows += (i > 0 ? ", (" : "(") + std::to_string(i) + ", '" + word + "')";
    wanted += (i > 0 ? ";" : "") + (i < 2 ? std::string{"NULL"} : "<" + std::to_string(i - 2) + std::string(60, 'x')) +
              "|" + "0" + std::string(60, 'x');
  }
  Ok("INSERT INTO s VALUES " + rows);
  EXPECT_EQ(Run("SELECT LAG('<' || w, 2) OVER (ORDER BY id), MIN(w) OVER (ORDER BY id) FROM s "
                "ORDER BY id"),
            wanted);
}

TEST_F(WindowTest, FitsIntoTheRestOfAQuery) {
  Fill();
  // Above GROUP BY, reading its keys and aggregates.
  EXPECT_EQ(Run("SELECT g, SUM(v), RANK() OVER (ORDER BY SUM(v) DESC), "
                "SUM(COUNT(*)) OVER (ORDER BY g) FROM t GROUP BY g HAVING SUM(v) > 2 ORDER BY g"),
            "a|11|2|3;b|12|1|5");
  EXPECT_EQ(Run("SELECT g FROM t GROUP BY g ORDER BY RANK() OVER (ORDER BY SUM(v))"),
            "NULL;a;b");
  EXPECT_EQ(Run("SELECT id, ROW_NUMBER() OVER (ORDER BY v DESC, id) AS n FROM t ORDER BY n LIMIT 2"),
            "5|1;1|2");
  EXPECT_EQ(Run("SELECT id FROM t ORDER BY LAG(id) OVER (ORDER BY id) DESC LIMIT 2"), "6;5");
  EXPECT_EQ(Run("SELECT id, g FROM (SELECT id, g, ROW_NUMBER() OVER (PARTITION BY g ORDER BY v "
                "DESC, id) AS n FROM t) AS r WHERE n = 1 ORDER BY id"),
            "1|a;5|b;6|NULL");
  EXPECT_EQ(Run("SELECT DISTINCT COUNT(*) OVER (PARTITION BY g) FROM t ORDER BY 1"), "1;2;3");
  EXPECT_EQ(Run("SELECT a.id, SUM(b.v) OVER (ORDER BY a.id) - 1 + a.v FROM t a JOIN t b "
                "ON b.id = a.id + 1 ORDER BY a.id"),
            "1|7;2|10;3|13;4|18;5|28");
  EXPECT_EQ(Run("SELECT id, (SELECT MAX(n) FROM (SELECT ROW_NUMBER() OVER (ORDER BY id) AS n "
                "FROM t i WHERE i.g = o.g) AS q) FROM t o ORDER BY id"),
            "1|3;2|2;3|3;4|3;5|2;6|NULL");
  Ok("CREATE VIEW best AS SELECT id, RANK() OVER (ORDER BY v DESC) AS place FROM t");
  EXPECT_EQ(Run("SELECT id FROM best WHERE place = 1"), "5");
  EXPECT_EQ(Run("SELECT COUNT(*) over FROM t"), "6");   // still an alias
  EXPECT_EQ(Run("SELECT SUM(id) OVER (ORDER BY id) FROM t WHERE id > 100"), "");
  // Read from an index alone, which must hold everything the window needs.
  Ok("CREATE INDEX t_v ON t (v)");
  EXPECT_EQ(Run("SELECT v, COUNT(*) OVER (PARTITION BY g) FROM t WHERE v = 5"), "5|2;5|2");
  EXPECT_EQ(Run("SELECT v, COUNT(*) OVER (ORDER BY v) FROM t WHERE v = 5"), "5|2;5|2");
}

TEST_F(WindowTest, RefusesWhatMakesNoSense) {
  Fill();
  Fails("SELECT id FROM t WHERE RANK() OVER (ORDER BY v) = 1", "only allowed in the select list");
  Fails("SELECT g FROM t GROUP BY g HAVING RANK() OVER (ORDER BY g) = 1", "only allowed in");
  Fails("SELECT COUNT(*) FROM t GROUP BY RANK() OVER (ORDER BY g)", "only allowed in");
  Fails("UPDATE t SET v = RANK() OVER (ORDER BY v)", "only allowed in");
  Fails("CREATE TABLE u (a INTEGER CHECK (COUNT(*) OVER () > 0))", "only allowed in");
  Fails("SELECT SUM(RANK() OVER ()) FROM t", "cannot be inside");
  Fails("SELECT SUM(RANK() OVER ()) OVER () FROM t", "cannot be inside");
  Fails("SELECT RANK() FROM t", "no such function");
  Fails("SELECT UPPER(g) OVER () FROM t", "no such window function");
  Fails("SELECT COUNT(DISTINCT v) OVER () FROM t", "DISTINCT");
  Fails("SELECT RANK(v) OVER () FROM t", "wrong number of arguments");
  Fails("SELECT SUM(g) OVER () FROM t", "numeric");
  Fails("SELECT LAG(v, 1, 'x') OVER () FROM t", "cannot mix");
  Fails("SELECT NTILE(0) OVER () FROM t", "above 0");
  Fails("SELECT NTILE(g) OVER () FROM t", "integer");
  Fails("SELECT g, SUM(v) OVER () FROM t GROUP BY g", "GROUP BY");
  Fails("SELECT ROW_NUMBER() OVER ()", "FROM");
  Fails("SELECT SUM(v) OVER (ROWS BETWEEN CURRENT ROW AND 1 PRECEDING) FROM t", "before it starts");
  Fails("SELECT SUM(v) OVER (ROWS UNBOUNDED FOLLOWING) FROM t", "before it starts");
  Fails("SELECT SUM(v) OVER (ORDER BY v RANGE 1 PRECEDING) FROM t", "RANGE cannot count");
  Fails("SELECT SUM(v) OVER (ROWS id PRECEDING) FROM t", "constant integer");
  Fails("SELECT SUM(v) OVER (ROWS -1 PRECEDING) FROM t", "constant integer");
  Fails("SELECT SUM(v) OVER (w) FROM t", "expected PARTITION BY");
}

TEST_F(WindowTest, SumsOnlyHaveToFitAtTheEnd) {
  Ok("CREATE TABLE b (id INTEGER, n BIGINT)");
  Ok("INSERT INTO b VALUES (1, 9223372036854775807), (2, 1), (3, -1)");
  EXPECT_EQ(Run("SELECT SUM(n) FROM b"), "9223372036854775807");
  Fails("SELECT SUM(n) FROM b WHERE id < 3", "out of range");
  Fails("SELECT SUM(n) OVER (ORDER BY id) FROM b", "out of range");
  EXPECT_EQ(Run("SELECT SUM(n) OVER (ORDER BY id ROWS BETWEEN 1 PRECEDING AND 1 FOLLOWING) "
                "FROM b WHERE id > 1 ORDER BY id"),
            "0;0");
}

}  // namespace
}  // namespace slate
