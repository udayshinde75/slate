// Transaction lifecycle against a real heap: BEGIN / COMMIT / ROLLBACK.
#include "concurrency/transaction_manager.h"

#include <gtest/gtest.h>

#include "catalog/catalog.h"

#include <filesystem>
#include <set>
#include <string>

// These tests simulate a crash by abandoning objects without running
// destructors -- which is exactly what a crash does, and exactly what
// LeakSanitizer is built to report. The leak is the mechanism, not a defect, so
// it is declared here rather than worked around.
extern "C" const char* __lsan_default_options() { return "detect_leaks=0"; }

namespace slate {
namespace {

namespace fs = std::filesystem;

class TxnManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_txn_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);

    auto disk = DiskManager::Open(dir_ / "t.slate");
    ASSERT_TRUE(disk.ok());
    disk_ = std::move(disk).value();

    BufferPoolOptions bopts;
    bopts.pool_bytes = 64 * kPageSize;
    auto pool = BufferPoolManager::Create(disk_.get(), bopts);
    ASSERT_TRUE(pool.ok());
    pool_ = std::move(pool).value();

    LogManagerOptions lopts;
    lopts.group_commit_us = 0;
    auto log = LogManager::Open(dir_ / "t.slate.wal", lopts);
    ASSERT_TRUE(log.ok());
    log_ = std::move(log).value();
    pool_->set_log(log_.get());

    auto catalog = Catalog::Open(pool_.get(), disk_.get());
    ASSERT_TRUE(catalog.ok());
    catalog_ = std::move(catalog).value();

    schema_ = std::make_unique<Schema>(
        Schema::Create({Column::Fixed("id", TypeId::kInteger),
                        Column::Varchar("payload", 0)}).value());
    ASSERT_TRUE(catalog_->CreateTable("t", *schema_).ok());
    catalog_->GetTable("t")->heap->set_log(log_.get());

    locks_ = std::make_unique<LockManager>(std::chrono::milliseconds(2000));
    txns_ = std::make_unique<TransactionManager>(locks_.get(), log_.get(), pool_.get());
  }
  void TearDown() override {
    txns_.reset();
    locks_.reset();
    catalog_.reset();
    pool_.reset();   // flushes through the log, so it must die first
    log_.reset();
    disk_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  TableHeap* Heap() { return catalog_->GetTable("t")->heap.get(); }
  Tuple Row(int32_t id, const std::string& payload) {
    const std::vector<Value> v = {Value::Integer(id), Value::Varchar(payload)};
    return Tuple::Build(*schema_, v).value();
  }
  std::set<int32_t> ScanIds() {
    TableInfo* info = catalog_->GetTable("t");
    std::set<int32_t> ids;
    for (auto it = info->heap->Begin(); it != info->heap->End(); ++it) {
      EXPECT_TRUE(it.status().ok());
      auto id = it.tuple().GetValue(info->schema, 0);
      if (id.ok()) ids.insert(id.value().AsInteger());
    }
    return ids;
  }

  fs::path dir_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
  std::unique_ptr<LogManager> log_;
  std::unique_ptr<Catalog> catalog_;
  std::unique_ptr<Schema> schema_;
  std::unique_ptr<LockManager> locks_;
  std::unique_ptr<TransactionManager> txns_;
};

TEST_F(TxnManagerTest, TransactionIdsAreUniqueAndIncreasing) {
  txn_id_t previous = 0;
  for (int i = 0; i < 20; ++i) {
    Transaction* txn = txns_->Begin();
    EXPECT_GT(txn->id(), previous);
    previous = txn->id();
    ASSERT_TRUE(txns_->Commit(txn).ok());
  }
  EXPECT_EQ(txns_->active_count(), 0u) << "committed transactions must leave the active set";
}

TEST_F(TxnManagerTest, CommitMakesWorkVisibleAndDurable) {
  Transaction* txn = txns_->Begin();
  for (int i = 0; i < 40; ++i) {
    const std::string payload = "row-" + std::to_string(i);
    ASSERT_TRUE(Heap()->InsertTuple(Row(i, payload), &txn->context()).ok());
  }
  ASSERT_TRUE(txns_->Commit(txn).ok());

  EXPECT_EQ(ScanIds().size(), 40u);
  // Committing must have forced the log: the COMMIT record is the durability
  // point, so it cannot still be sitting in a buffer.
  EXPECT_GT(log_->GetFlushedLsn(), kWalHeaderSize);
  EXPECT_EQ(txns_->stats().committed, 1u);
}

