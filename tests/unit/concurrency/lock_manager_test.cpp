#include "concurrency/lock_manager.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

namespace slate {
namespace {

using namespace std::chrono_literals;

constexpr LockMode kAllModes[] = {
    LockMode::kIntentionShared, LockMode::kIntentionExclusive, LockMode::kShared,
    LockMode::kSharedIntentionExclusive, LockMode::kExclusive};

// ===========================================================================
// The compatibility matrix, exhaustively. Intention modes are what let
// table-level and row-level locking coexist, so every one of the 25 cells is
// load-bearing.
// ===========================================================================
TEST(LockModes, CompatibilityMatrixIsExactlyAsSpecified) {
  //                        IS     IX      S     SIX      X
  const bool expected[5][5] = {
      /* IS  */            {true,  true,  true,  true,  false},
      /* IX  */            {true,  true,  false, false, false},
      /* S   */            {true,  false, true,  false, false},
      /* SIX */            {true,  false, false, false, false},
      /* X   */            {false, false, false, false, false},
  };
  for (int held = 0; held < 5; ++held) {
    for (int want = 0; want < 5; ++want) {
      EXPECT_EQ(AreLockModesCompatible(kAllModes[held], kAllModes[want]), expected[held][want])
          << "held " << LockModeName(kAllModes[held]) << ", requested "
          << LockModeName(kAllModes[want]);
    }
  }
}

TEST(LockModes, ExclusiveConflictsWithEverythingIncludingItself) {
  for (LockMode mode : kAllModes) {
    EXPECT_FALSE(AreLockModesCompatible(LockMode::kExclusive, mode));
    EXPECT_FALSE(AreLockModesCompatible(mode, LockMode::kExclusive));
  }
}

TEST(LockModes, UpgradePathsOnlyGoStronger) {
  EXPECT_TRUE(IsLockUpgrade(LockMode::kShared, LockMode::kExclusive));
  EXPECT_TRUE(IsLockUpgrade(LockMode::kIntentionShared, LockMode::kShared));
  EXPECT_TRUE(IsLockUpgrade(LockMode::kIntentionExclusive,
                            LockMode::kSharedIntentionExclusive));
  EXPECT_FALSE(IsLockUpgrade(LockMode::kExclusive, LockMode::kShared)) << "that is a downgrade";
  EXPECT_FALSE(IsLockUpgrade(LockMode::kShared, LockMode::kShared)) << "not a change at all";
  EXPECT_FALSE(IsLockUpgrade(LockMode::kSharedIntentionExclusive, LockMode::kShared));
}

// ===========================================================================
// LockManager
// ===========================================================================
class LockManagerTest : public ::testing::Test {
 protected:
  LockManagerTest() : lock_manager_(500ms) {}

  Transaction* NewTxn(txn_id_t id,
                      IsolationLevel level = IsolationLevel::kRepeatableRead) {
    txns_.push_back(std::make_unique<Transaction>(id, level));
    return txns_.back().get();
  }

