// Rollback, seen from SQL: after one, a table AND its indexes must be exactly
// what they were.
//
// Every check here reads the same data twice, once through an index and once
// through the heap. A rollback that restores only the heap passes any test that
// just counts rows; what it breaks is their agreement.
#include "api/database.h"
#include "engine/engine.h"
#include "recovery/log_manager.h"

#include <gtest/gtest.h>
#include <signal.h>
#include <sys/resource.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

class RollbackTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_rollback_" + std::to_string(::getpid()) + "_" +
            std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    Open();
  }
  void TearDown() override {
    Shut();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  static DatabaseOptions Options() {
    DatabaseOptions options;
    options.synchronous = false;   // SIGKILL keeps the page cache, so this is still a real crash
    return options;
  }
  void Open() {
    auto database = Database::Open(dir_ / "r.slate", Options());
    ASSERT_TRUE(database.ok()) << database.status().ToString();
    database_ = std::move(database).value();
    connection_ = database_->Connect().value();
  }
  void Shut() {
    connection_.reset();
    database_.reset();
  }

  void Ok(const std::string& sql) {
    auto result = connection_->Execute(sql);
    ASSERT_TRUE(result.ok()) << sql.substr(0, 120) << ": " << result.status().ToString();
  }
  Status Try(const std::string& sql) { return connection_->Execute(sql).status(); }

  static std::string Render(const Result<QueryResult>& result) {
    if (!result.ok()) return "<" + result.status().ToString() + ">";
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
  std::string Rows(const std::string& sql) { return Render(connection_->Execute(sql)); }

  // Reads `t` three ways and requires one answer: an index walk that fetches
  // each row, an INDEX-ONLY walk (which alone exposes an entry whose row is
  // gone), and a plain scan.
  void ExpectIndexMatchesHeap(const std::string& context) {
    for (const std::string column : {"id", "v"}) {
      const std::string covered = "SELECT " + column + " FROM t ORDER BY " + column + " LIMIT 100000";
      auto plan = connection_->Explain(covered);
      ASSERT_TRUE(plan.ok()) << plan.status().ToString();
      ASSERT_NE(plan.value().find("index-only"), std::string::npos) << plan.value();
      const std::string scanned = Rows("SELECT " + column + " FROM t ORDER BY " + column);
      EXPECT_EQ(Rows(covered), scanned) << context << ": index entries vs heap, on " << column;

      auto sorted = [&](const std::string& tail) {
        auto result = connection_->Execute("SELECT id, v FROM t" + tail);
        std::vector<std::string> rows;
        if (result.ok()) {
          for (const Row& r : result.value().rows) {
            rows.push_back(r.values[0].ToString() + "|" + r.values[1].ToString());
          }
        }
        std::sort(rows.begin(), rows.end());
        return rows;
      };
      EXPECT_EQ(sorted(" ORDER BY " + column + " LIMIT 100000"), sorted(""))
          << context << ": rows through the index vs heap, on " << column;
    }
  }

  // Three rows, a unique index and a plain one with a duplicate value.
  void MakeTable() {
    Ok("CREATE TABLE t (id INTEGER, v INTEGER)");
    Ok("CREATE UNIQUE INDEX t_id ON t (id)");
    Ok("CREATE INDEX t_v ON t (v)");
    Ok("INSERT INTO t VALUES (1, 10), (2, 20), (3, 20)");
  }
  static std::string InsertRange(int from, int to) {
    std::string sql = "INSERT INTO t VALUES ";
    for (int i = from; i < to; ++i) {
      if (i > from) sql += ", ";
      sql += "(" + std::to_string(i) + ", " + std::to_string(i % 3) + ")";
    }
    return sql;
  }

  // Runs `body` in a child that is then SIGKILLed, and reopens the database.
  // `before_reopen` can damage the files first, as a power cut would.
  void Crash(const std::function<void(Database*, Connection*)>& body,
             const std::function<void()>& before_reopen = {}) {
    Shut();
    const pid_t pid = ::fork();
    ASSERT_GE(pid, 0);
    if (pid == 0) {
      auto database = Database::Open(dir_ / "r.slate", Options());
      if (!database.ok()) ::_exit(20);
      auto connection = database.value()->Connect();
      if (!connection.ok()) ::_exit(21);
      body(database.value().get(), connection.value().get());
      ::kill(::getpid(), SIGKILL);
      ::_exit(23);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(pid, &status, 0), pid);
    const bool crashed = WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL;
    if (crashed && before_reopen) before_reopen();
    Open();   // even after a failure, so that the test can go on using it
    ASSERT_TRUE(crashed) << "child did not reach the crash: exit " << WEXITSTATUS(status);
  }
  // For use in the child, where a gtest assertion would go unseen.
  static void Must(Connection* connection, const std::string& sql) {
    const Status s = connection->Execute(sql).status();
    if (!s.ok()) {
      std::fprintf(stderr, "in the child: %s: %s\n", sql.substr(0, 100).c_str(),
                   s.ToString().c_str());
      ::_exit(22);
    }
  }
  // Uncommitted records only matter to recovery once they are on disk. In real
  // use another session's commit puts them there; this does it directly.
  static void FlushLog(Database* database) {
    if (!database->engine()->log()->FlushAll().ok()) ::_exit(24);
  }

  fs::path dir_;
  std::unique_ptr<Database> database_;
  std::unique_ptr<Connection> connection_;
};

// ===========================================================================
// One engine per file
// ===========================================================================
TEST_F(RollbackTest, ADatabaseThatIsOpenCannotBeOpenedAgain) {
  MakeTable();
  auto second = Database::Open(dir_ / "r.slate", Options());
  ASSERT_FALSE(second.ok());
  EXPECT_NE(second.status().ToString().find("already open"), std::string::npos);

  const pid_t pid = ::fork();
  ASSERT_GE(pid, 0);
  if (pid == 0) ::_exit(Database::Open(dir_ / "r.slate", Options()).ok() ? 1 : 0);
  int status = 0;
  ASSERT_EQ(::waitpid(pid, &status, 0), pid);
  EXPECT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0) << "another process got in";

  // The refused attempts changed nothing, and closing lets the next one in.
  Ok("INSERT INTO t VALUES (4, 40)");
  ASSERT_TRUE(database_->Close().ok());
  Shut();
  Open();
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM t"), "4");
}

