// Do the heap and its indexes still agree after a crash?
//
// ===========================================================================
// Written BEFORE index logging existed, as its acceptance criterion -- the same
// discipline as the phase 7 crash matrix. It failed with "200 of 200 recovered
// rows are absent from the index" until the tree logged; it now passes.
//
// The failure mode being guarded against is worse than a lost index. The heap
// is recovered by redo; an unlogged index is not. So after a crash an index
// entry can point at a row that redo rolled back, or a recovered row can have
// no index entry at all -- and every subsequent index scan returns wrong
// answers SILENTLY. A missing index is an outage; a wrong index is data
// corruption that looks like success.
// ===========================================================================
#include <gtest/gtest.h>

#include <sys/wait.h>
#include <unistd.h>

#include "api/database.h"
#include "engine/engine.h"
#include "index/b_plus_tree.h"

#include <cstdio>
#include <csignal>
#include <filesystem>
#include <set>
#include <string>

namespace slate {
namespace {

namespace fs = std::filesystem;

class IndexCrashTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_idxcrash_" + std::to_string(::getpid()) + "_" +
            std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    db_ = dir_ / "i.slate";

    schema_ = std::make_unique<Schema>(
        Schema::Create({Column::Fixed("id", TypeId::kInteger),
                        Column::Varchar("payload", 0)}).value());
    key_schema_ = std::make_unique<KeySchema>(
        KeySchema::Create({KeyColumn{0, TypeId::kInteger, SortOrder::kAscending,
                                     NullOrder::kNullsFirst}}).value());
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  EngineOptions Options() const {
    EngineOptions o;
    o.buffer_pool.pool_bytes = 16 * kPageSize;   // small: pages stay unflushed
    o.buffer_pool.num_shards = 1;
    o.log.group_commit_us = 0;
    return o;
  }

  static EncodedKey Key(const KeySchema& ks, int32_t id) {
    return EncodeKey(ks, {Value::Integer(id)}).value();
  }

  fs::path dir_, db_;
  std::unique_ptr<Schema> schema_;
  std::unique_ptr<KeySchema> key_schema_;
};

// DISABLED_ so the suite stays green while this documents a known gap. Remove
// the prefix once the B+ tree logs; it should then pass without other changes.
// Run it explicitly with --gtest_also_run_disabled_tests.
//
// Current observed failure, which is the review's finding demonstrated rather
// than argued:
//
//     200 of 200 recovered rows are absent from the index
//     the index and the heap disagree on how many rows exist
//
// The heap recovers all 200 rows. The index recovers none of them.
TEST_F(IndexCrashTest, HeapAndIndexAgreeAfterASigkill) {
  constexpr int kRows = 200;
  page_id_t index_root = kInvalidPageId;

  // Create the table and an empty index, and make both durable. Creating them
  // is not what is under test.
  {
    auto engine = Engine::Open(db_, Options());
    ASSERT_TRUE(engine.ok()) << engine.status().ToString();
    ASSERT_TRUE(engine.value()->catalog()->CreateTable("t", *schema_).ok());

    auto tree = BPlusTree::Create(engine.value()->pool(), *key_schema_);
    ASSERT_TRUE(tree.ok()) << tree.status().ToString();
    index_root = tree.value().root_page_id();

    ASSERT_TRUE(engine.value()->catalog()
                    ->CreateIndex("idx", engine.value()->catalog()->GetTable("t")->oid,
                                  index_root, {0})
                    .ok());
    ASSERT_TRUE(engine.value()->Close().ok());
  }

  const pid_t pid = ::fork();
  if (pid == 0) {
    auto engine = Engine::Open(db_, Options());
    if (!engine.ok()) ::_exit(20);
    TableInfo* info = engine.value()->catalog()->GetTable("t");
    if (info == nullptr) ::_exit(21);

    IndexInfo* index = engine.value()->catalog()->GetIndex("idx");
    if (index == nullptr) ::_exit(28);
    BPlusTree tree = BPlusTree::Open(engine.value()->pool(), index->root_page_id, *key_schema_);
    tree.set_log(engine.value()->log());

    TxnContext txn{1, kInvalidLsn, nullptr};
    tree.set_txn(&txn);
    LogRecord begin = LogRecord::Begin(1);
    if (!engine.value()->log()->Append(begin).ok()) ::_exit(22);
    txn.prev_lsn = begin.lsn;

    for (int i = 0; i < kRows; ++i) {
      const std::string payload = "row-" + std::to_string(i);
      const std::vector<Value> values = {Value::Integer(i), Value::Varchar(payload)};
      auto tuple = Tuple::Build(info->schema, values);
      if (!tuple.ok()) ::_exit(23);
      auto rid = info->heap->InsertTuple(tuple.value(), &txn);
      if (!rid.ok()) ::_exit(24);
      // Index the row the heap just placed. Heap and index must stay in step.
      if (!tree.Insert(Key(*key_schema_, i), rid.value()).ok()) ::_exit(25);
    }

    LogRecord commit = LogRecord::Commit(1, txn.prev_lsn);
    if (!engine.value()->log()->Append(commit).ok()) ::_exit(26);
    if (!engine.value()->log()->FlushAll().ok()) ::_exit(27);

    ::raise(SIGKILL);   // no unwinding, no flush, no Close()
    ::_exit(0);
  }

  int status = 0;
  ASSERT_EQ(::waitpid(pid, &status, 0), pid);
  ASSERT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL)
      << "the child exited normally; nothing was tested";