  LockManager lock_manager_;
  std::vector<std::unique_ptr<Transaction>> txns_;
};

TEST_F(LockManagerTest, GrantsCompatibleLocksImmediately) {
  Transaction* a = NewTxn(1);
  Transaction* b = NewTxn(2);
  EXPECT_TRUE(lock_manager_.LockTable(a, LockMode::kShared, 10).ok());
  EXPECT_TRUE(lock_manager_.LockTable(b, LockMode::kShared, 10).ok());
  EXPECT_EQ(a->table_locks().size(), 1u);
  EXPECT_EQ(b->table_locks().size(), 1u);
}

TEST_F(LockManagerTest, ConflictingLockBlocksThenSucceedsOnRelease) {
  Transaction* holder = NewTxn(1);
  Transaction* waiter = NewTxn(2);
  ASSERT_TRUE(lock_manager_.LockTable(holder, LockMode::kExclusive, 10).ok());

  std::atomic<bool> acquired{false};
  std::thread t([&] {
    EXPECT_TRUE(lock_manager_.LockTable(waiter, LockMode::kShared, 10).ok());
    acquired = true;
  });

  std::this_thread::sleep_for(80ms);
  EXPECT_FALSE(acquired.load()) << "an S lock was granted while an X lock was held";

  ASSERT_TRUE(lock_manager_.UnlockTable(holder, 10).ok());
  t.join();
  EXPECT_TRUE(acquired.load());
}

// FIFO ordering is what stops a steady stream of readers starving a writer.
TEST_F(LockManagerTest, QueuedWriterIsNotStarvedByLaterReaders) {
  Transaction* first_reader = NewTxn(1);
  Transaction* writer = NewTxn(2);
  Transaction* late_reader = NewTxn(3);

  ASSERT_TRUE(lock_manager_.LockTable(first_reader, LockMode::kShared, 10).ok());

  std::atomic<bool> writer_in{false}, late_reader_in{false};
  std::thread w([&] {
    EXPECT_TRUE(lock_manager_.LockTable(writer, LockMode::kExclusive, 10).ok());
    writer_in = true;
  });
  std::this_thread::sleep_for(60ms);   // let the writer queue up first

  std::thread r([&] {
    EXPECT_TRUE(lock_manager_.LockTable(late_reader, LockMode::kShared, 10).ok());
    late_reader_in = true;
  });
  std::this_thread::sleep_for(60ms);

  // The late reader is compatible with the granted S lock, but it must NOT jump
  // the queued writer.
  EXPECT_FALSE(late_reader_in.load()) << "a later reader overtook a queued writer";

  ASSERT_TRUE(lock_manager_.UnlockTable(first_reader, 10).ok());
  w.join();
  EXPECT_TRUE(writer_in.load());
  ASSERT_TRUE(lock_manager_.UnlockTable(writer, 10).ok());
  r.join();
  EXPECT_TRUE(late_reader_in.load());
}

TEST_F(LockManagerTest, ReacquiringTheSameModeIsANoOp) {
  Transaction* txn = NewTxn(1);
  EXPECT_TRUE(lock_manager_.LockTable(txn, LockMode::kShared, 10).ok());
  EXPECT_TRUE(lock_manager_.LockTable(txn, LockMode::kShared, 10).ok());
  EXPECT_EQ(txn->table_locks().size(), 1u);
}

TEST_F(LockManagerTest, UpgradesSharedToExclusive) {
  Transaction* txn = NewTxn(1);
  ASSERT_TRUE(lock_manager_.LockTable(txn, LockMode::kShared, 10).ok());
  ASSERT_TRUE(lock_manager_.LockTable(txn, LockMode::kExclusive, 10).ok());
  EXPECT_EQ(txn->table_locks().at(10), LockMode::kExclusive);
}

TEST_F(LockManagerTest, RefusesDowngrade) {
  Transaction* txn = NewTxn(1);
  ASSERT_TRUE(lock_manager_.LockTable(txn, LockMode::kExclusive, 10).ok());
  const Status s = lock_manager_.LockTable(txn, LockMode::kShared, 10);
  EXPECT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kInvalidArgument);
}

// Two transactions both holding S and both wanting X deadlock with no cycle
// through distinct resources for a detector to find, so the second upgrade is
// rejected outright.
TEST_F(LockManagerTest, SecondConcurrentUpgradeIsRejected) {
  Transaction* a = NewTxn(1);
  Transaction* b = NewTxn(2);
  ASSERT_TRUE(lock_manager_.LockTable(a, LockMode::kShared, 10).ok());
  ASSERT_TRUE(lock_manager_.LockTable(b, LockMode::kShared, 10).ok());

  std::atomic<bool> a_done{false};
  std::thread ta([&] {
    (void)lock_manager_.LockTable(a, LockMode::kExclusive, 10);
    a_done = true;
  });
  std::this_thread::sleep_for(80ms);   // a is now the pending upgrade

  const Status s = lock_manager_.LockTable(b, LockMode::kExclusive, 10);
  EXPECT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kTxnAborted);
  EXPECT_EQ(b->abort_reason(), AbortReason::kUpgradeConflict);