// ===========================================================================
// ROLLBACK
// ===========================================================================
TEST_F(RollbackTest, RestoresIndexEntriesForEveryKindOfChange) {
  MakeTable();
  for (const std::string change : {
           "DELETE FROM t WHERE id = 2",
           "INSERT INTO t VALUES (4, 20)",
           "UPDATE t SET v = 30 WHERE id = 2",
           "UPDATE t SET id = 9 WHERE id = 1",
           "DELETE FROM t",
       }) {
    Ok("BEGIN");
    Ok(change);
    Ok("ROLLBACK");
    EXPECT_EQ(Rows("SELECT id, v FROM t ORDER BY id LIMIT 99"), "1|10;2|20;3|20") << change;
    ExpectIndexMatchesHeap(change);
  }
}

TEST_F(RollbackTest, ARolledBackKeyCanBeUsedAgain) {
  MakeTable();
  Ok("BEGIN");
  Ok("INSERT INTO t VALUES (4, 40)");
  Ok("ROLLBACK");
  Ok("INSERT INTO t VALUES (4, 41)");   // used to fail: "duplicate key"
  EXPECT_EQ(Rows("SELECT v FROM t WHERE id = 4"), "41");
  ExpectIndexMatchesHeap("after reuse");
}

// Splits are not undone -- that is by design -- but the keys that caused them
// must be. Such a key reaches the log only inside a page image, so rollback
// cannot see it unless it is recorded separately.
TEST_F(RollbackTest, RemovesKeysWhoseInsertSplitALeaf) {
  MakeTable();
  Ok("BEGIN");
  Ok(InsertRange(10, 3000));
  Ok("ROLLBACK");
  EXPECT_EQ(Rows("SELECT id FROM t ORDER BY id LIMIT 99"), "1;2;3");
  ExpectIndexMatchesHeap("after splits");
}

TEST_F(RollbackTest, RestoresKeysWhoseRemovalMergedLeaves) {
  MakeTable();
  Ok(InsertRange(10, 3000));
  Ok("BEGIN");
  Ok("DELETE FROM t WHERE id > 5");
  Ok("ROLLBACK");
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM t"), "2993");
  ExpectIndexMatchesHeap("after merges");
}

// ===========================================================================
// A statement that fails partway
// ===========================================================================
TEST_F(RollbackTest, AFailedStatementLeavesNoTrace) {
  MakeTable();
  EXPECT_FALSE(Try("UPDATE t SET id = 3 WHERE id = 1").ok());
  EXPECT_FALSE(Try("INSERT INTO t VALUES (7, 70), (8, 80), (1, 90)").ok());   // third row collides
  EXPECT_EQ(Rows("SELECT id, v FROM t ORDER BY id LIMIT 99"), "1|10;2|20;3|20");
  ExpectIndexMatchesHeap("autocommit");
}

// Inside a transaction the earlier statements must survive the failure, and the
// failed one must not be half-applied when the caller commits anyway.
TEST_F(RollbackTest, AFailedStatementInATransactionUndoesOnlyItself) {
  MakeTable();
  Ok("BEGIN");
  Ok("INSERT INTO t VALUES (4, 40)");
  EXPECT_FALSE(Try("INSERT INTO t VALUES (7, 70), (8, 80), (1, 90)").ok());
  EXPECT_FALSE(Try("UPDATE t SET id = 3 WHERE id = 1").ok());
  Ok("INSERT INTO t VALUES (5, 50)");
  Ok("COMMIT");
  EXPECT_EQ(Rows("SELECT id, v FROM t ORDER BY id LIMIT 99"), "1|10;2|20;3|20;4|40;5|50");
  ExpectIndexMatchesHeap("committed");

  // And a full rollback must step over the part already undone.
  Ok("BEGIN");
  Ok("INSERT INTO t VALUES (6, 60)");
  EXPECT_FALSE(Try("INSERT INTO t VALUES (7, 70), (1, 90)").ok());
  Ok("DELETE FROM t WHERE id = 2");
  Ok("ROLLBACK");
  EXPECT_EQ(Rows("SELECT id, v FROM t ORDER BY id LIMIT 99"), "1|10;2|20;3|20;4|40;5|50");
  ExpectIndexMatchesHeap("rolled back");
}

