// End-to-end: insert real rows through the heap, lose them to a crash, and get
// them back with analysis + redo.
//
// Everything before this verified recovery against SYNTHETIC logs applied to
// real pages. That catches real bugs -- it caught two -- but it cannot show that
// the heap logs what recovery expects to read. This closes that loop.
#include <gtest/gtest.h>

#include "catalog/catalog.h"
#include "recovery/recovery_manager.h"

#include <filesystem>
#include <set>
#include <string>
#include <vector>

// These tests simulate a crash by abandoning objects without running
// destructors -- which is exactly what a crash does, and exactly what
// LeakSanitizer is built to report. The leak is the mechanism, not a defect, so
// it is declared here rather than worked around.
extern "C" const char* __lsan_default_options() { return "detect_leaks=0"; }

namespace slate {
namespace {

namespace fs = std::filesystem;

class RecoveryE2ETest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_e2e_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    db_ = dir_ / "e.slate";
    wal_ = dir_ / "e.slate.wal";
    schema_ = std::make_unique<Schema>(
        Schema::Create({Column::Fixed("id", TypeId::kInteger),
                        Column::Varchar("payload", 0)}).value());
  }
  void TearDown() override {
    Close();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  void Open() {
    auto disk = DiskManager::Open(db_);
    ASSERT_TRUE(disk.ok()) << disk.status().ToString();
    disk_ = std::move(disk).value();

    BufferPoolOptions bopts;
    bopts.pool_bytes = 64 * kPageSize;
    bopts.num_shards = 1;
    auto pool = BufferPoolManager::Create(disk_.get(), bopts);
    ASSERT_TRUE(pool.ok());
    pool_ = std::move(pool).value();

    LogManagerOptions lopts;
    lopts.group_commit_us = 0;
    auto log = LogManager::Open(wal_, lopts);
    ASSERT_TRUE(log.ok()) << log.status().ToString();
    log_ = std::move(log).value();
    pool_->set_log(log_.get());

    auto catalog = Catalog::Open(pool_.get(), disk_.get());
    ASSERT_TRUE(catalog.ok()) << catalog.status().ToString();
    catalog_ = std::move(catalog).value();
  }

  // Destroy in dependency order: the pool flushes on destruction and consults
  // the log while doing so.
  void Close() {
    catalog_.reset();
    pool_.reset();
    log_.reset();
    disk_.reset();
  }

  // Abandons everything WITHOUT flushing the buffer pool -- the in-memory pages
  // are simply dropped, exactly as a crash would drop them. The log is flushed
  // because a real commit would have forced it.
  void CrashWithoutFlushingPages() {
    ASSERT_TRUE(log_->FlushAll().ok());
    catalog_.release();   // deliberately leak: no destructor, no flush
    pool_.release();
    log_.release();
    disk_.release();
    // The leaked handle still has the file locked, as a dead process would not.
    // Go on with a copy of what is on disk.
    const fs::path crashed = db_, crashed_wal = wal_;
    db_ += "-after";
    wal_ = db_;
    wal_ += ".wal";
    fs::copy_file(crashed, db_);
    fs::copy_file(crashed_wal, wal_);
  }

  Tuple Row(int32_t id, const std::string& payload) {
    const std::vector<Value> v = {Value::Integer(id), Value::Varchar(payload)};
    return Tuple::Build(*schema_, v).value();
  }

  std::set<int32_t> ScanIds(const char* table_name) {
    TableInfo* info = catalog_->GetTable(table_name);
    EXPECT_NE(info, nullptr);
    std::set<int32_t> ids;
    for (auto it = info->heap->Begin(); it != info->heap->End(); ++it) {
      EXPECT_TRUE(it.status().ok()) << it.status().ToString();
      auto id = it.tuple().GetValue(info->schema, 0);
      if (id.ok()) ids.insert(id.value().AsInteger());
    }
    return ids;
  }

  fs::path dir_, db_, wal_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
  std::unique_ptr<LogManager> log_;
  std::unique_ptr<Catalog> catalog_;
  std::unique_ptr<Schema> schema_;
};

// ===========================================================================
// The whole point of phases 6 and 7: rows that never reached disk come back.
// ===========================================================================
TEST_F(RecoveryE2ETest, RedoRecoversRowsThatNeverReachedDisk) {
  constexpr int kRows = 300;

  Open();
  // The table itself must be durable, or there is nothing to recover into.
  ASSERT_TRUE(catalog_->CreateTable("t", *schema_).ok());
  ASSERT_TRUE(catalog_->Checkpoint().ok());

  TxnContext txn{/*txn_id=*/1, kInvalidLsn};
  TableInfo* info = catalog_->GetTable("t");
  info->heap->set_log(log_.get());

  for (int i = 0; i < kRows; ++i) {
    const std::string payload = "row-" + std::to_string(i);
    ASSERT_TRUE(info->heap->InsertTuple(Row(i, payload), &txn).ok()) << "row " << i;
  }
  ASSERT_EQ(ScanIds("t").size(), static_cast<size_t>(kRows));

  // Crash: the log is durable, the data pages are not.
  CrashWithoutFlushingPages();

  // Reopen. Without recovery the rows are gone, because they only ever existed
  // in a buffer pool that no longer exists.
  Open();
  const size_t before_recovery = ScanIds("t").size();
  EXPECT_LT(before_recovery, static_cast<size_t>(kRows))
      << "the test did not actually lose anything, so it proves nothing";

  RecoveryManager recovery(log_.get(), pool_.get(), disk_.get());
  auto analysis = recovery.Analyze();
  ASSERT_TRUE(analysis.ok()) << analysis.status().ToString();
  EXPECT_GT(analysis.value().dirty_pages.size(), 0u);

  auto redo = recovery.Redo(analysis.value());
  ASSERT_TRUE(redo.ok()) << redo.status().ToString();
  EXPECT_GT(redo.value().records_applied, 0u) << redo.value().ToString();

  // Every row is back, and the values are right -- not merely the count.
  const std::set<int32_t> recovered = ScanIds("t");
  EXPECT_EQ(recovered.size(), static_cast<size_t>(kRows))
      << "recovered " << recovered.size() << " of " << kRows << "; "
      << redo.value().ToString();
  for (int i = 0; i < kRows; ++i) {
    EXPECT_EQ(recovered.count(i), 1u) << "row " << i << " was not recovered";
  }
}

// Recovery interrupted and restarted must converge on the same state.
TEST_F(RecoveryE2ETest, RecoveryIsRepeatable) {
  Open();
  ASSERT_TRUE(catalog_->CreateTable("t", *schema_).ok());
  ASSERT_TRUE(catalog_->Checkpoint().ok());

  TxnContext txn{1, kInvalidLsn};
  TableInfo* info = catalog_->GetTable("t");
  info->heap->set_log(log_.get());
  for (int i = 0; i < 120; ++i) {
    const std::string payload = "v" + std::to_string(i);
    ASSERT_TRUE(info->heap->InsertTuple(Row(i, payload), &txn).ok());
  }
  CrashWithoutFlushingPages();

  Open();
  RecoveryManager recovery(log_.get(), pool_.get(), disk_.get());
  auto analysis = recovery.Analyze();
  ASSERT_TRUE(analysis.ok());

  ASSERT_TRUE(recovery.Redo(analysis.value()).ok());
  const std::set<int32_t> after_first = ScanIds("t");

  // Run it again, as a crash during recovery would force.
  auto second = recovery.Redo(analysis.value());
  ASSERT_TRUE(second.ok());
  EXPECT_EQ(second.value().records_applied, 0u)
      << "the second pass redid work: " << second.value().ToString();
  EXPECT_EQ(ScanIds("t"), after_first) << "recovery is not convergent";
}

// A clean shutdown leaves nothing for redo to do.
TEST_F(RecoveryE2ETest, CleanShutdownNeedsNoRedo) {
  Open();
  ASSERT_TRUE(catalog_->CreateTable("t", *schema_).ok());
  TxnContext txn{1, kInvalidLsn};
  TableInfo* info = catalog_->GetTable("t");
  info->heap->set_log(log_.get());
  for (int i = 0; i < 50; ++i) {
    const std::string payload = "x" + std::to_string(i);
    ASSERT_TRUE(info->heap->InsertTuple(Row(i, payload), &txn).ok());
  }
  ASSERT_TRUE(pool_->FlushAll().ok());
  ASSERT_TRUE(catalog_->Checkpoint().ok());
  Close();

  Open();
  EXPECT_EQ(ScanIds("t").size(), 50u) << "a clean shutdown lost rows";

  RecoveryManager recovery(log_.get(), pool_.get(), disk_.get());
  auto analysis = recovery.Analyze();
  ASSERT_TRUE(analysis.ok());
  auto redo = recovery.Redo(analysis.value());
  ASSERT_TRUE(redo.ok());
  EXPECT_EQ(redo.value().records_applied, 0u)
      << "everything was already on disk, yet redo re-applied it: " << redo.value().ToString();
}

}  // namespace
}  // namespace slate
