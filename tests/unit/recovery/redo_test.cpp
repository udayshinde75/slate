#include <gtest/gtest.h>

#include "recovery/recovery_manager.h"
#include "storage/page/slotted_page.h"

#include <filesystem>
#include <string>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

std::vector<std::byte> Bytes(std::string_view s) {
  return {reinterpret_cast<const std::byte*>(s.data()),
          reinterpret_cast<const std::byte*>(s.data()) + s.size()};
}
std::string ToStr(std::span<const std::byte> b) {
  return {reinterpret_cast<const char*>(b.data()), b.size()};
}

class RedoTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_redo_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);

    auto disk = DiskManager::Open(dir_ / "r.slate");
    ASSERT_TRUE(disk.ok());
    disk_ = std::move(disk).value();

    BufferPoolOptions bopts;
    bopts.pool_bytes = 32 * kPageSize;
    bopts.num_shards = 1;
    auto pool = BufferPoolManager::Create(disk_.get(), bopts);
    ASSERT_TRUE(pool.ok());
    pool_ = std::move(pool).value();

    LogManagerOptions lopts;
    lopts.group_commit_us = 0;
    auto log = LogManager::Open(dir_ / "r.wal", lopts);
    ASSERT_TRUE(log.ok());
    log_ = std::move(log).value();
    pool_->set_log(log_.get());
  }
  void TearDown() override {
    // Destruction order matters: ~BufferPoolManager flushes, and flushing
    // consults the log to honour the write-ahead rule. Destroying the log first
    // leaves the pool holding a dangling pointer -- a use-after-free that
    // presents as a segfault in TearDown, i.e. attributed to whichever test ran
    // last rather than to the real cause.
    pool_.reset();
    log_.reset();
    disk_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  // Allocates a heap page and leaves it empty on disk.
  page_id_t NewHeapPage() {
    auto guard = pool_->NewPage(PageType::kHeap);
    EXPECT_TRUE(guard.ok());
    const page_id_t id = guard.value().page_id();
    SlottedPage::Initialize(guard.value().mutable_data(), id);
    guard.value().Drop();
    EXPECT_TRUE(pool_->FlushAll().ok());
    return id;
  }

  lsn_t LogInsert(txn_id_t txn, lsn_t prev, page_id_t page, slot_id_t slot,
                  std::string_view payload) {
    LogRecord record = LogRecord::Insert(txn, prev, RID{page, slot}, Bytes(payload));
    auto lsn = log_->Append(record);
    EXPECT_TRUE(lsn.ok());
    return lsn.ok() ? lsn.value() : kInvalidLsn;
  }

  AnalysisResult Analyze() {
    EXPECT_TRUE(log_->FlushAll().ok());
    RecoveryManager recovery(log_.get(), pool_.get(), disk_.get());
    auto r = recovery.Analyze();
    EXPECT_TRUE(r.ok()) << r.status().ToString();
    return r.ok() ? std::move(r).value() : AnalysisResult{};
  }
  RedoStats Redo(const AnalysisResult& analysis) {
    RecoveryManager recovery(log_.get(), pool_.get(), disk_.get());
    auto s = recovery.Redo(analysis);
    EXPECT_TRUE(s.ok()) << s.status().ToString();
    return s.ok() ? std::move(s).value() : RedoStats{};
  }
  std::string ReadSlot(page_id_t page, slot_id_t slot) {
    auto guard = pool_->FetchPageRead(page);
    EXPECT_TRUE(guard.ok());
    ConstSlottedPage p{guard.value().data()};
    auto payload = p.Get(slot);
    return payload.ok() ? ToStr(payload.value()) : std::string{"<absent>"};
  }

  fs::path dir_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
  std::unique_ptr<LogManager> log_;
};

TEST_F(RedoTest, ReplaysChangesOntoAPageThatLostThem) {
  const page_id_t page = NewHeapPage();
  LogRecord begin = LogRecord::Begin(1);
  ASSERT_TRUE(log_->Append(begin).ok());
  lsn_t prev = begin.lsn;
  prev = LogInsert(1, prev, page, 0, "alpha");
  prev = LogInsert(1, prev, page, 1, "bravo");
  LogInsert(1, prev, page, 2, "charlie");

  // The page on disk is still empty: the changes were logged but never applied.
  EXPECT_EQ(ReadSlot(page, 0), "<absent>");

  const AnalysisResult analysis = Analyze();
  ASSERT_EQ(analysis.dirty_pages.count(page), 1u);
  const RedoStats stats = Redo(analysis);

  EXPECT_EQ(stats.records_applied, 3u) << stats.ToString();
  EXPECT_EQ(ReadSlot(page, 0), "alpha");
  EXPECT_EQ(ReadSlot(page, 1), "bravo");
  EXPECT_EQ(ReadSlot(page, 2), "charlie");
}

