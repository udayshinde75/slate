// Locks actually taken by the heap, and the isolation levels they implement.
#include <gtest/gtest.h>

#include "catalog/catalog.h"
#include "concurrency/transaction_manager.h"
#include "concurrency/txn_lock_adapter.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <thread>

namespace slate {
namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

class IsolationTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_iso_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    auto disk = DiskManager::Open(dir_ / "i.slate");
    ASSERT_TRUE(disk.ok());
    disk_ = std::move(disk).value();
    BufferPoolOptions bopts;
    bopts.pool_bytes = 64 * kPageSize;
    auto pool = BufferPoolManager::Create(disk_.get(), bopts);
    ASSERT_TRUE(pool.ok());
    pool_ = std::move(pool).value();
    LogManagerOptions lopts;
    lopts.group_commit_us = 0;
    auto log = LogManager::Open(dir_ / "i.slate.wal", lopts);
    ASSERT_TRUE(log.ok());
    log_ = std::move(log).value();
    pool_->set_log(log_.get());
    auto catalog = Catalog::Open(pool_.get(), disk_.get());
    ASSERT_TRUE(catalog.ok());
    catalog_ = std::move(catalog).value();
    schema_ = std::make_unique<Schema>(
        Schema::Create({Column::Fixed("id", TypeId::kInteger),
                        Column::Varchar("payload", 0)}).value());
    auto table = catalog_->CreateTable("t", *schema_);
    ASSERT_TRUE(table.ok());
    table_oid_ = table.value()->oid;
    catalog_->GetTable("t")->heap->set_log(log_.get());

    locks_ = std::make_unique<LockManager>(400ms);
    txns_ = std::make_unique<TransactionManager>(locks_.get(), log_.get(), pool_.get());
  }
  void TearDown() override {
    txns_.reset();
    locks_.reset();
    catalog_.reset();
    pool_.reset();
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

  // Binds a transaction to the heap's locking interface.
  struct Bound {
    Transaction* txn;
    std::unique_ptr<TxnLockAdapter> adapter;
  };
  Bound Begin(IsolationLevel level = IsolationLevel::kRepeatableRead) {
    Transaction* txn = txns_->Begin(level);
    auto adapter = std::make_unique<TxnLockAdapter>(locks_.get(), txn, table_oid_);
    txn->context().locks = adapter.get();
    return Bound{txn, std::move(adapter)};
  }

  fs::path dir_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
  std::unique_ptr<LogManager> log_;
  std::unique_ptr<Catalog> catalog_;
  std::unique_ptr<Schema> schema_;
  std::unique_ptr<LockManager> locks_;
  std::unique_ptr<TransactionManager> txns_;
  table_oid_t table_oid_ = kInvalidTableOid;
};

TEST_F(IsolationTest, InsertingTakesTableAndRowLocks) {
  Bound a = Begin();
  auto rid = Heap()->InsertTuple(Row(1, "x"), &a.txn->context());
  ASSERT_TRUE(rid.ok()) << rid.status().ToString();

  EXPECT_EQ(a.txn->table_locks().at(table_oid_), LockMode::kIntentionExclusive)
      << "an insert must take IX on the table";
  ASSERT_EQ(a.txn->row_locks().count(rid.value()), 1u);
  EXPECT_EQ(a.txn->row_locks().at(rid.value()), LockMode::kExclusive);
}

// ===========================================================================
// The point of the whole phase: two writers cannot touch the same row at once.
// ===========================================================================
TEST_F(IsolationTest, ConcurrentWritersToTheSameRowAreSerialised) {
  Bound setup = Begin();
  auto rid = Heap()->InsertTuple(Row(1, "original"), &setup.txn->context());
  ASSERT_TRUE(rid.ok());
  ASSERT_TRUE(txns_->Commit(setup.txn).ok());

  Bound first = Begin();
  ASSERT_TRUE(Heap()->UpdateTuple(rid.value(), Row(1, "first"), &first.txn->context()).ok());

  // A second writer must block while the first holds X on that row.
  std::atomic<bool> second_done{false};
  std::atomic<int> second_code{-1};
  std::thread t([&] {
    Bound second = Begin();
    const Status s =
        Heap()->UpdateTuple(rid.value(), Row(1, "second"), &second.txn->context());
    second_code = static_cast<int>(s.code());
    second_done = true;
    (void)txns_->Abort(second.txn);
  });

  std::this_thread::sleep_for(120ms);
  EXPECT_FALSE(second_done.load()) << "two transactions wrote the same row concurrently";

  ASSERT_TRUE(txns_->Commit(first.txn).ok());
  t.join();
  EXPECT_TRUE(second_done.load());
  EXPECT_EQ(second_code.load(), static_cast<int>(StatusCode::kOk))
      << "the second writer should succeed once the first commits";
}