// An index is not itself rolled back, so one built from this transaction's own
// uncommitted rows would keep them after the rollback.
// CREATE and DROP belong to the transaction like anything else.
TEST_F(RollbackTest, TakesBackEveryKindOfDdl) {
  MakeTable();
  const std::string before = Rows("SELECT * FROM slate_tables") + "/" +
                             Rows("SELECT * FROM slate_columns") + "/" +
                             Rows("SELECT * FROM slate_indexes");
  const std::vector<std::vector<std::string>> cases = {
      {"DROP TABLE t"},
      {"INSERT INTO t VALUES (4, 40)", "DROP TABLE t"},
      {"DROP TABLE t", "CREATE TABLE t (other VARCHAR(9))", "INSERT INTO t VALUES ('x')"},
      {"DROP INDEX t_id", "INSERT INTO t VALUES (1, 1), (1, 1)"},
      {"DELETE FROM t WHERE id = 1", "DROP INDEX t_v", "CREATE INDEX t_v ON t (id)"},
      {"CREATE TABLE u (n INTEGER PRIMARY KEY)", "INSERT INTO u VALUES (1), (2)"},
      {"CREATE TABLE u (n INTEGER)", "DROP TABLE u"},
      {"INSERT INTO t VALUES (5, 50)", "CREATE INDEX extra ON t (v)",
       "UPDATE t SET v = v + 1"},
      {InsertRange(100, 3000), "CREATE INDEX extra ON t (v)", "DROP TABLE t"},
  };
  for (const auto& statements : cases) {
    Ok("BEGIN");
    for (const std::string& sql : statements) Ok(sql);
    Ok("ROLLBACK");
    const std::string context = "after rolling back: " + statements.back();
    EXPECT_EQ(Rows("SELECT * FROM slate_tables") + "/" + Rows("SELECT * FROM slate_columns") +
                  "/" + Rows("SELECT * FROM slate_indexes"),
              before) << context;
    EXPECT_EQ(Rows("SELECT id, v FROM t ORDER BY id"), "1|10;2|20;3|20") << context;
    ExpectIndexMatchesHeap(context);
  }
  // The same, ended by a crash instead.
  for (const auto& statements : cases) {
    Crash([&](Database* database, Connection* connection) {
      Must(connection, "BEGIN");
      for (const std::string& sql : statements) Must(connection, sql);
      FlushLog(database);
    });
    const std::string context = "after a crash in: " + statements.back();
    EXPECT_EQ(Rows("SELECT * FROM slate_tables") + "/" + Rows("SELECT * FROM slate_columns") +
                  "/" + Rows("SELECT * FROM slate_indexes"),
              before) << context;
    EXPECT_EQ(Rows("SELECT id, v FROM t ORDER BY id"), "1|10;2|20;3|20") << context;
    ExpectIndexMatchesHeap(context);
  }
}

TEST_F(RollbackTest, AFailedDdlStatementUndoesOnlyItself) {
  MakeTable();
  Ok("BEGIN");
  Ok("CREATE TABLE u (n INTEGER)");
  Ok("INSERT INTO u VALUES (1), (1)");
  EXPECT_FALSE(Try("CREATE UNIQUE INDEX u_n ON u (n)").ok());
  Ok("CREATE INDEX u_n ON u (n)");
  Ok("COMMIT");
  EXPECT_EQ(Rows("SELECT n FROM u WHERE n = 1"), "1;1");
}

// Pages of a dropped table are used again, and the log still holds their old
// contents. Replaying it must not bring those back into their new owner.
TEST_F(RollbackTest, ReusedPagesOfADroppedTableHoldOnlyTheNewRows) {
  for (const bool shutdown_first : {false, true}) {
    Ok("CREATE TABLE a (n INTEGER PRIMARY KEY, pad VARCHAR(200))");
    std::string fill = "INSERT INTO a VALUES ";
    for (int i = 0; i < 1500; ++i) {
      fill += (i > 0 ? ",(" : "(") + std::to_string(i) + ",'" + std::string(150, 'a') + "')";
    }
    Ok(fill);
    if (shutdown_first) {
      Shut();
      Open();
    }
    Crash([&](Database* database, Connection* connection) {
      const auto pages = [&] { return database->engine()->disk()->page_count(); };
      const auto before = pages();
      Must(connection, "DROP TABLE a");
      Must(connection, "CREATE TABLE b (n INTEGER PRIMARY KEY, pad VARCHAR(200))");
      std::string sql = fill;
      sql.replace(sql.find("INTO a"), 6, "INTO b");
      Must(connection, sql);
      if (pages() > before + 5) ::_exit(25);   // the space must really be reused
    });
    EXPECT_EQ(Rows("SELECT COUNT(*), MIN(n), MAX(n) FROM b"), "1500|0|1499");
    EXPECT_EQ(Rows("SELECT n FROM b WHERE n = 700"), "700");
    EXPECT_FALSE(Try("SELECT * FROM a").ok());
    Ok("DROP TABLE b");
  }
}

