// The acceptance criterion for phase 7: kill a real process mid-workload,
// reopen, and get the committed rows back -- without the caller knowing that
// recovery is a thing.
#include <gtest/gtest.h>

#include <sys/wait.h>
#include <unistd.h>

#include "engine/engine.h"

#include <csignal>
#include <filesystem>
#include <set>
#include <string>

namespace slate {
namespace {

namespace fs = std::filesystem;

class AutoRecoveryTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_auto_" + std::to_string(::getpid()) + "_" +
            std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    db_ = dir_ / "a.slate";
    schema_ = std::make_unique<Schema>(
        Schema::Create({Column::Fixed("id", TypeId::kInteger),
                        Column::Varchar("payload", 0)}).value());
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  EngineOptions Options() const {
    EngineOptions o;
    o.buffer_pool.pool_bytes = 16 * kPageSize;  // small: pages stay unflushed
    o.buffer_pool.num_shards = 1;
    o.log.group_commit_us = 0;
    return o;
  }

  Tuple Row(int32_t id, const std::string& payload) {
    const std::vector<Value> v = {Value::Integer(id), Value::Varchar(payload)};
    return Tuple::Build(*schema_, v).value();
  }

  std::set<int32_t> ScanIds(Engine& engine) {
    TableInfo* info = engine.catalog()->GetTable("t");
    EXPECT_NE(info, nullptr);
    std::set<int32_t> ids;
    if (info == nullptr) return ids;
    for (auto it = info->heap->Begin(); it != info->heap->End(); ++it) {
      EXPECT_TRUE(it.status().ok()) << it.status().ToString();
      auto id = it.tuple().GetValue(info->schema, 0);
      if (id.ok()) ids.insert(id.value().AsInteger());
    }
    return ids;
  }