  ASSERT_TRUE(lock_manager_.UnlockTable(b, 10).ok());
  ta.join();
  EXPECT_TRUE(a_done.load());
}

// Two-phase locking: acquiring after releasing breaks serializability.
TEST_F(LockManagerTest, LockingAfterReleasingAbortsTheTransaction) {
  Transaction* txn = NewTxn(1);
  ASSERT_TRUE(lock_manager_.LockTable(txn, LockMode::kShared, 10).ok());
  ASSERT_TRUE(lock_manager_.UnlockTable(txn, 10).ok());
  EXPECT_EQ(txn->state(), TxnState::kShrinking);

  const Status s = lock_manager_.LockTable(txn, LockMode::kShared, 11);
  EXPECT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kTxnAborted);
  EXPECT_EQ(txn->abort_reason(), AbortReason::kLockOnShrinking);
}

// Multi-granularity: a row lock is meaningless without an intention lock above.
TEST_F(LockManagerTest, RowLockRequiresAnIntentionLockOnTheTable) {
  Transaction* txn = NewTxn(1);
  const RID rid{5, 2};
  const Status s = lock_manager_.LockRow(txn, LockMode::kShared, 10, rid);
  EXPECT_FALSE(s.ok()) << "a row lock was granted with no table lock held";

  ASSERT_TRUE(lock_manager_.LockTable(txn, LockMode::kIntentionShared, 10).ok());
  EXPECT_TRUE(lock_manager_.LockRow(txn, LockMode::kShared, 10, rid).ok());
}

TEST_F(LockManagerTest, ExclusiveRowLockNeedsIxNotIs) {
  Transaction* txn = NewTxn(1);
  const RID rid{5, 2};
  ASSERT_TRUE(lock_manager_.LockTable(txn, LockMode::kIntentionShared, 10).ok());
  EXPECT_FALSE(lock_manager_.LockRow(txn, LockMode::kExclusive, 10, rid).ok())
      << "an X row lock was granted under only IS";

  Transaction* other = NewTxn(2);
  ASSERT_TRUE(lock_manager_.LockTable(other, LockMode::kIntentionExclusive, 10).ok());
  EXPECT_TRUE(lock_manager_.LockRow(other, LockMode::kExclusive, 10, rid).ok());
}

TEST_F(LockManagerTest, TimeoutAbortsRatherThanHanging) {
  Transaction* holder = NewTxn(1);
  Transaction* waiter = NewTxn(2);
  ASSERT_TRUE(lock_manager_.LockTable(holder, LockMode::kExclusive, 10).ok());

  const auto start = std::chrono::steady_clock::now();
  const Status s = lock_manager_.LockTable(waiter, LockMode::kExclusive, 10);
  const auto elapsed = std::chrono::steady_clock::now() - start;

  EXPECT_EQ(s.code(), StatusCode::kLockTimeout);
  EXPECT_EQ(waiter->abort_reason(), AbortReason::kLockTimeout);
  EXPECT_GE(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 400);
}

TEST_F(LockManagerTest, ReleaseAllFreesEverythingAtOnce) {
  Transaction* txn = NewTxn(1);
  ASSERT_TRUE(lock_manager_.LockTable(txn, LockMode::kIntentionExclusive, 10).ok());
  for (slot_id_t i = 0; i < 5; ++i) {
    ASSERT_TRUE(lock_manager_.LockRow(txn, LockMode::kExclusive, 10, RID{1, i}).ok());
  }
  ASSERT_EQ(txn->row_locks().size(), 5u);

  ASSERT_TRUE(lock_manager_.ReleaseAll(txn).ok());
  EXPECT_TRUE(txn->row_locks().empty());
  EXPECT_TRUE(txn->table_locks().empty());

  // Everything must genuinely be free for another transaction now.
  Transaction* other = NewTxn(2);
  ASSERT_TRUE(lock_manager_.LockTable(other, LockMode::kExclusive, 10).ok());
}