  // Reopen: the engine recovers automatically.
  auto engine = Engine::Open(db_, Options());
  ASSERT_TRUE(engine.ok()) << engine.status().ToString();
  EXPECT_TRUE(engine.value()->recovery().ran);

  TableInfo* info = engine.value()->catalog()->GetTable("t");
  ASSERT_NE(info, nullptr);

  // What the heap actually holds after recovery.
  std::set<int32_t> heap_ids;
  for (auto it = info->heap->Begin(); it != info->heap->End(); ++it) {
    ASSERT_TRUE(it.status().ok()) << it.status().ToString();
    auto id = it.tuple().GetValue(info->schema, 0);
    if (id.ok()) heap_ids.insert(id.value().AsInteger());
  }
  EXPECT_EQ(heap_ids.size(), static_cast<size_t>(kRows))
      << "the heap itself did not recover; that is a phase 7 regression, not an index problem";

  // The root comes from the catalog, exactly as a real query would get it.
  IndexInfo* index = engine.value()->catalog()->GetIndex("idx");
  ASSERT_NE(index, nullptr) << "the index is not in the catalog after recovery";
  BPlusTree tree = BPlusTree::Open(engine.value()->pool(), index->root_page_id, *key_schema_);

  // 1. The index must be structurally sound. A crash mid-split can leave a
  //    sibling the parent does not reference.
  EXPECT_TRUE(tree.Validate().ok())
      << "the index is structurally invalid after the crash: " << tree.Validate().ToString();

  // 2. Every row the heap has must be findable through the index. A missing
  //    entry means a query using the index silently omits a row.
  size_t missing = 0;
  for (const int32_t id : heap_ids) {
    if (!tree.Lookup(Key(*key_schema_, id)).ok()) ++missing;
  }
  EXPECT_EQ(missing, 0u) << missing << " of " << heap_ids.size()
                         << " recovered rows are absent from the index";

  // 3. Every index entry must point at a row that actually exists. A dangling
  //    entry means a query returns a row that was rolled back.
  size_t dangling = 0;
  size_t entries = 0;
  for (auto it = tree.Begin(); it != tree.End(); ++it) {
    ASSERT_TRUE(it.status().ok()) << it.status().ToString();
    ++entries;
    if (!info->heap->GetTuple(it.rid()).ok()) ++dangling;
  }
  EXPECT_EQ(dangling, 0u) << dangling << " index entries point at rows that do not exist";
  EXPECT_EQ(entries, heap_ids.size()) << "the index and the heap disagree on how many rows exist";
}

