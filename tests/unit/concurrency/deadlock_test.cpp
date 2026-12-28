#include "concurrency/lock_manager.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

namespace slate {
namespace {

using namespace std::chrono_literals;

class DeadlockTest : public ::testing::Test {
 protected:
  DeadlockTest() : lock_manager_(10s) {}  // long timeout: detection must win, not the clock
  ~DeadlockTest() override { lock_manager_.StopDeadlockDetection(); }

  Transaction* NewTxn(txn_id_t id) {
    txns_.push_back(std::make_unique<Transaction>(id, IsolationLevel::kRepeatableRead));
    return txns_.back().get();
  }

  LockManager lock_manager_;
  std::vector<std::unique_ptr<Transaction>> txns_;
};

TEST_F(DeadlockTest, NoCycleWhenNobodyWaits) {
  Transaction* a = NewTxn(1);
  ASSERT_TRUE(lock_manager_.LockTable(a, LockMode::kExclusive, 10).ok());
  EXPECT_TRUE(lock_manager_.BuildWaitsForGraph().empty());
  EXPECT_FALSE(lock_manager_.FindCycleVictim().has_value());
}

TEST_F(DeadlockTest, WaitingWithoutACycleIsNotADeadlock) {
  Transaction* holder = NewTxn(1);
  Transaction* waiter = NewTxn(2);
  ASSERT_TRUE(lock_manager_.LockTable(holder, LockMode::kExclusive, 10).ok());

  std::thread t([&] { (void)lock_manager_.LockTable(waiter, LockMode::kExclusive, 10); });
  std::this_thread::sleep_for(100ms);

  const auto graph = lock_manager_.BuildWaitsForGraph();
  ASSERT_EQ(graph.count(2), 1u);
  EXPECT_EQ(graph.at(2), std::set<txn_id_t>{1}) << "txn 2 should be waiting on txn 1";
  EXPECT_FALSE(lock_manager_.FindCycleVictim().has_value()) << "a chain is not a cycle";

  ASSERT_TRUE(lock_manager_.UnlockTable(holder, 10).ok());
  t.join();
}

// ===========================================================================
// The classic two-transaction deadlock: each holds what the other wants.
// ===========================================================================
TEST_F(DeadlockTest, DetectsAndBreaksATwoTransactionCycle) {
  Transaction* a = NewTxn(1);
  Transaction* b = NewTxn(2);

  ASSERT_TRUE(lock_manager_.LockTable(a, LockMode::kExclusive, 10).ok());
  ASSERT_TRUE(lock_manager_.LockTable(b, LockMode::kExclusive, 20).ok());

  std::atomic<int> finished{0};
  std::atomic<bool> a_deadlocked{false}, b_deadlocked{false};

  std::thread ta([&] {
    const Status s = lock_manager_.LockTable(a, LockMode::kExclusive, 20);
    if (s.code() == StatusCode::kDeadlock) a_deadlocked = true;
    ++finished;
  });
  std::thread tb([&] {
    const Status s = lock_manager_.LockTable(b, LockMode::kExclusive, 10);
    if (s.code() == StatusCode::kDeadlock) b_deadlocked = true;
    ++finished;
  });

  std::this_thread::sleep_for(150ms);   // let both block

  const auto graph = lock_manager_.BuildWaitsForGraph();
  EXPECT_EQ(graph.at(1), std::set<txn_id_t>{2});
  EXPECT_EQ(graph.at(2), std::set<txn_id_t>{1});

  const auto victim = lock_manager_.FindCycleVictim();
  ASSERT_TRUE(victim.has_value()) << "the cycle was not detected";
  EXPECT_EQ(*victim, 2u) << "the victim must be the youngest transaction in the cycle";

  EXPECT_TRUE(lock_manager_.DetectAndBreakOnce());
  EXPECT_EQ(lock_manager_.deadlocks_broken(), 1u);

  // The victim is aborted; the survivor gets its lock and completes.
  std::this_thread::sleep_for(100ms);
  ASSERT_TRUE(lock_manager_.UnlockTable(b, 20).ok());
  ta.join();
  tb.join();
  EXPECT_EQ(finished.load(), 2);
  EXPECT_TRUE(b_deadlocked.load()) << "txn 2 should have been told it deadlocked";
  EXPECT_FALSE(a_deadlocked.load()) << "the survivor must not be aborted";
}

// Three-way cycle: 1 -> 2 -> 3 -> 1.
TEST_F(DeadlockTest, DetectsAThreeTransactionCycle) {
  Transaction* a = NewTxn(1);
  Transaction* b = NewTxn(2);
  Transaction* c = NewTxn(3);
  ASSERT_TRUE(lock_manager_.LockTable(a, LockMode::kExclusive, 10).ok());
  ASSERT_TRUE(lock_manager_.LockTable(b, LockMode::kExclusive, 20).ok());
  ASSERT_TRUE(lock_manager_.LockTable(c, LockMode::kExclusive, 30).ok());

  std::thread t1([&] { (void)lock_manager_.LockTable(a, LockMode::kExclusive, 20); });
  std::thread t2([&] { (void)lock_manager_.LockTable(b, LockMode::kExclusive, 30); });
  std::thread t3([&] { (void)lock_manager_.LockTable(c, LockMode::kExclusive, 10); });
  std::this_thread::sleep_for(200ms);

  const auto victim = lock_manager_.FindCycleVictim();
  ASSERT_TRUE(victim.has_value());
  EXPECT_EQ(*victim, 3u) << "youngest in the cycle";

  EXPECT_TRUE(lock_manager_.DetectAndBreakOnce());
  std::this_thread::sleep_for(100ms);

  // Unwind whatever remains so the threads can exit.
  (void)lock_manager_.ReleaseAll(c);
  std::this_thread::sleep_for(50ms);
  (void)lock_manager_.ReleaseAll(b);
  std::this_thread::sleep_for(50ms);
  (void)lock_manager_.ReleaseAll(a);
  t1.join();
  t2.join();
  t3.join();
  EXPECT_GE(lock_manager_.deadlocks_broken(), 1u);
}

// Determinism matters: a flaky detector makes flaky tests, flaky tests get
// disabled, and disabled tests are where the bugs live.
TEST_F(DeadlockTest, VictimSelectionIsDeterministic) {
  Transaction* a = NewTxn(1);
  Transaction* b = NewTxn(2);
  ASSERT_TRUE(lock_manager_.LockTable(a, LockMode::kExclusive, 10).ok());
  ASSERT_TRUE(lock_manager_.LockTable(b, LockMode::kExclusive, 20).ok());

  std::thread ta([&] { (void)lock_manager_.LockTable(a, LockMode::kExclusive, 20); });
  std::thread tb([&] { (void)lock_manager_.LockTable(b, LockMode::kExclusive, 10); });
  std::this_thread::sleep_for(150ms);

  // The same graph must give the same answer every time it is asked.
  const auto first = lock_manager_.FindCycleVictim();
  ASSERT_TRUE(first.has_value());
  for (int i = 0; i < 20; ++i) {
    EXPECT_EQ(lock_manager_.FindCycleVictim(), first) << "victim selection varied on attempt " << i;
  }

  EXPECT_TRUE(lock_manager_.DetectAndBreakOnce());
  std::this_thread::sleep_for(80ms);
  (void)lock_manager_.ReleaseAll(b);
  std::this_thread::sleep_for(50ms);
  (void)lock_manager_.ReleaseAll(a);
  ta.join();
  tb.join();
}

// The background thread must break cycles without anyone asking.
TEST_F(DeadlockTest, BackgroundDetectorBreaksCyclesOnItsOwn) {
  lock_manager_.StartDeadlockDetection(30ms);

  Transaction* a = NewTxn(1);
  Transaction* b = NewTxn(2);
  ASSERT_TRUE(lock_manager_.LockTable(a, LockMode::kExclusive, 10).ok());
  ASSERT_TRUE(lock_manager_.LockTable(b, LockMode::kExclusive, 20).ok());

  std::atomic<int> aborted{0};
  std::thread ta([&] {
    if (lock_manager_.LockTable(a, LockMode::kExclusive, 20).code() == StatusCode::kDeadlock) {
      ++aborted;
    }
  });
  std::thread tb([&] {
    if (lock_manager_.LockTable(b, LockMode::kExclusive, 10).code() == StatusCode::kDeadlock) {
      ++aborted;
    }
  });

  // No manual detection call: the detector must act by itself, and well inside
  // the 10s lock timeout so it is detection and not the clock that resolves it.
  const auto deadline = std::chrono::steady_clock::now() + 3s;
  while (lock_manager_.deadlocks_broken() == 0 &&
         std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_GE(lock_manager_.deadlocks_broken(), 1u) << "the background detector never fired";

  std::this_thread::sleep_for(100ms);
  (void)lock_manager_.ReleaseAll(b);
  std::this_thread::sleep_for(50ms);
  (void)lock_manager_.ReleaseAll(a);
  ta.join();
  tb.join();
  EXPECT_GE(aborted.load(), 1);
}

}  // namespace
}  // namespace slate