// Many transactions contending for the same row: exactly one holds X at a time.
TEST_F(LockManagerTest, ExclusiveRowAccessIsSerialisedUnderContention) {
  constexpr int kThreads = 8;
  // Not the fixture's 500 ms, which a busy machine can use up on its own. A waiter
  // that is never woken still fails this.
  LockManager locks(30s);
  const RID rid{7, 0};
  std::atomic<int> concurrent{0};
  std::atomic<int> max_concurrent{0};
  std::atomic<int> completed{0};

  std::vector<std::thread> threads;
  for (int i = 0; i < kThreads; ++i) {
    threads.emplace_back([&, i] {
      Transaction txn(static_cast<txn_id_t>(100 + i), IsolationLevel::kRepeatableRead);
      if (!locks.LockTable(&txn, LockMode::kIntentionExclusive, 10).ok()) return;
      if (!locks.LockRow(&txn, LockMode::kExclusive, 10, rid).ok()) return;

      const int now = concurrent.fetch_add(1) + 1;
      int prev = max_concurrent.load();
      while (now > prev && !max_concurrent.compare_exchange_weak(prev, now)) {}
      std::this_thread::sleep_for(5ms);
      concurrent.fetch_sub(1);
      ++completed;
      (void)locks.ReleaseAll(&txn);
    });
  }
  for (auto& t : threads) t.join();

  EXPECT_EQ(max_concurrent.load(), 1) << "two transactions held X on the same row at once";
  EXPECT_EQ(completed.load(), kThreads) << "some transaction never got the lock";
}

// ===========================================================================
// Non-blocking acquisition.
//
// The insert path holds a page write latch when it locks the new row. A
// BLOCKING acquisition there would be an undetectable hang: the deadlock
// detector builds its waits-for graph from lock queues, and a latch appears in
// none of them, so a cycle running through a latch is invisible to it. Only the
// lock timeout would break it, by aborting a transaction that did nothing wrong.
// ===========================================================================
TEST_F(LockManagerTest, TryLockSucceedsWhenUncontended) {
  Transaction* txn = NewTxn(1);
  const RID rid{5, 0};
  ASSERT_TRUE(lock_manager_.LockTable(txn, LockMode::kIntentionExclusive, 10).ok());
  EXPECT_TRUE(lock_manager_.TryLockRow(txn, LockMode::kExclusive, 10, rid).ok());
  EXPECT_EQ(txn->row_locks().size(), 1u);
}

TEST_F(LockManagerTest, TryLockFailsImmediatelyRatherThanWaiting) {
  Transaction* holder = NewTxn(1);
  Transaction* contender = NewTxn(2);
  const RID rid{5, 0};

  ASSERT_TRUE(lock_manager_.LockTable(holder, LockMode::kIntentionExclusive, 10).ok());
  ASSERT_TRUE(lock_manager_.LockRow(holder, LockMode::kExclusive, 10, rid).ok());
  ASSERT_TRUE(lock_manager_.LockTable(contender, LockMode::kIntentionExclusive, 10).ok());

  const auto start = std::chrono::steady_clock::now();
  const Status s = lock_manager_.TryLockRow(contender, LockMode::kExclusive, 10, rid);
  const auto elapsed = std::chrono::steady_clock::now() - start;

  EXPECT_EQ(s.code(), StatusCode::kLockTimeout);
  // The fixture's blocking timeout is 500ms. Returning in single-digit
  // milliseconds is what proves this never waited.
  EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 50)
      << "TryLockRow blocked; a caller holding a latch would have hung here";
  EXPECT_FALSE(contender->IsAborted()) << "a failed try-lock must not abort the transaction";
}

TEST_F(LockManagerTest, TryLockLeavesNoResidueInTheQueue) {
  Transaction* holder = NewTxn(1);
  Transaction* contender = NewTxn(2);
  const RID rid{5, 0};
  ASSERT_TRUE(lock_manager_.LockTable(holder, LockMode::kIntentionExclusive, 10).ok());
  ASSERT_TRUE(lock_manager_.LockRow(holder, LockMode::kExclusive, 10, rid).ok());
  ASSERT_TRUE(lock_manager_.LockTable(contender, LockMode::kIntentionExclusive, 10).ok());

  for (int i = 0; i < 5; ++i) {
    EXPECT_FALSE(lock_manager_.TryLockRow(contender, LockMode::kExclusive, 10, rid).ok());
  }
  // A failed try must not leave a queued request behind, or the holder would be
  // blocked by a phantom waiter after releasing.
  ASSERT_TRUE(lock_manager_.UnlockRow(holder, 10, rid).ok());
  EXPECT_TRUE(lock_manager_.TryLockRow(contender, LockMode::kExclusive, 10, rid).ok())
      << "a failed try-lock left residue in the queue";
}