// ===========================================================================
// The case that motivates persisting the root at all.
//
// 200 rows fit in a single leaf, so the earlier test never splits the root and
// would pass even if the root pointer were never written down. This one inserts
// enough to split it repeatedly, then crashes. Reopening at a stale root would
// descend into what is now an interior node and silently return a fraction of
// the index -- wrong answers that look like correct ones.
// ===========================================================================
TEST_F(IndexCrashTest, RootSplitSurvivesACrash) {
  constexpr int kRows = 4000;   // far past one leaf

  {
    auto engine = Engine::Open(db_, Options());
    ASSERT_TRUE(engine.ok()) << engine.status().ToString();
    ASSERT_TRUE(engine.value()->catalog()->CreateTable("t", *schema_).ok());
    auto tree = BPlusTree::Create(engine.value()->pool(), *key_schema_);
    ASSERT_TRUE(tree.ok());
    ASSERT_TRUE(engine.value()->catalog()
                    ->CreateIndex("idx", engine.value()->catalog()->GetTable("t")->oid,
                                  tree.value().root_page_id(), {0})
                    .ok());
    ASSERT_TRUE(engine.value()->Close().ok());
  }

  const pid_t pid = ::fork();
  if (pid == 0) {
    auto engine = Engine::Open(db_, Options());
    if (!engine.ok()) ::_exit(20);
    Catalog* catalog = engine.value()->catalog();
    IndexInfo* index = catalog->GetIndex("idx");
    if (index == nullptr) ::_exit(28);
    const page_id_t original_root = index->root_page_id;

    BPlusTree tree = BPlusTree::Open(engine.value()->pool(), original_root, *key_schema_);
    tree.set_log(engine.value()->log());

    TxnContext txn{1, kInvalidLsn, nullptr};
    tree.set_txn(&txn);
    LogRecord begin = LogRecord::Begin(1);
    if (!engine.value()->log()->Append(begin).ok()) ::_exit(22);
    txn.prev_lsn = begin.lsn;

    for (int i = 0; i < kRows; ++i) {
      if (!tree.Insert(Key(*key_schema_, i), RID{500, static_cast<slot_id_t>(i % 1000)}).ok()) {
        ::_exit(25);
      }
    }
    // The whole point: the root must have split.
    auto height = tree.Height();
    if (!height.ok() || height.value() < 2) ::_exit(30);

    LogRecord commit = LogRecord::Commit(1, txn.prev_lsn);
    if (!engine.value()->log()->Append(commit).ok()) ::_exit(26);
    if (!engine.value()->log()->FlushAll().ok()) ::_exit(27);
    ::raise(SIGKILL);
    ::_exit(0);
  }

  int status = 0;
  ASSERT_EQ(::waitpid(pid, &status, 0), pid);
  ASSERT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL)
      << "child exited " << WEXITSTATUS(status) << " instead of being killed"
      << (WEXITSTATUS(status) == 30 ? " (the root never split; raise kRows)" : "");

  auto engine = Engine::Open(db_, Options());
  ASSERT_TRUE(engine.ok()) << engine.status().ToString();
  IndexInfo* index = engine.value()->catalog()->GetIndex("idx");
  ASSERT_NE(index, nullptr);

  BPlusTree tree = BPlusTree::Open(engine.value()->pool(), index->root_page_id, *key_schema_);
  EXPECT_TRUE(tree.Validate().ok()) << tree.Validate().ToString();

  auto height = tree.Height();
  ASSERT_TRUE(height.ok());
  EXPECT_GT(height.value(), 1u) << "the tree is a single leaf; the root never split";

  size_t found = 0;
  for (int i = 0; i < kRows; ++i) {
    if (tree.Lookup(Key(*key_schema_, i)).ok()) ++found;
  }
  EXPECT_EQ(found, static_cast<size_t>(kRows))
      << "only " << found << " of " << kRows
      << " keys are reachable -- the tree was reopened at a stale root";
}