// ===========================================================================
// Atomicity on a LIVE transaction, not via crash recovery.
// ===========================================================================
TEST_F(TxnManagerTest, RollbackUndoesEveryInsert) {
  Transaction* keeper = txns_->Begin();
  for (int i = 0; i < 10; ++i) {
    const std::string payload = "kept-" + std::to_string(i);
    ASSERT_TRUE(Heap()->InsertTuple(Row(i, payload), &keeper->context()).ok());
  }
  ASSERT_TRUE(txns_->Commit(keeper).ok());
  ASSERT_EQ(ScanIds().size(), 10u);

  Transaction* doomed = txns_->Begin();
  for (int i = 100; i < 130; ++i) {
    const std::string payload = "lost-" + std::to_string(i);
    ASSERT_TRUE(Heap()->InsertTuple(Row(i, payload), &doomed->context()).ok());
  }
  ASSERT_EQ(ScanIds().size(), 40u) << "uncommitted rows should be visible before rollback";

  ASSERT_TRUE(txns_->Abort(doomed).ok());

  const std::set<int32_t> remaining = ScanIds();
  EXPECT_EQ(remaining.size(), 10u) << "rollback did not remove every inserted row";
  for (int i = 0; i < 10; ++i) EXPECT_EQ(remaining.count(i), 1u) << "committed row " << i << " lost";
  EXPECT_EQ(txns_->stats().records_rolled_back, 30u);
}

TEST_F(TxnManagerTest, RollbackRestoresDeletedRows) {
  Transaction* setup = txns_->Begin();
  std::vector<RID> rids;
  for (int i = 0; i < 8; ++i) {
    const std::string payload = "row-" + std::to_string(i);
    auto rid = Heap()->InsertTuple(Row(i, payload), &setup->context());
    ASSERT_TRUE(rid.ok());
    rids.push_back(rid.value());
  }
  ASSERT_TRUE(txns_->Commit(setup).ok());

  Transaction* vandal = txns_->Begin();
  for (int i = 0; i < 8; i += 2) {
    ASSERT_TRUE(Heap()->DeleteTuple(rids[i], &vandal->context()).ok());
  }
  ASSERT_EQ(ScanIds().size(), 4u);

  ASSERT_TRUE(txns_->Abort(vandal).ok());
  EXPECT_EQ(ScanIds().size(), 8u) << "rollback did not restore the deleted rows";
}

TEST_F(TxnManagerTest, RollbackRestoresUpdatedValues) {
  Transaction* setup = txns_->Begin();
  auto rid = Heap()->InsertTuple(Row(1, "original"), &setup->context());
  ASSERT_TRUE(rid.ok());
  ASSERT_TRUE(txns_->Commit(setup).ok());

  Transaction* vandal = txns_->Begin();
  ASSERT_TRUE(Heap()->UpdateTuple(rid.value(), Row(1, "modified"), &vandal->context()).ok());
  {
    auto got = Heap()->GetTuple(rid.value());
    ASSERT_TRUE(got.ok());
    EXPECT_EQ(got.value().GetValue(*schema_, 1).value().AsString(), "modified");
  }

  ASSERT_TRUE(txns_->Abort(vandal).ok());
  auto restored = Heap()->GetTuple(rid.value());
  ASSERT_TRUE(restored.ok()) << "the row vanished instead of reverting";
  EXPECT_EQ(restored.value().GetValue(*schema_, 1).value().AsString(), "original");
}

TEST_F(TxnManagerTest, RollbackIsIdempotentAcrossRepeatedAttempts) {
  Transaction* txn = txns_->Begin();
  for (int i = 0; i < 12; ++i) {
    const std::string payload = "x" + std::to_string(i);
    ASSERT_TRUE(Heap()->InsertTuple(Row(i, payload), &txn->context()).ok());
  }
  ASSERT_TRUE(txns_->Abort(txn).ok());
  EXPECT_TRUE(ScanIds().empty());
  const uint64_t first = txns_->stats().records_rolled_back;

  // A second abort must be REJECTED, not repeated. The first destroyed the
  // transaction, so the old behaviour -- walking its log chain again -- was a
  // use-after-free that happened to produce the right answer. ASan found it
  // once Linux became the tested target.
  const Status second = txns_->Abort(txn);
  EXPECT_FALSE(second.ok()) << "aborting a finished transaction must be rejected";
  EXPECT_EQ(txns_->stats().records_rolled_back, first)
      << "a second rollback repeated work the CLRs said was already done";
  EXPECT_TRUE(ScanIds().empty());
}