TEST_F(IsolationTest, ReadersAndWritersConflictOnTheSameRow) {
  Bound setup = Begin();
  auto rid = Heap()->InsertTuple(Row(1, "v"), &setup.txn->context());
  ASSERT_TRUE(rid.ok());
  ASSERT_TRUE(txns_->Commit(setup.txn).ok());

  Bound writer = Begin();
  ASSERT_TRUE(Heap()->UpdateTuple(rid.value(), Row(1, "w"), &writer.txn->context()).ok());

  // A reader must not see a row an uncommitted writer holds X on.
  Bound reader = Begin(IsolationLevel::kRepeatableRead);
  const Status s = Heap()->GetTuple(rid.value(), &reader.txn->context()).status();
  EXPECT_EQ(s.code(), StatusCode::kLockTimeout)
      << "a reader was allowed past an uncommitted writer's exclusive lock";

  ASSERT_TRUE(txns_->Commit(writer.txn).ok());
}

// READ UNCOMMITTED takes no shared locks, so it reads straight through an
// uncommitted writer. That is the level's defining (mis)feature, not a bug.
TEST_F(IsolationTest, ReadUncommittedTakesNoSharedLocks) {
  Bound setup = Begin();
  auto rid = Heap()->InsertTuple(Row(1, "committed"), &setup.txn->context());
  ASSERT_TRUE(rid.ok());
  ASSERT_TRUE(txns_->Commit(setup.txn).ok());

  Bound writer = Begin();
  ASSERT_TRUE(Heap()->UpdateTuple(rid.value(), Row(1, "dirty"), &writer.txn->context()).ok());

  Bound dirty_reader = Begin(IsolationLevel::kReadUncommitted);
  auto got = Heap()->GetTuple(rid.value(), &dirty_reader.txn->context());
  ASSERT_TRUE(got.ok()) << "READ UNCOMMITTED should not block";
  EXPECT_EQ(got.value().GetValue(*schema_, 1).value().AsString(), "dirty")
      << "READ UNCOMMITTED is defined by seeing exactly this";
  EXPECT_TRUE(dirty_reader.txn->row_locks().empty()) << "no shared locks should be held";

  ASSERT_TRUE(txns_->Commit(writer.txn).ok());
}

// READ COMMITTED releases its shared lock as soon as the read returns, which is
// precisely what makes reads non-repeatable.
TEST_F(IsolationTest, ReadCommittedReleasesSharedLocksImmediately) {
  Bound setup = Begin();
  auto rid = Heap()->InsertTuple(Row(1, "v"), &setup.txn->context());
  ASSERT_TRUE(rid.ok());
  ASSERT_TRUE(txns_->Commit(setup.txn).ok());

  Bound reader = Begin(IsolationLevel::kReadCommitted);
  ASSERT_TRUE(Heap()->GetTuple(rid.value(), &reader.txn->context()).ok());
  EXPECT_TRUE(reader.txn->row_locks().empty())
      << "READ COMMITTED must not still hold the row lock after the read";

  // With the lock released, a writer can proceed immediately.
  Bound writer = Begin();
  EXPECT_TRUE(Heap()->UpdateTuple(rid.value(), Row(1, "w"), &writer.txn->context()).ok())
      << "a reader at READ COMMITTED blocked a writer";
  ASSERT_TRUE(txns_->Commit(writer.txn).ok());
  ASSERT_TRUE(txns_->Commit(reader.txn).ok());
}

// REPEATABLE READ holds its shared lock, so the value cannot change underneath.
TEST_F(IsolationTest, RepeatableReadHoldsSharedLocksToCommit) {
  Bound setup = Begin();
  auto rid = Heap()->InsertTuple(Row(1, "v"), &setup.txn->context());
  ASSERT_TRUE(rid.ok());
  ASSERT_TRUE(txns_->Commit(setup.txn).ok());

  Bound reader = Begin(IsolationLevel::kRepeatableRead);
  ASSERT_TRUE(Heap()->GetTuple(rid.value(), &reader.txn->context()).ok());
  ASSERT_EQ(reader.txn->row_locks().count(rid.value()), 1u)
      << "REPEATABLE READ must retain the shared lock";

  Bound writer = Begin();
  const Status s = Heap()->UpdateTuple(rid.value(), Row(1, "w"), &writer.txn->context());
  EXPECT_EQ(s.code(), StatusCode::kLockTimeout)
      << "a writer modified a row a REPEATABLE READ transaction still holds";

  ASSERT_TRUE(txns_->Commit(reader.txn).ok());
}