// The log cut off at every point around index splits and merges, as a power cut
// would leave it. Whatever survives, index and table must agree.
TEST_F(RollbackTest, NoCrashPointDamagesAnIndex) {
  Ok("CREATE TABLE t (id INTEGER, v INTEGER)");
  Ok("CREATE UNIQUE INDEX t_id ON t (id)");
  Ok("CREATE INDEX t_v ON t (v)");
  Shut();
  // What a clean shutdown wrote is safe on disk, so no crash can cut before it.
  const uint64_t settled = fs::file_size(dir_ / "r.slate.wal");
  Open();
  Crash([&](Database* database, Connection* connection) {
    Must(connection, InsertRange(0, 1200));
    Must(connection, "DELETE FROM t WHERE id > 150 AND id < 1100");
    Must(connection, "BEGIN");
    Must(connection, InsertRange(2000, 2600));
    FlushLog(database);
    fs::copy(dir_, dir_ / "copy");   // before recovery touches it
  });
  Shut();

  std::vector<uint64_t> cuts;
  {
    auto log = LogManager::Open(dir_ / "copy" / "r.slate.wal");
    ASSERT_TRUE(log.ok()) << log.status().ToString();
    auto records = log.value()->ReadFrom(kWalHeaderSize);
    ASSERT_TRUE(records.ok()) << records.status().ToString();
    const std::vector<LogRecord>& all = records.value();
    for (size_t i = 0; i < all.size(); ++i) {
      const bool near_split = all[i].type == LogRecordType::kBTreeSmo ||
                              (i > 0 && all[i - 1].type == LogRecordType::kBTreeSmo);
      if (all[i].lsn < settled) continue;
      if (near_split || i % 400 == 0) cuts.push_back(all[i].lsn);
    }
  }
  ASSERT_GT(cuts.size(), 30u);
  for (const uint64_t cut : cuts) {
    fs::copy(dir_ / "copy" / "r.slate", dir_ / "r.slate", fs::copy_options::overwrite_existing);
    fs::copy(dir_ / "copy" / "r.slate.wal", dir_ / "r.slate.wal",
             fs::copy_options::overwrite_existing);
    fs::resize_file(dir_ / "r.slate.wal", cut);
    Open();
    ASSERT_FALSE(HasFatalFailure()) << "log cut at " << cut;
    ExpectIndexMatchesHeap("log cut at " + std::to_string(cut));
    Shut();
  }
  Open();
}

// Random transactions, half of them abandoned, against a model that only keeps
// what was committed.
TEST_F(RollbackTest, RandomTransactionsMatchAModel) {
  MakeTable();
  std::map<int, int> committed{{1, 10}, {2, 20}, {3, 20}};
  std::mt19937 rng(20261228);
  auto pick = [&](int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); };

  for (int round = 0; round < 60; ++round) {
    std::map<int, int> working = committed;
    Ok("BEGIN");
    for (int op = 0, ops = 1 + pick(6); op < ops; ++op) {
      const int id = pick(40);
      const int v = pick(5);
      const std::string i = std::to_string(id);
      switch (pick(4)) {
        case 0: {
          const bool taken = working.count(id) != 0;
          EXPECT_EQ(Try("INSERT INTO t VALUES (" + i + ", " + std::to_string(v) + ")").ok(), !taken);
          if (!taken) working[id] = v;
          break;
        }
        case 1:
          Ok("DELETE FROM t WHERE id = " + i);
          working.erase(id);
          break;
        case 2:
          Ok("UPDATE t SET v = " + std::to_string(v) + " WHERE id = " + i);
          if (working.count(id) != 0) working[id] = v;
          break;
        default: {   // move a row to another key, which fails when that key is taken
          const int to = pick(40);
          const bool exists = working.count(id) != 0;
          const bool clash = exists && to != id && working.count(to) != 0;
          EXPECT_EQ(Try("UPDATE t SET id = " + std::to_string(to) + " WHERE id = " + i).ok(), !clash);
          if (exists && !clash) {
            const int value = working[id];
            working.erase(id);
            working[to] = value;
          }
        }
      }
    }
    if (pick(2) == 0) {
      Ok("COMMIT");
      committed = working;
    } else {
      Ok("ROLLBACK");
    }
    std::string expected;
    for (const auto& [id, v] : committed) {
      if (!expected.empty()) expected += ';';
      expected += std::to_string(id) + "|" + std::to_string(v);
    }
    ASSERT_EQ(Rows("SELECT id, v FROM t ORDER BY id LIMIT 9999"), expected) << "round " << round;
    ExpectIndexMatchesHeap("round " + std::to_string(round));
    if (HasFailure()) return;
  }
}

// ===========================================================================
// Deletes that shrink an index
//
// No rollback in these, but undoing an INSERT is a delete, so everything above
// depends on them.
// ===========================================================================
TEST_F(RollbackTest, AnIndexThatShrankCanGrowAgain) {
  MakeTable();
  for (int round = 0; round < 3; ++round) {
    Ok(InsertRange(10, 3000));
    ExpectIndexMatchesHeap("grown, round " + std::to_string(round));
    if (HasFailure()) return;   // a broken leaf chain can be a loop
    Ok("DELETE FROM t WHERE id > 5");
    ExpectIndexMatchesHeap("shrunk, round " + std::to_string(round));
    if (HasFailure()) return;
  }
}

