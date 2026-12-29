// Undo: roll back losers, writing compensation log records.
#include <gtest/gtest.h>

#include "catalog/catalog.h"
#include "recovery/recovery_manager.h"

#include <filesystem>
#include <set>
#include <string>

namespace slate {
namespace {

namespace fs = std::filesystem;

class UndoTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_undo_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    db_ = dir_ / "u.slate";
    wal_ = dir_ / "u.slate.wal";
    schema_ = std::make_unique<Schema>(
        Schema::Create({Column::Fixed("id", TypeId::kInteger),
                        Column::Varchar("payload", 0)}).value());
    Open();
    ASSERT_TRUE(catalog_->CreateTable("t", *schema_).ok());
    ASSERT_TRUE(catalog_->Checkpoint().ok());
    ASSERT_TRUE(pool_->FlushAll().ok());
    catalog_->GetTable("t")->heap->set_log(log_.get());
  }
  void TearDown() override {
    catalog_.reset();
    pool_.reset();   // flushes, and flushing consults the log
    log_.reset();
    disk_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }
  void Open() {
    auto disk = DiskManager::Open(db_);
    ASSERT_TRUE(disk.ok());
    disk_ = std::move(disk).value();
    BufferPoolOptions bopts;
    bopts.pool_bytes = 64 * kPageSize;
    auto pool = BufferPoolManager::Create(disk_.get(), bopts);
    ASSERT_TRUE(pool.ok());
    pool_ = std::move(pool).value();
    LogManagerOptions lopts;
    lopts.group_commit_us = 0;
    auto log = LogManager::Open(wal_, lopts);
    ASSERT_TRUE(log.ok());
    log_ = std::move(log).value();
    pool_->set_log(log_.get());
    auto catalog = Catalog::Open(pool_.get(), disk_.get());
    ASSERT_TRUE(catalog.ok());
    catalog_ = std::move(catalog).value();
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
  AnalysisResult Analyze() {
    EXPECT_TRUE(log_->FlushAll().ok());
    RecoveryManager r(log_.get(), pool_.get(), disk_.get());
    auto a = r.Analyze();
    EXPECT_TRUE(a.ok()) << a.status().ToString();
    return a.ok() ? std::move(a).value() : AnalysisResult{};
  }
  UndoStats DoUndo(const AnalysisResult& a) {
    RecoveryManager r(log_.get(), pool_.get(), disk_.get());
    auto u = r.Undo(a);
    EXPECT_TRUE(u.ok()) << u.status().ToString();
    return u.ok() ? std::move(u).value() : UndoStats{};
  }

  fs::path dir_, db_, wal_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
  std::unique_ptr<LogManager> log_;
  std::unique_ptr<Catalog> catalog_;
  std::unique_ptr<Schema> schema_;
};

// ===========================================================================
// Atomicity: a transaction that never committed must leave no trace.
// ===========================================================================
TEST_F(UndoTest, RollsBackAnUncommittedTransaction) {
  TxnContext txn{7, kInvalidLsn};
  LogRecord begin = LogRecord::Begin(7);
  ASSERT_TRUE(log_->Append(begin).ok());
  txn.prev_lsn = begin.lsn;

  for (int i = 0; i < 25; ++i) {
    const std::string payload = "doomed-" + std::to_string(i);
    ASSERT_TRUE(Heap()->InsertTuple(Row(i, payload), &txn).ok());
  }
  ASSERT_EQ(ScanIds().size(), 25u);

  const AnalysisResult analysis = Analyze();
  ASSERT_EQ(analysis.losers.size(), 1u);
  EXPECT_EQ(analysis.losers[0], 7u);

  const UndoStats stats = DoUndo(analysis);
  EXPECT_EQ(stats.records_undone, 25u) << stats.ToString();
  EXPECT_EQ(stats.clrs_written, 25u);
  EXPECT_EQ(stats.transactions_ended, 1u);
  EXPECT_TRUE(ScanIds().empty()) << "an uncommitted transaction left rows behind";
}

// Committed work must survive undo untouched.
TEST_F(UndoTest, LeavesCommittedWorkAlone) {
  TxnContext winner{1, kInvalidLsn};
  LogRecord begin_w = LogRecord::Begin(1);
  ASSERT_TRUE(log_->Append(begin_w).ok());
  winner.prev_lsn = begin_w.lsn;
  for (int i = 0; i < 10; ++i) {
    const std::string payload = "kept-" + std::to_string(i);
    ASSERT_TRUE(Heap()->InsertTuple(Row(i, payload), &winner).ok());
  }
  LogRecord commit = LogRecord::Commit(1, winner.prev_lsn);
  ASSERT_TRUE(log_->Append(commit).ok());

  TxnContext loser{2, kInvalidLsn};
  LogRecord begin_l = LogRecord::Begin(2);
  ASSERT_TRUE(log_->Append(begin_l).ok());
  loser.prev_lsn = begin_l.lsn;
  for (int i = 100; i < 115; ++i) {
    const std::string payload = "lost-" + std::to_string(i);
    ASSERT_TRUE(Heap()->InsertTuple(Row(i, payload), &loser).ok());
  }

  const AnalysisResult analysis = Analyze();
  ASSERT_EQ(analysis.losers.size(), 1u);
  EXPECT_EQ(analysis.losers[0], 2u);

  DoUndo(analysis);
  const std::set<int32_t> remaining = ScanIds();
  EXPECT_EQ(remaining.size(), 10u) << "undo touched committed rows";
  for (int i = 0; i < 10; ++i) EXPECT_EQ(remaining.count(i), 1u) << "lost committed row " << i;
  for (int i = 100; i < 115; ++i) EXPECT_EQ(remaining.count(i), 0u) << "row " << i << " survived";
}

// ===========================================================================
// The reason CLRs exist: undo interrupted and restarted must not redo work.
// ===========================================================================
TEST_F(UndoTest, UndoIsIdempotentViaClrs) {
  TxnContext txn{9, kInvalidLsn};
  LogRecord begin = LogRecord::Begin(9);
  ASSERT_TRUE(log_->Append(begin).ok());
  txn.prev_lsn = begin.lsn;
  for (int i = 0; i < 12; ++i) {
    const std::string payload = "x" + std::to_string(i);
    ASSERT_TRUE(Heap()->InsertTuple(Row(i, payload), &txn).ok());
  }

  const AnalysisResult first_analysis = Analyze();
  const UndoStats first = DoUndo(first_analysis);
  EXPECT_EQ(first.records_undone, 12u);
  EXPECT_TRUE(ScanIds().empty());

  // Re-analyse: the log now contains the CLRs, so a second rollback must find
  // the work already compensated and do nothing.
  const AnalysisResult second_analysis = Analyze();
  const UndoStats second = DoUndo(second_analysis);
  EXPECT_EQ(second.records_undone, 0u)
      << "undo repeated work the CLRs said was already done: " << second.ToString();
  EXPECT_TRUE(ScanIds().empty()) << "the second rollback pass changed the data";
}

TEST_F(UndoTest, RollsBackDeletesByRestoringTheRow) {
  TxnContext committed{1, kInvalidLsn};
  LogRecord begin_c = LogRecord::Begin(1);
  ASSERT_TRUE(log_->Append(begin_c).ok());
  committed.prev_lsn = begin_c.lsn;
  std::vector<RID> rids;
  for (int i = 0; i < 6; ++i) {
    const std::string payload = "row-" + std::to_string(i);
    auto rid = Heap()->InsertTuple(Row(i, payload), &committed);
    ASSERT_TRUE(rid.ok());
    rids.push_back(rid.value());
  }
  LogRecord commit = LogRecord::Commit(1, committed.prev_lsn);
  ASSERT_TRUE(log_->Append(commit).ok());

  // A second, uncommitted transaction deletes half of them.
  TxnContext vandal{2, kInvalidLsn};
  LogRecord begin_v = LogRecord::Begin(2);
  ASSERT_TRUE(log_->Append(begin_v).ok());
  vandal.prev_lsn = begin_v.lsn;
  for (int i = 0; i < 6; i += 2) {
    ASSERT_TRUE(Heap()->DeleteTuple(rids[i], &vandal).ok());
  }
  ASSERT_EQ(ScanIds().size(), 3u);

  DoUndo(Analyze());
  EXPECT_EQ(ScanIds().size(), 6u) << "undo did not restore the deleted rows";
}

TEST_F(UndoTest, NoLosersMeansNothingToUndo) {
  AnalysisResult empty;
  const UndoStats stats = DoUndo(empty);
  EXPECT_EQ(stats.records_undone, 0u);
  EXPECT_EQ(stats.clrs_written, 0u);
}

// Several losers interleaved: undo processes globally by descending LSN, so all
// chains unwind in one backward pass.
TEST_F(UndoTest, RollsBackSeveralInterleavedTransactions) {
  TxnContext a{10, kInvalidLsn}, b{11, kInvalidLsn};
  LogRecord begin_a = LogRecord::Begin(10);
  ASSERT_TRUE(log_->Append(begin_a).ok());
  a.prev_lsn = begin_a.lsn;
  LogRecord begin_b = LogRecord::Begin(11);
  ASSERT_TRUE(log_->Append(begin_b).ok());
  b.prev_lsn = begin_b.lsn;

  for (int i = 0; i < 10; ++i) {
    const std::string pa = "a" + std::to_string(i);
    const std::string pb = "b" + std::to_string(i);
    ASSERT_TRUE(Heap()->InsertTuple(Row(i, pa), &a).ok());
    ASSERT_TRUE(Heap()->InsertTuple(Row(100 + i, pb), &b).ok());
  }
  ASSERT_EQ(ScanIds().size(), 20u);

  const AnalysisResult analysis = Analyze();
  ASSERT_EQ(analysis.losers.size(), 2u);
  const UndoStats stats = DoUndo(analysis);
  EXPECT_EQ(stats.records_undone, 20u) << stats.ToString();
  EXPECT_EQ(stats.transactions_ended, 2u);
  EXPECT_TRUE(ScanIds().empty());
}

// A transaction's first record is its first change, whatever kind that is. Undo
// must finish it all the same, or every later recovery would start over.
TEST_F(UndoTest, EndsATransactionWhateverItsFirstRecordIs) {
  TxnContext heap_first{7, kInvalidLsn};
  ASSERT_TRUE(Heap()->InsertTuple(Row(1, "doomed"), &heap_first).ok());
  LogRecord index = LogRecord::IndexInsert(8, kInvalidLsn, 9, 9, {}, RID{1, 1});
  ASSERT_TRUE(log_->Append(index).ok());
  LogRecord smo = LogRecord::BTreeSmo(9, kInvalidLsn);
  ASSERT_TRUE(log_->Append(smo).ok());

  const AnalysisResult analysis = Analyze();
  ASSERT_EQ(analysis.losers.size(), 3u);
  RecoveryManager recovery(log_.get(), pool_.get(), disk_.get());
  int index_undone = 0;
  recovery.set_index_undo([&](const LogRecord&) { ++index_undone; return Status::Ok(); });
  auto stats = recovery.Undo(analysis);
  ASSERT_TRUE(stats.ok()) << stats.status().ToString();
  EXPECT_EQ(stats.value().transactions_ended, 3u) << stats.value().ToString();
  EXPECT_EQ(index_undone, 1);
  EXPECT_TRUE(ScanIds().empty());
  EXPECT_TRUE(Analyze().losers.empty());
}

}  // namespace
}  // namespace slate
