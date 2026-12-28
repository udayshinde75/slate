#include "recovery/recovery_manager.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

std::vector<std::byte> Bytes(std::string_view s) {
  return {reinterpret_cast<const std::byte*>(s.data()),
          reinterpret_cast<const std::byte*>(s.data()) + s.size()};
}

// Builds a synthetic log so analysis can be tested against histories that would
// be hard to produce by crashing at exactly the right moment.
class AnalysisTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_an_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    LogManagerOptions o;
    o.group_commit_us = 0;
    auto l = LogManager::Open(dir_ / "a.wal", o);
    ASSERT_TRUE(l.ok()) << l.status().ToString();
    log_ = std::move(l).value();
  }
  void TearDown() override {
    log_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  lsn_t Append(LogRecord record) {
    auto lsn = log_->Append(record);
    EXPECT_TRUE(lsn.ok()) << lsn.status().ToString();
    return lsn.ok() ? lsn.value() : kInvalidLsn;
  }
  lsn_t Begin(txn_id_t t) { return Append(LogRecord::Begin(t)); }
  lsn_t Insert(txn_id_t t, lsn_t prev, page_id_t page, slot_id_t slot = 0) {
    return Append(LogRecord::Insert(t, prev, RID{page, slot}, Bytes("row")));
  }
  lsn_t Commit(txn_id_t t, lsn_t prev) { return Append(LogRecord::Commit(t, prev)); }
  lsn_t Abort(txn_id_t t, lsn_t prev) { return Append(LogRecord::Abort(t, prev)); }
  lsn_t End(txn_id_t t, lsn_t prev) { return Append(LogRecord::TxnEnd(t, prev)); }

  AnalysisResult Analyze() {
    EXPECT_TRUE(log_->FlushAll().ok());
    RecoveryManager recovery(log_.get(), nullptr, nullptr);
    auto result = recovery.Analyze();
    EXPECT_TRUE(result.ok()) << result.status().ToString();
    return result.ok() ? std::move(result).value() : AnalysisResult{};
  }

  static bool IsLoser(const AnalysisResult& r, txn_id_t t) {
    return std::find(r.losers.begin(), r.losers.end(), t) != r.losers.end();
  }

  fs::path dir_;
  std::unique_ptr<LogManager> log_;
};

TEST_F(AnalysisTest, EmptyLogYieldsNothingToDo) {
  const AnalysisResult r = Analyze();
  EXPECT_EQ(r.records_scanned, 0u);
  EXPECT_TRUE(r.txn_table.empty());
  EXPECT_TRUE(r.dirty_pages.empty());
  EXPECT_TRUE(r.losers.empty());
  EXPECT_EQ(r.redo_lsn, kInvalidLsn);
}

// A transaction that committed is a winner: redo must reinstate it, undo must
// leave it alone.
TEST_F(AnalysisTest, CommittedTransactionIsNotALoser) {
  lsn_t prev = Begin(1);
  prev = Insert(1, prev, 10);
  prev = Commit(1, prev);

  const AnalysisResult r = Analyze();
  ASSERT_EQ(r.txn_table.count(1), 1u);
  EXPECT_EQ(r.txn_table.at(1).outcome, TxnOutcome::kCommitted);
  EXPECT_FALSE(IsLoser(r, 1));
  EXPECT_TRUE(r.losers.empty());
}

// No COMMIT record means the transaction was in flight when the power went.
TEST_F(AnalysisTest, UncommittedTransactionIsALoser) {
  lsn_t prev = Begin(2);
  prev = Insert(2, prev, 11);
  Insert(2, prev, 12);

  const AnalysisResult r = Analyze();
  ASSERT_EQ(r.txn_table.count(2), 1u);
  EXPECT_EQ(r.txn_table.at(2).outcome, TxnOutcome::kActive);
  EXPECT_TRUE(IsLoser(r, 2));
}

// An ABORT that was logged but whose undo may not have finished is still a
// loser: the crash could have landed mid-rollback.
TEST_F(AnalysisTest, AbortedTransactionIsStillALoser) {
  lsn_t prev = Begin(3);
  prev = Insert(3, prev, 13);
  Abort(3, prev);

  const AnalysisResult r = Analyze();
  EXPECT_EQ(r.txn_table.at(3).outcome, TxnOutcome::kAborted);
  EXPECT_TRUE(IsLoser(r, 3)) << "an abort may have been interrupted mid-undo";
}

// TXN-END means the transaction is fully resolved; recovery owes it nothing.
TEST_F(AnalysisTest, TxnEndRemovesTheTransactionEntirely) {
  lsn_t prev = Begin(4);
  prev = Insert(4, prev, 14);
  prev = Commit(4, prev);
  End(4, prev);

  const AnalysisResult r = Analyze();
  EXPECT_EQ(r.txn_table.count(4), 0u) << "a completed transaction must leave the table";
  EXPECT_TRUE(r.losers.empty());
}

TEST_F(AnalysisTest, LastLsnTracksTheHeadOfEachChain) {
  lsn_t a1 = Begin(5);
  lsn_t b1 = Begin(6);
  lsn_t a2 = Insert(5, a1, 20);
  lsn_t b2 = Insert(6, b1, 21);
  lsn_t a3 = Insert(5, a2, 22);
  (void)b2;

  const AnalysisResult r = Analyze();
  EXPECT_EQ(r.txn_table.at(5).last_lsn, a3) << "undo starts from the chain head";
  EXPECT_EQ(r.txn_table.at(6).last_lsn, b2);
}