TEST_F(IsolationTest, LocksAreReleasedOnCommitSoOthersProceed) {
  Bound setup = Begin();
  auto rid = Heap()->InsertTuple(Row(1, "v"), &setup.txn->context());
  ASSERT_TRUE(rid.ok());
  ASSERT_TRUE(txns_->Commit(setup.txn).ok());

  Bound holder = Begin();
  ASSERT_TRUE(Heap()->UpdateTuple(rid.value(), Row(1, "a"), &holder.txn->context()).ok());
  ASSERT_TRUE(txns_->Commit(holder.txn).ok());

  Bound next = Begin();
  EXPECT_TRUE(Heap()->UpdateTuple(rid.value(), Row(1, "b"), &next.txn->context()).ok())
      << "commit did not release the row lock";
  ASSERT_TRUE(txns_->Commit(next.txn).ok());
}

// Many transactions racing on one row: each update must land intact, and the
// final value must be one of them rather than a mixture.
TEST_F(IsolationTest, ConcurrentUpdatesNeverInterleave) {
  Bound setup = Begin();
  auto rid = Heap()->InsertTuple(Row(0, "start"), &setup.txn->context());
  ASSERT_TRUE(rid.ok());
  ASSERT_TRUE(txns_->Commit(setup.txn).ok());

  constexpr int kThreads = 6;
  std::atomic<int> succeeded{0};
  std::vector<std::thread> threads;
  for (int i = 0; i < kThreads; ++i) {
    threads.emplace_back([&, i] {
      Transaction* txn = txns_->Begin();
      TxnLockAdapter adapter(locks_.get(), txn, table_oid_);
      txn->context().locks = &adapter;
      const std::string payload(60, static_cast<char>('a' + i));
      if (Heap()->UpdateTuple(rid.value(), Row(i, payload), &txn->context()).ok()) {
        ++succeeded;
        (void)txns_->Commit(txn);
      } else {
        (void)txns_->Abort(txn);
      }
    });
  }
  for (auto& t : threads) t.join();
  EXPECT_GT(succeeded.load(), 0);

  auto final_row = Heap()->GetTuple(rid.value());
  ASSERT_TRUE(final_row.ok());
  const std::string payload{final_row.value().GetValue(*schema_, 1).value().AsString()};
  ASSERT_EQ(payload.size(), 60u) << "the surviving row is a mixture of two writers";
  EXPECT_EQ(payload, std::string(60, payload[0])) << "row contents were interleaved";
}

// ===========================================================================
// Scans must lock too.
//
// Before this, TableIterator took no locks at all: a full scan read every row
// with no table lock and no row lock, which is a dirty read at EVERY isolation
// level including SERIALIZABLE. The point-access tests above all passed
// throughout, because they exercise GetTuple -- and nearly every other test in
// this project reads through a scan, so the unlocked path was simultaneously
// the most used and the least verified.
// ===========================================================================
TEST_F(IsolationTest, ScanConflictsWithAnUncommittedWriter) {
  Bound writer = Begin();
  const std::string payload = "uncommitted";
  ASSERT_TRUE(Heap()->InsertTuple(Row(1, payload), &writer.txn->context()).ok());
  // The writer now holds IX on the table and X on the row, and has NOT committed.

  Bound scanner = Begin();
  // S on the table conflicts with the writer's IX, so the scan must not proceed.
  auto it = Heap()->Begin(&scanner.txn->context());
  EXPECT_FALSE(it.status().ok())
      << "a scan read through an uncommitted writer's intention lock";
  EXPECT_TRUE(it == Heap()->End()) << "a scan that failed to lock must yield nothing";

  ASSERT_TRUE(txns_->Commit(writer.txn).ok());
  ASSERT_TRUE(txns_->Abort(scanner.txn).ok());
}

TEST_F(IsolationTest, ScanProceedsOnceTheWriterCommits) {
  Bound writer = Begin();
  for (int i = 0; i < 5; ++i) {
    const std::string payload = "row-" + std::to_string(i);
    ASSERT_TRUE(Heap()->InsertTuple(Row(i, payload), &writer.txn->context()).ok());
  }
  ASSERT_TRUE(txns_->Commit(writer.txn).ok());

  Bound scanner = Begin();
  int seen = 0;
  for (auto it = Heap()->Begin(&scanner.txn->context()); it != Heap()->End(); ++it) {
    ASSERT_TRUE(it.status().ok()) << it.status().ToString();
    ++seen;
  }
  EXPECT_EQ(seen, 5);
  ASSERT_TRUE(txns_->Commit(scanner.txn).ok());
}

// An unlocked scan -- what the catalog bootstrap uses -- must still work.
TEST_F(IsolationTest, ScanWithoutATransactionStillWorks) {
  Bound writer = Begin();
  const std::string payload = "x";
  ASSERT_TRUE(Heap()->InsertTuple(Row(1, payload), &writer.txn->context()).ok());
  ASSERT_TRUE(txns_->Commit(writer.txn).ok());

  int seen = 0;
  for (auto it = Heap()->Begin(); it != Heap()->End(); ++it) ++seen;
  EXPECT_EQ(seen, 1);
}

}  // namespace
}  // namespace slate