// ===========================================================================
// DDL must survive a crash too.
//
// The catalog lives in ordinary tables, so recovering it is the same problem as
// recovering user data -- but only if its writes are logged. CreateTable and
// WriteColumnRows write unlogged today, so a table created and then lost to a
// crash comes back with no schema, or does not come back at all.
//
// A table that survives WITHOUT its columns is the worse outcome: the catalog
// reports it exists, and every read of it decodes bytes against an empty schema.
// ===========================================================================
TEST_F(IndexCrashTest, CreatedTableSurvivesACrash) {
  {
    auto engine = Engine::Open(db_, Options());
    ASSERT_TRUE(engine.ok()) << engine.status().ToString();
    ASSERT_TRUE(engine.value()->catalog()->CreateTable("existing", *schema_).ok());
    ASSERT_TRUE(engine.value()->Close().ok());
  }

  const pid_t pid = ::fork();
  if (pid == 0) {
    auto engine = Engine::Open(db_, Options());
    if (!engine.ok()) ::_exit(20);
    // Create a SECOND table, then die before any checkpoint.
    if (!engine.value()->catalog()->CreateTable("fresh", *schema_).ok()) ::_exit(21);
    if (!engine.value()->log()->FlushAll().ok()) ::_exit(22);
    ::raise(SIGKILL);
    ::_exit(0);
  }
  int status = 0;
  ASSERT_EQ(::waitpid(pid, &status, 0), pid);
  ASSERT_TRUE(WIFSIGNALED(status)) << "child exited " << WEXITSTATUS(status);

  auto engine = Engine::Open(db_, Options());
  ASSERT_TRUE(engine.ok()) << engine.status().ToString();

  // The pre-existing table must be untouched.
  TableInfo* existing = engine.value()->catalog()->GetTable("existing");
  ASSERT_NE(existing, nullptr) << "a table created before the crash disappeared";
  EXPECT_EQ(existing->schema.column_count(), schema_->column_count());

  TableInfo* fresh = engine.value()->catalog()->GetTable("fresh");
  ASSERT_NE(fresh, nullptr) << "a table created before the crash was not recovered";
  // The schema matters as much as the name: a table present without its columns
  // is worse than a table that is simply absent.
  ASSERT_EQ(fresh->schema.column_count(), schema_->column_count())
      << "the table recovered without its columns";
  EXPECT_EQ(fresh->schema.column(0).name, schema_->column(0).name);
  EXPECT_EQ(fresh->schema.column(1).type, schema_->column(1).type);

  // And it must actually be usable.
  const std::vector<Value> values = {Value::Integer(1), Value::Varchar("after recovery")};
  auto tuple = Tuple::Build(fresh->schema, values);
  ASSERT_TRUE(tuple.ok());
  EXPECT_TRUE(fresh->heap->InsertTuple(tuple.value()).ok())
      << "the recovered table's heap is unusable";
}


// CREATE INDEX itself, crashing before anything is checkpointed.
//
// The tests above create their index and then CLOSE the database, which writes
// the root page out and hides whether creating it was ever logged. It was not:
// any CREATE INDEX followed by a crash left a database that refused to open.
TEST_F(IndexCrashTest, IndexesCreatedThroughSqlSurviveACrash) {
  constexpr int kRows = 1500;   // several leaves, so both trees split their root
  const pid_t pid = ::fork();
  ASSERT_GE(pid, 0);
  if (pid == 0) {
    auto database = Database::Open(db_);
    if (!database.ok()) ::_exit(20);
    auto connection = database.value()->Connect();
    if (!connection.ok()) ::_exit(21);
    std::string rows;
    for (int i = 0; i < kRows; ++i) {
      if (i > 0) rows += ", ";
      rows += "(" + std::to_string(i) + ", " + std::to_string(i % 3) + ")";
    }
    for (const std::string& sql : {
             std::string{"CREATE TABLE t (id INTEGER, v INTEGER)"},
             std::string{"CREATE UNIQUE INDEX t_id ON t (id)"},   // maintained row by row
             "INSERT INTO t VALUES " + rows,
             std::string{"CREATE INDEX t_v ON t (v)"},            // backfilled, with duplicates
             std::string{"CREATE TABLE untouched (n INTEGER)"},
             std::string{"CREATE INDEX untouched_n ON untouched (n)"},   // never written to
             // LAST, so the log ends in an ordinary index insert. Ending in a
             // page image instead hid that undo choked on exactly this record.
             "INSERT INTO t VALUES (" + std::to_string(kRows) + ", 1)",
         }) {
      if (!connection.value()->Execute(sql).ok()) ::_exit(22);
    }
    ::kill(::getpid(), SIGKILL);
  }
  int status = 0;
  ASSERT_EQ(::waitpid(pid, &status, 0), pid);
  ASSERT_TRUE(WIFSIGNALED(status)) << "child exited " << WEXITSTATUS(status);

  auto database = Database::Open(db_);
  ASSERT_TRUE(database.ok()) << database.status().ToString();
  auto connection = database.value()->Connect();
  ASSERT_TRUE(connection.ok());

  // ORDER BY ... LIMIT walks the whole index, so a missing entry is a missing row.
  for (const std::string sql : {"SELECT id, v FROM t ORDER BY id LIMIT 9999",
                                "SELECT id, v FROM t ORDER BY v LIMIT 9999"}) {
    auto plan = connection.value()->Explain(sql);
    ASSERT_TRUE(plan.ok()) << plan.status().ToString();
    ASSERT_NE(plan.value().find("index-scan"), std::string::npos) << plan.value();
    auto result = connection.value()->Execute(sql);
    ASSERT_TRUE(result.ok()) << result.status().ToString();
    EXPECT_EQ(result.value().rows.size(), static_cast<size_t>(kRows) + 1) << sql;
  }
  // An index that never held anything must still be a usable empty tree.
  ASSERT_TRUE(connection.value()->Execute("INSERT INTO untouched VALUES (7), (7)").ok());
  auto found = connection.value()->Execute("SELECT n FROM untouched ORDER BY n LIMIT 10");
  ASSERT_TRUE(found.ok()) << found.status().ToString();
  EXPECT_EQ(found.value().rows.size(), 2u);
}