// ===========================================================================
// Shared table locks that skip the queue
// ===========================================================================
namespace {

void WaitForWaiter(const LockManager& locks, size_t count = 1) {
  const auto deadline = std::chrono::steady_clock::now() + 5s;
  while (locks.waiter_count() < count && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(1ms);
  }
  ASSERT_GE(locks.waiter_count(), count);
}

}  // namespace

// More readers than there are slots, let alone slots one thread tries.
TEST(SharedTableLocks, AWriterWaitsForEveryReaderHoweverManyThereAre) {
  LockManager locks(10s);
  std::vector<std::unique_ptr<Transaction>> readers;
  for (txn_id_t id = 1; id <= 100; ++id) {
    readers.push_back(std::make_unique<Transaction>(id, IsolationLevel::kRepeatableRead));
    ASSERT_TRUE(locks.LockTable(readers.back().get(), LockMode::kShared, 7).ok());
  }

  Transaction writer(200, IsolationLevel::kRepeatableRead);
  std::atomic<bool> granted{false};
  std::thread thread([&] {
    EXPECT_TRUE(locks.LockTable(&writer, LockMode::kExclusive, 7).ok());
    granted = true;
  });
  WaitForWaiter(locks);
  for (auto& reader : readers) {
    EXPECT_FALSE(granted) << "transaction " << reader->id() << " is still reading";
    ASSERT_TRUE(locks.ReleaseAll(reader.get()).ok());
  }
  thread.join();
  EXPECT_TRUE(granted);
  ASSERT_TRUE(locks.ReleaseAll(&writer).ok());
}

TEST(SharedTableLocks, AReaderDoesNotOvertakeAWaitingWriter) {
  LockManager locks(10s);
  Transaction first(1, IsolationLevel::kRepeatableRead);
  Transaction writer(2, IsolationLevel::kRepeatableRead);
  Transaction second(3, IsolationLevel::kRepeatableRead);
  ASSERT_TRUE(locks.LockTable(&first, LockMode::kShared, 7).ok());

  std::atomic<bool> written{false};
  std::thread writing([&] {
    EXPECT_TRUE(locks.LockTable(&writer, LockMode::kExclusive, 7).ok());
    written = true;
    EXPECT_TRUE(locks.ReleaseAll(&writer).ok());
  });
  WaitForWaiter(locks);
  std::thread reading([&] {
    EXPECT_TRUE(locks.LockTable(&second, LockMode::kShared, 7).ok());
    EXPECT_TRUE(written) << "the writer asked first";
  });
  WaitForWaiter(locks, 2);
  ASSERT_TRUE(locks.ReleaseAll(&first).ok());
  writing.join();
  reading.join();
  ASSERT_TRUE(locks.ReleaseAll(&second).ok());

  // With the writer gone, readers may skip the queue again.
  Transaction third(4, IsolationLevel::kRepeatableRead);
  ASSERT_TRUE(locks.LockTable(&third, LockMode::kShared, 7).ok());
  EXPECT_NE(third.table_lock(7)->slot, nullptr);
  ASSERT_TRUE(locks.ReleaseAll(&third).ok());
}