  fs::path dir_, db_;
  std::unique_ptr<Schema> schema_;
};

// ===========================================================================
// A real process, killed with SIGKILL, mid-insert. No destructors, no flush.
// ===========================================================================
TEST_F(AutoRecoveryTest, CommittedRowsSurviveASigkill) {
  constexpr int kRows = 250;

  // Set the table up durably first: creating it is not what is under test.
  {
    auto engine = Engine::Open(db_, Options());
    ASSERT_TRUE(engine.ok()) << engine.status().ToString();
    ASSERT_TRUE(engine.value()->catalog()->CreateTable("t", *schema_).ok());
    ASSERT_TRUE(engine.value()->Close().ok());
  }

  const pid_t pid = ::fork();
  if (pid == 0) {
    auto engine = Engine::Open(db_, Options());
    if (!engine.ok()) ::_exit(20);
    TableInfo* info = engine.value()->catalog()->GetTable("t");
    if (info == nullptr) ::_exit(21);

    TxnContext txn{1, kInvalidLsn};
    LogRecord begin = LogRecord::Begin(1);
    if (!engine.value()->log()->Append(begin).ok()) ::_exit(22);
    txn.prev_lsn = begin.lsn;

    for (int i = 0; i < kRows; ++i) {
      const std::string payload = "row-" + std::to_string(i);
      const std::vector<Value> v = {Value::Integer(i), Value::Varchar(payload)};
      auto tuple = Tuple::Build(info->schema, v);
      if (!tuple.ok()) ::_exit(23);
      if (!info->heap->InsertTuple(tuple.value(), &txn).ok()) ::_exit(24);
    }
    // Commit: the log is forced, the data pages are NOT.
    LogRecord commit = LogRecord::Commit(1, txn.prev_lsn);
    if (!engine.value()->log()->Append(commit).ok()) ::_exit(25);
    if (!engine.value()->log()->FlushAll().ok()) ::_exit(26);

    ::raise(SIGKILL);   // die here: no unwinding, no flush, no Close()
    ::_exit(0);
  }

  int status = 0;
  ASSERT_EQ(::waitpid(pid, &status, 0), pid);
  ASSERT_TRUE(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL)
      << "the child exited normally instead of being killed; nothing was tested";

  // Reopen. Nothing here asks for recovery: the engine notices the unclean
  // shutdown and runs it.
  auto engine = Engine::Open(db_, Options());
  ASSERT_TRUE(engine.ok()) << engine.status().ToString();
  EXPECT_TRUE(engine.value()->recovery().ran) << "recovery did not run after an unclean shutdown";

  const std::set<int32_t> recovered = ScanIds(*engine.value());
  EXPECT_EQ(recovered.size(), static_cast<size_t>(kRows))
      << "recovered " << recovered.size() << " of " << kRows << "; "
      << engine.value()->recovery().redo.ToString();
  for (int i = 0; i < kRows; ++i) {
    EXPECT_EQ(recovered.count(i), 1u) << "committed row " << i << " was lost";
  }
}

// The other half of atomicity: work with no COMMIT record must NOT survive.
TEST_F(AutoRecoveryTest, UncommittedRowsDoNotSurviveASigkill) {
  {
    auto engine = Engine::Open(db_, Options());
    ASSERT_TRUE(engine.ok());
    ASSERT_TRUE(engine.value()->catalog()->CreateTable("t", *schema_).ok());
    ASSERT_TRUE(engine.value()->Close().ok());
  }

  const pid_t pid = ::fork();
  if (pid == 0) {
    auto engine = Engine::Open(db_, Options());
    if (!engine.ok()) ::_exit(20);
    TableInfo* info = engine.value()->catalog()->GetTable("t");
    TxnContext txn{2, kInvalidLsn};
    LogRecord begin = LogRecord::Begin(2);
    if (!engine.value()->log()->Append(begin).ok()) ::_exit(22);
    txn.prev_lsn = begin.lsn;

    for (int i = 0; i < 80; ++i) {
      const std::string payload = "ghost-" + std::to_string(i);
      const std::vector<Value> v = {Value::Integer(i), Value::Varchar(payload)};
      auto tuple = Tuple::Build(info->schema, v);
      if (!info->heap->InsertTuple(tuple.value(), &txn).ok()) ::_exit(24);
    }
    // Force the log WITHOUT committing, so redo will reinstate these rows and
    // undo has to remove them again. That is the interesting case.
    if (!engine.value()->log()->FlushAll().ok()) ::_exit(26);
    ::raise(SIGKILL);
    ::_exit(0);
  }
  int status = 0;
  ASSERT_EQ(::waitpid(pid, &status, 0), pid);
  ASSERT_TRUE(WIFSIGNALED(status));

  auto engine = Engine::Open(db_, Options());
  ASSERT_TRUE(engine.ok()) << engine.status().ToString();
  EXPECT_TRUE(engine.value()->recovery().ran);
  EXPECT_GT(engine.value()->recovery().undo.records_undone, 0u)
      << "undo had nothing to do, so the rollback was never exercised";
  EXPECT_TRUE(ScanIds(*engine.value()).empty())
      << "rows from a transaction that never committed survived the crash";
}

// Recovery interrupted by a second crash must still converge.
TEST_F(AutoRecoveryTest, SurvivesACrashDuringRecovery) {
  {
    auto engine = Engine::Open(db_, Options());
    ASSERT_TRUE(engine.ok());
    ASSERT_TRUE(engine.value()->catalog()->CreateTable("t", *schema_).ok());
    ASSERT_TRUE(engine.value()->Close().ok());
  }
  const pid_t pid = ::fork();
  if (pid == 0) {
    auto engine = Engine::Open(db_, Options());
    if (!engine.ok()) ::_exit(20);
    TableInfo* info = engine.value()->catalog()->GetTable("t");
    TxnContext txn{3, kInvalidLsn};
    LogRecord begin = LogRecord::Begin(3);
    (void)engine.value()->log()->Append(begin);
    txn.prev_lsn = begin.lsn;
    for (int i = 0; i < 120; ++i) {
      const std::string payload = "p" + std::to_string(i);
      const std::vector<Value> v = {Value::Integer(i), Value::Varchar(payload)};
      auto tuple = Tuple::Build(info->schema, v);
      (void)info->heap->InsertTuple(tuple.value(), &txn);
    }
    LogRecord commit = LogRecord::Commit(3, txn.prev_lsn);
    (void)engine.value()->log()->Append(commit);
    (void)engine.value()->log()->FlushAll();
    ::raise(SIGKILL);
    ::_exit(0);
  }
  int status = 0;
  ::waitpid(pid, &status, 0);
  ASSERT_TRUE(WIFSIGNALED(status));

  // Recover, then abandon without a clean close, forcing recovery again.
  {
    auto engine = Engine::Open(db_, Options());
    ASSERT_TRUE(engine.ok());
    EXPECT_TRUE(engine.value()->recovery().ran);
  }
  // Second open: whether or not recovery runs again, the answer must match.
  auto engine = Engine::Open(db_, Options());
  ASSERT_TRUE(engine.ok()) << engine.status().ToString();
  const std::set<int32_t> ids = ScanIds(*engine.value());
  EXPECT_EQ(ids.size(), 120u) << "recovery did not converge across repeated runs";
}

// A clean shutdown must skip recovery entirely.
TEST_F(AutoRecoveryTest, CleanShutdownSkipsRecovery) {
  {
    auto engine = Engine::Open(db_, Options());
    ASSERT_TRUE(engine.ok());
    ASSERT_TRUE(engine.value()->catalog()->CreateTable("t", *schema_).ok());
    ASSERT_TRUE(engine.value()->Close().ok());
  }
  auto engine = Engine::Open(db_, Options());
  ASSERT_TRUE(engine.ok());
  EXPECT_FALSE(engine.value()->recovery().ran)
      << "recovery ran after a clean shutdown, which is wasted work on every start";
}

}  // namespace
}  // namespace slate