TEST_F(RollbackTest, AShrunkenIndexSurvivesACrash) {
  MakeTable();
  Ok(InsertRange(10, 3000));
  Crash([](Database*, Connection* connection) {
    Must(connection, "DELETE FROM t WHERE id > 5 AND id < 2900");
  });
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM t"), "103");
  ExpectIndexMatchesHeap("after recovery");
  if (HasFailure()) return;
  Ok(InsertRange(10, 2900));
  ExpectIndexMatchesHeap("regrown");
}

// Pages on the free list at the last clean shutdown, used since, must not be
// handed out again after a crash.
TEST_F(RollbackTest, ReusedPagesAreNotReusedTwiceAfterACrash) {
  MakeTable();
  Ok(InsertRange(10, 3000));
  Ok("DELETE FROM t WHERE id > 5");   // frees index pages
  Shut();
  Open();                             // cleanly, so the free list is saved
  Crash([](Database*, Connection* connection) {
    Must(connection, InsertRange(10, 1500));
  });
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM t"), "1493");
  Ok(InsertRange(1500, 3000));
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM t"), "2993");
  ExpectIndexMatchesHeap("after recovery and more inserts");
}

// ===========================================================================
// Rows that outgrow their page: the row moves, leaving a forward pointer behind
// ===========================================================================
class MovedRowTest : public RollbackTest {
 protected:
  static std::string Grow(char fill, int length, const std::string& where) {
    return "UPDATE w SET s = '" + std::string(static_cast<size_t>(length), fill) + "' WHERE " + where;
  }
  void MakeWideTable() {
    Ok("CREATE TABLE w (id INTEGER, s VARCHAR)");
    Ok("CREATE UNIQUE INDEX w_id ON w (id)");
    std::string sql = "INSERT INTO w VALUES ";
    for (int i = 0; i < 400; ++i) {
      sql += (i > 0 ? ", (" : "(") + std::to_string(i) + ", '" + std::string(60, 'a') + "')";
    }
    Ok(sql);
  }
  std::string All() { return Rows("SELECT id, s FROM w ORDER BY id"); }
  std::string AllByIndex() { return Rows("SELECT id, s FROM w ORDER BY id LIMIT 100000"); }
};

TEST_F(MovedRowTest, RollbackPutsThemBack) {
  MakeWideTable();
  // From never moved, then from already moved: undo has to restore a row in the
  // first case and a forward pointer in the second.
  for (int round = 0; round < 2; ++round) {
    const std::string before = All();
    for (const std::string& change : {
             Grow('b', 900, "id < 40"),                 // moves, or moves again
             Grow('c', 100, "id < 40"),                 // fits where it already is
             std::string("DELETE FROM w WHERE id < 40"),
             std::string("UPDATE w SET id = id + 1000, s = '" + std::string(1200, 'd') +
                         "' WHERE id < 40"),
         }) {
      Ok("BEGIN");
      Ok(change);
      Ok("ROLLBACK");
      EXPECT_TRUE(All() == before) << "round " << round << ": " << change.substr(0, 40);
      EXPECT_TRUE(AllByIndex() == before) << "round " << round << ": " << change.substr(0, 40);
    }
    Ok(Grow('m', 500, "id < 40"));   // committed: these rows live elsewhere from now on
  }
}

// Undoing a second move restores a forward pointer, and redo has to know that is
// what the compensation record holds.
TEST_F(MovedRowTest, ACompletedRollbackOfASecondMoveSurvivesACrash) {
  MakeWideTable();
  Ok(Grow('m', 500, "id < 40"));
  const std::string before = All();
  Crash([](Database* database, Connection* connection) {
    Must(connection, "BEGIN");
    Must(connection, Grow('n', 1500, "id < 40"));
    Must(connection, "ROLLBACK");
    FlushLog(database);
  });
  EXPECT_TRUE(All() == before);
  EXPECT_TRUE(AllByIndex() == before);
}

TEST_F(MovedRowTest, CommittedMovesSurviveACrashAndUncommittedOnesDoNot) {
  MakeWideTable();
  Ok(Grow('m', 500, "id < 20"));
  Crash([](Database* database, Connection* connection) {
    Must(connection, Grow('n', 900, "id < 40"));
    Must(connection, "DELETE FROM w WHERE id = 5");
    Must(connection, "BEGIN");
    Must(connection, Grow('x', 1500, "id < 60"));
    Must(connection, "DELETE FROM w WHERE id < 10");
    FlushLog(database);
  });
  std::string expected;
  for (int i = 0; i < 400; ++i) {
    if (i == 5) continue;
    if (!expected.empty()) expected += ';';
    expected += std::to_string(i) + "|" + (i < 40 ? std::string(900, 'n') : std::string(60, 'a'));
  }
  EXPECT_TRUE(All() == expected);
  EXPECT_TRUE(AllByIndex() == expected);
}

// ===========================================================================
// Crashes
// ===========================================================================
TEST_F(RollbackTest, RecoveryRollsBackIndexesOfAnUnfinishedTransaction) {
  MakeTable();
  Ok(InsertRange(100, 400));
  Crash([](Database* database, Connection* connection) {
    Must(connection, "INSERT INTO t VALUES (4, 40)");   // committed: must survive
    Must(connection, "BEGIN");
    Must(connection, "DELETE FROM t WHERE id < 200");
    Must(connection, "UPDATE t SET v = 77 WHERE id = 300");
    Must(connection, InsertRange(1000, 3000));          // splits leaves
    FlushLog(database);
  });
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM t"), "304");
  EXPECT_EQ(Rows("SELECT v FROM t WHERE id = 300"), "0");
  EXPECT_EQ(Rows("SELECT id FROM t ORDER BY id LIMIT 4"), "1;2;3;4");
  ExpectIndexMatchesHeap("after recovery");
}