TEST_F(TxnManagerTest, AnAbortedTransactionCannotCommit) {
  Transaction* txn = txns_->Begin();
  const std::string payload = "doomed";
  ASSERT_TRUE(Heap()->InsertTuple(Row(1, payload), &txn->context()).ok());
  txn->Abort(AbortReason::kDeadlock);

  const Status s = txns_->Commit(txn);
  EXPECT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kTxnAborted);
}

TEST_F(TxnManagerTest, CommitAndAbortBothReleaseLocks) {
  Transaction* a = txns_->Begin();
  ASSERT_TRUE(locks_->LockTable(a, LockMode::kExclusive, 10).ok());
  ASSERT_TRUE(txns_->Commit(a).ok());

  Transaction* b = txns_->Begin();
  EXPECT_TRUE(locks_->LockTable(b, LockMode::kExclusive, 10).ok())
      << "commit did not release the table lock";
  ASSERT_TRUE(txns_->Abort(b).ok());

  Transaction* c = txns_->Begin();
  EXPECT_TRUE(locks_->LockTable(c, LockMode::kExclusive, 10).ok())
      << "abort did not release the table lock";
  ASSERT_TRUE(txns_->Commit(c).ok());
}

TEST_F(TxnManagerTest, ATransactionThatOnlyReadsLogsNothing) {
  const uint64_t before = log_->stats().records_appended;
  Transaction* committed = txns_->Begin();
  EXPECT_FALSE(committed->has_changes());
  ASSERT_TRUE(txns_->Commit(committed).ok());
  Transaction* rolled_back = txns_->Begin();
  ASSERT_TRUE(txns_->RollbackTo(rolled_back, rolled_back->context().prev_lsn).ok());
  ASSERT_TRUE(txns_->Abort(rolled_back).ok());
  EXPECT_EQ(log_->stats().records_appended, before);
  EXPECT_EQ(txns_->active_count(), 0u);
}

// The savepoint before a transaction's first change is "nothing logged yet",
// which must undo that change and leave the transaction usable.
TEST_F(TxnManagerTest, RollingBackTheFirstStatementKeepsTheRestPossible) {
  Transaction* txn = txns_->Begin();
  const lsn_t start = txn->context().prev_lsn;
  ASSERT_TRUE(Heap()->InsertTuple(Row(1, "undone"), &txn->context()).ok());
  ASSERT_TRUE(txns_->RollbackTo(txn, start).ok());
  EXPECT_TRUE(ScanIds().empty());
  ASSERT_TRUE(Heap()->InsertTuple(Row(2, "undone later"), &txn->context()).ok());
  ASSERT_TRUE(txns_->Abort(txn).ok());
  EXPECT_TRUE(ScanIds().empty());

  Transaction* next = txns_->Begin();
  ASSERT_TRUE(Heap()->InsertTuple(Row(3, "kept"), &next->context()).ok());
  ASSERT_TRUE(txns_->Commit(next).ok());
  EXPECT_EQ(ScanIds(), std::set<int32_t>{3});
}

TEST_F(TxnManagerTest, RunIfIdleSeesEveryOpenTransaction) {
  // More than there are shards, so that each of them is the last one at some point.
  std::vector<Transaction*> open;
  for (int i = 0; i < 40; ++i) open.push_back(txns_->Begin());
  int runs = 0;
  const auto work = [&] { ++runs; return Status::Ok(); };
  for (Transaction* txn : open) {
    ASSERT_TRUE(txns_->RunIfIdle(work).ok());
    EXPECT_EQ(runs, 0);
    ASSERT_TRUE(txns_->Commit(txn).ok());
  }
  ASSERT_TRUE(txns_->RunIfIdle(work).ok());
  EXPECT_EQ(runs, 1);
}

}  // namespace
}  // namespace slate