// recLSN must be the FIRST record that dirtied a page. Moving it later would
// make redo skip changes that never reached disk.
TEST_F(AnalysisTest, RecLsnIsTheFirstChangeToEachPage) {
  lsn_t prev = Begin(7);
  const lsn_t first_touch = Insert(7, prev, 100);
  const lsn_t second_touch = Insert(7, first_touch, 100, 1);
  const lsn_t other_page = Insert(7, second_touch, 200);

  const AnalysisResult r = Analyze();
  ASSERT_EQ(r.dirty_pages.count(100), 1u);
  EXPECT_EQ(r.dirty_pages.at(100), first_touch) << "recLSN moved off the earliest change";
  EXPECT_EQ(r.dirty_pages.at(200), other_page);
}

TEST_F(AnalysisTest, RedoStartsAtTheEarliestDirtyPage) {
  lsn_t prev = Begin(8);
  const lsn_t earliest = Insert(8, prev, 300);
  prev = Insert(8, earliest, 301);
  prev = Insert(8, prev, 302);

  const AnalysisResult r = Analyze();
  EXPECT_EQ(r.redo_lsn, earliest)
      << "redo must begin at min(recLSN), or it would skip unwritten changes";
  EXPECT_EQ(r.dirty_pages.size(), 3u);
}

// Records with no page -- BEGIN, COMMIT -- must never enter the dirty page
// table, or redo would start earlier than necessary and waste the whole point
// of tracking recLSN.
TEST_F(AnalysisTest, NonPageRecordsDoNotDirtyAnything) {
  lsn_t prev = Begin(9);
  prev = Commit(9, prev);
  const AnalysisResult r = Analyze();
  EXPECT_TRUE(r.dirty_pages.empty());
  EXPECT_EQ(r.redo_lsn, kInvalidLsn);
}

// The realistic case: several transactions interleaved, some committed, some
// not, one fully ended.
TEST_F(AnalysisTest, InterleavedHistoryIsClassifiedCorrectly) {
  lsn_t w = Begin(10);   // winner
  lsn_t l = Begin(11);   // loser
  lsn_t e = Begin(12);   // ends cleanly

  w = Insert(10, w, 50);
  l = Insert(11, l, 51);
  e = Insert(12, e, 52);
  w = Insert(10, w, 53);
  l = Insert(11, l, 50, 1);   // touches a page the winner already dirtied

  e = Commit(12, e);
  End(12, e);
  Commit(10, w);
  // txn 11 never commits

  const AnalysisResult r = Analyze();
  EXPECT_EQ(r.txn_table.count(12), 0u) << "the ended transaction should be gone";
  EXPECT_EQ(r.txn_table.at(10).outcome, TxnOutcome::kCommitted);
  EXPECT_EQ(r.txn_table.at(11).outcome, TxnOutcome::kActive);

  ASSERT_EQ(r.losers.size(), 1u);
  EXPECT_EQ(r.losers[0], 11u);

  // Page 50 was first dirtied by the winner, so its recLSN belongs to that
  // record even though a loser touched it later.
  EXPECT_EQ(r.dirty_pages.size(), 4u);
  EXPECT_LT(r.dirty_pages.at(50), r.dirty_pages.at(53));
}

// Analysis must be idempotent: running it twice on the same log yields the same
// answer. Recovery gets re-run whenever a crash interrupts recovery.
TEST_F(AnalysisTest, AnalysisIsIdempotent) {
  lsn_t prev = Begin(20);
  prev = Insert(20, prev, 70);
  prev = Insert(20, prev, 71);
  Begin(21);

  const AnalysisResult first = Analyze();
  const AnalysisResult second = Analyze();

  EXPECT_EQ(first.records_scanned, second.records_scanned);
  EXPECT_EQ(first.redo_lsn, second.redo_lsn);
  EXPECT_EQ(first.losers, second.losers);
  EXPECT_EQ(first.dirty_pages, second.dirty_pages);
}

// Analysis reads a log that a crash left with a torn tail. It must stop at the
// tear rather than refusing to run.
TEST_F(AnalysisTest, ToleratesATornLogTail) {
  lsn_t prev = Begin(30);
  for (int i = 0; i < 20; ++i) prev = Insert(30, prev, static_cast<page_id_t>(400 + i));
  ASSERT_TRUE(log_->FlushAll().ok());
  const lsn_t end = log_->next_lsn();
  ASSERT_TRUE(log_->Close().ok());

  {
    auto f = FileHandle::Open(dir_ / "a.wal", OpenFlags::kRead | OpenFlags::kWrite);
    ASSERT_TRUE(f.ok());
    std::byte b{0x5A};
    ASSERT_TRUE(f.value().WriteAt(end - 4, {&b, 1}).ok());
    ASSERT_TRUE(f.value().Sync(SyncMode::kFull).ok());
  }
  LogManagerOptions o;
  auto reopened = LogManager::Open(dir_ / "a.wal", o);
  ASSERT_TRUE(reopened.ok());

  RecoveryManager recovery(reopened.value().get(), nullptr, nullptr);
  auto r = recovery.Analyze();
  ASSERT_TRUE(r.ok()) << "analysis must survive a torn tail: " << r.status().ToString();
  EXPECT_EQ(r.value().records_scanned, 20u) << "should keep every intact record and stop";
  EXPECT_TRUE(IsLoser(r.value(), 30));
}

}  // namespace
}  // namespace slate