// The first transaction of a session took the id recovery reserves for the
// catalog, which it treats as always committed.
TEST_F(RollbackTest, TheFirstTransactionOfASessionIsNotSpecial) {
  MakeTable();
  Crash([](Database* database, Connection* connection) {
    Must(connection, "BEGIN");
    Must(connection, "INSERT INTO t VALUES (4, 40)");
    FlushLog(database);
  });
  EXPECT_EQ(Rows("SELECT id FROM t ORDER BY id LIMIT 99"), "1;2;3") << "never committed";
  ExpectIndexMatchesHeap("after recovery");
}

// The same, in a database so new that no id has ever been used.
TEST_F(RollbackTest, TheFirstTransactionEverIsNotSpecial) {
  Crash([](Database* database, Connection* connection) {
    Must(connection, "BEGIN");
    Must(connection, "CREATE TABLE fresh (n INTEGER)");
    Must(connection, "INSERT INTO fresh VALUES (1)");
    FlushLog(database);
  });
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM slate_tables WHERE name = 'fresh'"), "0")
      << "never committed";
}

// Pages are freed on disk at once, ahead of the log. Losing the end of the log
// then leaves a page marked free that recovery finds in use, and may itself free.
TEST_F(RollbackTest, RecoveryCanFreeAPageTheCrashAlreadyFreed) {
  MakeTable();
  Ok(InsertRange(10, 1500));
  uint64_t logged = 0;
  int channel[2];
  ASSERT_EQ(::pipe(channel), 0);
  Crash([&](Database* database, Connection* connection) {
    Must(connection, "BEGIN");
    Must(connection, InsertRange(2000, 4000));
    FlushLog(database);
    const uint64_t size = fs::file_size(dir_ / "r.slate.wal");
    if (::write(channel[1], &size, sizeof(size)) != sizeof(size)) ::_exit(25);
    Must(connection, "ROLLBACK");   // merges leaves, freeing pages
  }, [&] {
    ASSERT_EQ(::read(channel[0], &logged, sizeof(logged)), static_cast<ssize_t>(sizeof(logged)));
    fs::resize_file(dir_ / "r.slate.wal", logged);   // the rollback never reached the log
  });
  ::close(channel[0]);
  ::close(channel[1]);
  ASSERT_NE(database_, nullptr);
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM t"), "1493");
  ExpectIndexMatchesHeap("after recovery");
}

// A crash can leave half a record at the end of the log. What is committed after
// that must survive the NEXT crash, or every later session is writing to a log
// that recovery stops reading before it gets there.
TEST_F(RollbackTest, CommitsAfterATornLogEndSurviveASecondCrash) {
  MakeTable();
  Crash([](Database*, Connection* connection) {
    Must(connection, "INSERT INTO t VALUES (4, 40)");
  }, [&] {
    std::ofstream log(dir_ / "r.slate.wal", std::ios::binary | std::ios::app);
    log << std::string("\x50\x00\x00\x00half a record", 17);
  });
  EXPECT_EQ(Rows("SELECT id FROM t ORDER BY id"), "1;2;3;4");
  Ok("INSERT INTO t VALUES (5, 50)");
  Crash([](Database*, Connection* connection) {
    Must(connection, "INSERT INTO t VALUES (6, 60)");
    Must(connection, "DELETE FROM t WHERE id = 1");
  });
  EXPECT_EQ(Rows("SELECT id FROM t ORDER BY id"), "2;3;4;5;6");
  ExpectIndexMatchesHeap("after the second crash");
}

// The refusal has to hold. Closing after a failed open used to record a clean
// shutdown, so trying again skipped recovery and opened with commits missing.
TEST_F(RollbackTest, ADamagedLogIsRefusedEveryTime) {
  MakeTable();
  Shut();
  const pid_t pid = ::fork();
  ASSERT_GE(pid, 0);
  if (pid == 0) {
    auto database = Database::Open(dir_ / "r.slate", Options());
    if (!database.ok()) ::_exit(20);
    Must(database.value()->Connect().value().get(), InsertRange(10, 1000));
    ::kill(::getpid(), SIGKILL);
  }
  int status = 0;
  ASSERT_EQ(::waitpid(pid, &status, 0), pid);
  ASSERT_TRUE(WIFSIGNALED(status));
  {
    std::ofstream log(dir_ / "r.slate.wal", std::ios::binary | std::ios::app);
    log << std::string(3 << 20, 'x');
  }
  for (int attempt = 0; attempt < 3; ++attempt) {
    auto refused = Database::Open(dir_ / "r.slate", Options());
    ASSERT_FALSE(refused.ok()) << "attempt " << attempt;
    EXPECT_EQ(refused.status().code(), StatusCode::kCorruption);
  }
  // With the damage gone, everything committed is still there.
  fs::resize_file(dir_ / "r.slate.wal", fs::file_size(dir_ / "r.slate.wal") - (3 << 20));
  Open();
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM t"), "993");
}