// The index gives a page up and gets it back, all in one session. Taking it back
// wipes it on disk at once, while the log still holds changes from its first life.
// Recovery used to fail on the first of those, and the database never opened again.
TEST_F(IndexCrashTest, APageFreedAndReusedBeforeACrash) {
  const auto rows = [](int from, int to, char letter) {
    std::string sql = "INSERT INTO t VALUES ";
    for (int i = from; i < to; ++i) {
      sql += (i > from ? ", (" : "(") + std::to_string(i) + ", '" +
             std::string(300, letter) + std::to_string(i) + "')";
    }
    return sql;
  };
  {
    auto database = Database::Open(db_.string());
    ASSERT_TRUE(database.ok()) << database.status().ToString();
    auto c = database.value()->Connect().value();
    ASSERT_TRUE(c->Execute("CREATE TABLE t (id INTEGER PRIMARY KEY, s VARCHAR(400))").ok());
    ASSERT_TRUE(c->Execute("CREATE INDEX t_s ON t (s)").ok());
    ASSERT_TRUE(c->Execute(rows(100, 150, 'm')).ok());   // three leaves, the last with room
  }

  const pid_t pid = ::fork();
  if (pid == 0) {
    auto database = Database::Open(db_.string());
    if (!database.ok()) ::_exit(20);
    auto c = database.value()->Connect().value();
    // Into a leaf that already exists, then the leaves merge away, then others are
    // split off, on the same pages.
    if (!c->Execute(rows(150, 152, 'm')).ok()) ::_exit(22);
    for (int i = 100; i < 150; ++i) {
      if (!c->Execute("DELETE FROM t WHERE id = " + std::to_string(i)).ok()) ::_exit(23);
    }
    for (int i = 300; i < 500; ++i) {
      if (!c->Execute(rows(i, i + 1, i % 2 == 0 ? 'a' : 'z')).ok()) ::_exit(24);
    }
    ::raise(SIGKILL);
    ::_exit(0);
  }
  int status = 0;
  ASSERT_EQ(::waitpid(pid, &status, 0), pid);
  ASSERT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL) << WEXITSTATUS(status);

  auto database = Database::Open(db_.string());
  ASSERT_TRUE(database.ok()) << database.status().ToString();
  auto c = database.value()->Connect().value();
  for (const char* sql : {"SELECT id FROM t", "SELECT id FROM t ORDER BY s LIMIT 9999",
                          "SELECT id FROM t ORDER BY id LIMIT 9999"}) {
    auto result = c->Execute(sql);
    ASSERT_TRUE(result.ok()) << result.status().ToString();
    std::set<int32_t> ids;
    for (const Row& row : result.value().rows) ids.insert(row.values[0].AsInteger());
    EXPECT_EQ(result.value().rows.size(), 202u) << sql;
    EXPECT_EQ(ids.size(), 202u) << sql;
    EXPECT_EQ(*ids.begin(), 150) << sql;
  }
}

}  // namespace
}  // namespace slate