// ===========================================================================
// The property that makes crashing DURING recovery survivable: redo applied
// twice must equal redo applied once. The page LSN is what delivers it.
// ===========================================================================
TEST_F(RedoTest, RedoIsIdempotent) {
  const page_id_t page = NewHeapPage();
  lsn_t prev = kInvalidLsn;
  for (int i = 0; i < 20; ++i) {
    prev = LogInsert(1, prev, page, static_cast<slot_id_t>(i),
                     "row-" + std::to_string(i));
  }

  const AnalysisResult analysis = Analyze();
  const RedoStats first = Redo(analysis);
  EXPECT_EQ(first.records_applied, 20u) << first.ToString();

  std::vector<std::string> after_first;
  for (int i = 0; i < 20; ++i) after_first.push_back(ReadSlot(page, static_cast<slot_id_t>(i)));

  // Second pass: every record must now be recognised as already applied.
  const RedoStats second = Redo(analysis);
  EXPECT_EQ(second.records_applied, 0u)
      << "redo re-applied work it had already done: " << second.ToString();
  EXPECT_EQ(second.skipped_page_lsn, 20u)
      << "the page-LSN check did not fire: " << second.ToString();

  for (int i = 0; i < 20; ++i) {
    EXPECT_EQ(ReadSlot(page, static_cast<slot_id_t>(i)), after_first[i])
        << "slot " << i << " changed on the second redo pass";
  }
}

// A page whose changes all reached disk before the crash is not in the dirty
// page table, and redo must not touch it at all.
TEST_F(RedoTest, SkipsPagesThatWereAlreadyClean) {
  const page_id_t page = NewHeapPage();
  LogInsert(1, kInvalidLsn, page, 0, "logged");

  AnalysisResult analysis = Analyze();
  analysis.dirty_pages.clear();  // as if the page had been flushed pre-crash
  const RedoStats stats = Redo(analysis);

  EXPECT_EQ(stats.records_applied, 0u);
  EXPECT_EQ(stats.skipped_not_dirty, 1u) << stats.ToString();
  EXPECT_EQ(ReadSlot(page, 0), "<absent>") << "redo modified a page it should have skipped";
}

// recLSN is the earliest change still missing. Anything before it is on disk.
TEST_F(RedoTest, SkipsChangesOlderThanRecLsn) {
  const page_id_t page = NewHeapPage();
  const lsn_t early = LogInsert(1, kInvalidLsn, page, 0, "early");
  const lsn_t late = LogInsert(1, early, page, 1, "late");

  AnalysisResult analysis = Analyze();
  analysis.dirty_pages[page] = late;  // pretend `early` had reached disk
  const RedoStats stats = Redo(analysis);

  EXPECT_EQ(stats.skipped_rec_lsn, 1u) << stats.ToString();
  EXPECT_EQ(stats.records_applied, 1u);
  EXPECT_EQ(ReadSlot(page, 1), "late");
}

TEST_F(RedoTest, RedoingADeleteTombstonesTheSlot) {
  const page_id_t page = NewHeapPage();
  lsn_t prev = LogInsert(1, kInvalidLsn, page, 0, "doomed");
  LogRecord del = LogRecord::Delete(1, prev, RID{page, 0}, Bytes("doomed"));
  ASSERT_TRUE(log_->Append(del).ok());

  const AnalysisResult analysis = Analyze();
  const RedoStats stats = Redo(analysis);
  EXPECT_EQ(stats.records_applied, 2u) << stats.ToString();
  EXPECT_EQ(ReadSlot(page, 0), "<absent>");

  auto guard = pool_->FetchPageRead(page);
  ASSERT_TRUE(guard.ok());
  ConstSlottedPage p{guard.value().data()};
  EXPECT_EQ(p.State(0), SlotState::kTombstone) << "the slot must be reserved, not reusable";
}

// Redo repeats history for LOSERS too. Undo can only reverse a change it can
// see, so the page must first be restored to its exact state at the crash.
TEST_F(RedoTest, RepeatsHistoryForUncommittedTransactions) {
  const page_id_t page = NewHeapPage();
  LogInsert(99, kInvalidLsn, page, 0, "never-committed");

  const AnalysisResult analysis = Analyze();
  ASSERT_EQ(analysis.losers.size(), 1u);
  EXPECT_EQ(analysis.losers[0], 99u);

  const RedoStats stats = Redo(analysis);
  EXPECT_EQ(stats.records_applied, 1u);
  EXPECT_EQ(ReadSlot(page, 0), "never-committed")
      << "redo must reinstate loser changes so that undo has something to reverse";
}

TEST_F(RedoTest, NothingDirtyMeansNothingToDo) {
  AnalysisResult empty;
  const RedoStats stats = Redo(empty);
  EXPECT_EQ(stats.records_examined, 0u);
  EXPECT_EQ(stats.records_applied, 0u);
}

// Redo repeats history for ALLOCATION as well as content: a page the log names
// but which the crash removed from the high-water mark is made addressable
// again rather than skipped. Skipping would silently drop every row on every
// page allocated since the last checkpoint.
TEST_F(RedoTest, ExtendsTheHighWaterMarkToReachLoggedPages) {
  const page_id_t beyond_mark = 9999;
  LogInsert(1, kInvalidLsn, beyond_mark, 0, "orphan");

  const AnalysisResult analysis = Analyze();
  const RedoStats stats = Redo(analysis);
  EXPECT_EQ(stats.records_applied, 1u) << stats.ToString();
  EXPECT_GT(disk_->page_count(), beyond_mark);
  EXPECT_EQ(ReadSlot(beyond_mark, 0), "orphan");
}

}  // namespace
}  // namespace slate