TEST_F(RollbackTest, CommitsSurviveAShutdownThatRanOutOfDisk) {
  MakeTable();
  ::signal(SIGXFSZ, SIG_IGN);
  rlimit original{};
  ASSERT_EQ(::getrlimit(RLIMIT_FSIZE, &original), 0);
  rlimit limited = original;
  limited.rlim_cur = fs::file_size(dir_ / "r.slate.wal") + 100;
  ASSERT_EQ(::setrlimit(RLIMIT_FSIZE, &limited), 0);
  const Status failed = Try(InsertRange(10, 3000));
  const Status closed = database_->Close();
  Shut();
  ::setrlimit(RLIMIT_FSIZE, &original);
  EXPECT_FALSE(failed.ok());
  EXPECT_FALSE(closed.ok()) << "the caller must hear that the shutdown failed";
  Open();
  EXPECT_EQ(Rows("SELECT id, v FROM t ORDER BY id"), "1|10;2|20;3|20");
  ExpectIndexMatchesHeap("after a failed shutdown");
}

// Ids used to restart with every session while the log kept its history. A
// commit whose TXN-END was lost to a crash then vouched for whichever later
// transaction drew the same id.
TEST_F(RollbackTest, AnOldCommitDoesNotVouchForANewTransaction) {
  MakeTable();
  // A table each for the connections below, which would otherwise wait for one
  // another.
  for (int i = 20; i < 32; ++i) Ok("CREATE TABLE t" + std::to_string(i) + " (id INTEGER)");
  Crash([](Database*, Connection* connection) {
    for (int i = 10; i < 16; ++i) {
      Must(connection, "INSERT INTO t VALUES (" + std::to_string(i) + ", 1)");
    }
  });
  Crash([](Database* database, Connection*) {
    // Several transactions left open, so that one of them draws each old id.
    static std::vector<std::unique_ptr<Connection>> open;
    for (int i = 20; i < 32; ++i) {
      open.push_back(database->Connect().value());
      Must(open.back().get(), "BEGIN");
      const std::string n = std::to_string(i);
      Must(open.back().get(), "INSERT INTO t" + n + " VALUES (" + n + ")");
    }
    FlushLog(database);
  });
  for (int i = 20; i < 32; ++i) EXPECT_EQ(Rows("SELECT id FROM t" + std::to_string(i)), "");
  EXPECT_EQ(Rows("SELECT id FROM t ORDER BY id LIMIT 99"), "1;2;3;10;11;12;13;14;15");
  ExpectIndexMatchesHeap("after two crashes");
}

// Ids must also keep climbing across a CLEAN restart.
TEST_F(RollbackTest, TransactionIdsNeverRepeat) {
  MakeTable();
  const txn_id_t before = database_->next_txn_id();
  Shut();
  Open();
  EXPECT_GE(database_->next_txn_id(), before);
}

// A rollback that finished just before the crash must stay finished: redo
// repeats its compensation records as well as the original changes.
TEST_F(RollbackTest, ACompletedRollbackSurvivesACrash) {
  MakeTable();
  for (int crash = 0; crash < 2; ++crash) {   // twice: recovery's own output is replayed too
    Crash([](Database* database, Connection* connection) {
      Must(connection, "BEGIN");
      Must(connection, "INSERT INTO t VALUES (4, 40)");
      Must(connection, "DELETE FROM t WHERE id = 1");
      Must(connection, "UPDATE t SET v = 99 WHERE id = 2");
      Must(connection, "ROLLBACK");
      FlushLog(database);
    });
    EXPECT_EQ(Rows("SELECT id, v FROM t ORDER BY id"), "1|10;2|20;3|20") << "crash " << crash;
    ExpectIndexMatchesHeap("crash " + std::to_string(crash));
  }
}

// --- the log file ----------------------------------------------------------

// Pages remember the LSN that last changed them. If numbering started again after
// the log was lost, recovery would skip new changes as already done.
TEST_F(RollbackTest, ALogDeletedAfterACleanCloseCostsNothing) {
  MakeTable();
  for (int i = 0; i < 20; ++i) Ok(InsertRange(100 + i * 10, 110 + i * 10));
  Shut();
  ASSERT_TRUE(fs::remove(dir_ / "r.slate.wal"));
  Open();
  const std::string before = Rows("SELECT COUNT(*) FROM t");
  EXPECT_EQ(before, "203");
  Crash([](Database*, Connection* connection) {
    Must(connection, "INSERT INTO t VALUES (1000, 1)");
    Must(connection, "DELETE FROM t WHERE id = 1");
  });
  EXPECT_EQ(Rows("SELECT COUNT(*) FROM t"), "203");
  EXPECT_EQ(Rows("SELECT id FROM t WHERE id = 1000"), "1000");
  ExpectIndexMatchesHeap("after losing the log");
}