TEST(SharedTableLocks, CanBeAskedForTwiceAndUpgraded) {
  LockManager locks(200ms);
  Transaction txn(1, IsolationLevel::kRepeatableRead);
  Transaction other(2, IsolationLevel::kRepeatableRead);
  ASSERT_TRUE(locks.LockTable(&txn, LockMode::kShared, 7).ok());
  ASSERT_TRUE(locks.LockTable(&txn, LockMode::kShared, 7).ok());
  EXPECT_EQ(locks.LockTable(&txn, LockMode::kIntentionShared, 7).code(),
            StatusCode::kInvalidArgument) << "a downgrade";
  ASSERT_TRUE(locks.LockTable(&txn, LockMode::kExclusive, 7).ok());
  EXPECT_FALSE(locks.LockTable(&other, LockMode::kShared, 7).ok());
  ASSERT_TRUE(locks.ReleaseAll(&txn).ok());

  // Released once means released: nothing is left to keep a writer out.
  Transaction writer(3, IsolationLevel::kRepeatableRead);
  EXPECT_TRUE(locks.LockTable(&writer, LockMode::kExclusive, 7).ok());
  ASSERT_TRUE(locks.ReleaseAll(&writer).ok());
}

// Each reads what the other wants to write. The detector has to see the readers
// although neither of them queued for its shared lock.
TEST(SharedTableLocks, ADeadlockThroughThemIsFound) {
  LockManager locks(10s);
  Transaction one(1, IsolationLevel::kRepeatableRead);
  Transaction two(2, IsolationLevel::kRepeatableRead);
  ASSERT_TRUE(locks.LockTable(&one, LockMode::kShared, 7).ok());
  ASSERT_TRUE(locks.LockTable(&two, LockMode::kShared, 8).ok());

  std::thread first([&] {
    EXPECT_TRUE(locks.LockTable(&one, LockMode::kExclusive, 8).ok());
    EXPECT_TRUE(locks.ReleaseAll(&one).ok());
  });
  std::thread second([&] {
    EXPECT_EQ(locks.LockTable(&two, LockMode::kExclusive, 7).code(), StatusCode::kDeadlock);
    EXPECT_TRUE(locks.ReleaseAll(&two).ok());
  });
  WaitForWaiter(locks, 2);
  EXPECT_TRUE(locks.DetectAndBreakOnce());
  first.join();
  second.join();
}

// The slots and the queue hand the same table back and forth all the time here.
// `value` is deliberately not atomic: the locks are all that protects it, so a
// reader let in beside a writer is a data race as well as a torn pair.
TEST(SharedTableLocks, ReadersAndWritersNeverMeetUnderLoad) {
  LockManager locks(30s);
  struct { int64_t a = 0, b = 0; } value;
  std::atomic<txn_id_t> next_id{1};
  std::atomic<int64_t> writes{0}, torn{0}, failed{0};
  constexpr int kThreads = 8, kRounds = 3000;

  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      for (int i = 0; i < kRounds; ++i) {
        Transaction txn(next_id.fetch_add(1), IsolationLevel::kRepeatableRead);
        const int kind = (i * 7 + t) % 20;
        Status s = locks.LockTable(&txn, kind == 0 ? LockMode::kExclusive : LockMode::kShared, 7);
        if (s.ok() && value.a != value.b) ++torn;
        // Now and then a reader turns writer. Two at once is refused, by design.
        const bool upgrade = kind == 1;
        if (s.ok() && upgrade) s = locks.LockTable(&txn, LockMode::kExclusive, 7);
        if (s.ok() && (kind == 0 || upgrade)) {
          ++value.a;
          std::this_thread::yield();
          ++value.b;
          ++writes;
        } else if (!s.ok() && !upgrade) {
          ++failed;
        }
        EXPECT_TRUE(locks.ReleaseAll(&txn).ok());
      }
    });
  }
  for (auto& thread : threads) thread.join();
  EXPECT_EQ(torn, 0);
  EXPECT_EQ(failed, 0);
  EXPECT_EQ(value.a, writes);
  EXPECT_EQ(value.b, writes);
  EXPECT_EQ(locks.waiter_count(), 0u);

  Transaction last(next_id, IsolationLevel::kRepeatableRead);
  EXPECT_TRUE(locks.LockTable(&last, LockMode::kExclusive, 7).ok()) << "a lock was left behind";
  EXPECT_TRUE(locks.ReleaseAll(&last).ok());
}

}  // namespace
}  // namespace slate