TEST_F(RollbackTest, ALogDeletedAfterACrashIsReportedNotIgnored) {
  MakeTable();
  Shut();
  Open();
  Shut();
  const fs::path wal = dir_ / "r.slate.wal";
  const fs::path kept = dir_ / "kept.wal";
  const pid_t child = ::fork();
  if (child == 0) {
    Open();
    Must(connection_.get(), "INSERT INTO t VALUES (4, 40)");
    ::kill(::getpid(), SIGKILL);
  }
  int status = 0;
  ASSERT_EQ(::waitpid(child, &status, 0), child);
  ASSERT_TRUE(WIFSIGNALED(status));
  fs::rename(wal, kept);
  auto refused = Database::Open(dir_ / "r.slate", Options());
  ASSERT_FALSE(refused.ok());
  EXPECT_NE(refused.status().ToString().find("missing"), std::string::npos)
      << refused.status().ToString();
  fs::rename(kept, wal);   // and refusing did no harm
  Open();
  EXPECT_EQ(Rows("SELECT v FROM t WHERE id = 4"), "40");
}

// Commits keep going while the log is emptied under them; wherever the crash
// falls, every acknowledged one must be there.
TEST_F(RollbackTest, CrashesAroundLogTrimmingLoseNothing) {
  MakeTable();
  for (int round = 0; round < 12; ++round) {
    Shut();
    int fds[2];
    ASSERT_EQ(::pipe(fds), 0);
    const pid_t child = ::fork();
    if (child == 0) {
      DatabaseOptions options = Options();
      options.log_limit_bytes = 4096;
      auto database = Database::Open(dir_ / "r.slate", options);
      if (!database.ok()) ::_exit(3);
      auto connection = database.value()->Connect().value();
      for (int i = 0;; ++i) {
        const int id = 1000 * (round + 1) + i % 1000;
        if (i >= 1000) ::_exit(4);
        Must(connection.get(), "INSERT INTO t VALUES (" + std::to_string(id) + ", 7)");
        if (::write(fds[1], &id, sizeof id) != sizeof id) ::_exit(5);
      }
    }
    ::close(fds[1]);
    int last = 0;
    int id = 0;
    for (int i = 0; i < 60 + round * 7 && ::read(fds[0], &id, sizeof id) == sizeof id; ++i) last = id;
    ::kill(child, SIGKILL);
    while (::read(fds[0], &id, sizeof id) == sizeof id) last = id;   // acknowledged meanwhile
    ::close(fds[0]);
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    Open();
    ASSERT_TRUE(WIFSIGNALED(status)) << "exit " << WEXITSTATUS(status);
    const int first = 1000 * (round + 1);
    ASSERT_GT(last, first);
    const std::string found = Rows("SELECT COUNT(*) FROM t WHERE id >= " + std::to_string(first) +
                                   " AND id <= " + std::to_string(last));
    EXPECT_EQ(found, std::to_string(last - first + 1)) << "round " << round;
    ExpectIndexMatchesHeap("round " + std::to_string(round));
  }
}

// A page that is full, a few of its rows deleted, their space taken by many small
// ones: undoing the small ones left their slots behind, and the deleted rows no
// longer fitted. The rollback failed, and so did recovery, on every open.
TEST_F(RollbackTest, DeletedRowsFindRoomAgain) {
  Ok("CREATE TABLE other (id INTEGER)");
  for (int rows = 20; rows < 28; ++rows) {   // one of these fills the page
    const std::string table = "t" + std::to_string(rows);
    std::string large = "INSERT INTO " + table + " VALUES ";
    for (int i = 0; i < rows; ++i) {
      large += (i > 0 ? ", (" : "(") + std::to_string(i) + ", '" + std::string(300, 'x') + "')";
    }
    std::string small = "INSERT INTO " + table + " VALUES ";
    for (int i = 0; i < 200; ++i) small += (i > 0 ? ", (" : "(") + std::to_string(100 + i) + ", 's')";
    Ok("CREATE TABLE " + table + " (id INTEGER, s VARCHAR(400))");
    Ok(large);
    const std::string before = Rows("SELECT id, s FROM " + table + " ORDER BY id");

    Ok("BEGIN");
    Ok("DELETE FROM " + table + " WHERE id < 3");
    Ok(small);
    Ok("ROLLBACK");
    EXPECT_EQ(Rows("SELECT id, s FROM " + table + " ORDER BY id"), before) << rows;

    // The same, left for recovery to undo.
    Shut();
    const pid_t child = ::fork();
    if (child == 0) {
      auto database = Database::Open(dir_ / "r.slate", Options());
      if (!database.ok()) ::_exit(20);
      auto c = database.value()->Connect().value();
      if (!c->Execute("BEGIN").ok() ||
          !c->Execute("DELETE FROM " + table + " WHERE id < 3").ok() || !c->Execute(small).ok()) {
        ::_exit(21);
      }
      // Another transaction's commit makes the log so far durable.
      auto other = database.value()->Connect().value();
      if (!other->Execute("INSERT INTO other VALUES (1)").ok()) ::_exit(22);
      ::raise(SIGKILL);
    }
    int status = 0;
    ASSERT_EQ(::waitpid(child, &status, 0), child);
    ASSERT_TRUE(WIFSIGNALED(status)) << "exit " << WEXITSTATUS(status);
    Open();
    ASSERT_FALSE(HasFatalFailure());
    EXPECT_EQ(Rows("SELECT id, s FROM " + table + " ORDER BY id"), before) << rows;
  }
}

}  // namespace
}  // namespace slate
