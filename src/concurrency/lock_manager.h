// Hierarchical lock manager.
//
// FIFO, NOT "grant whenever compatible". Granting purely on compatibility
// starves writers: a steady stream of readers means an X request never runs,
// because there is always another S holder. A request is therefore grantable
// only when it is compatible with every granted lock AND with every request
// ahead of it in the queue.
//
// Locks are long-duration and deadlock-detected; latches are short-duration and
// deadlock-avoided by ordering. The distinction is load-bearing, so the queue's
// own mutex is named `latch` and never `lock`.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "transaction.h"

#include <chrono>
#include <condition_variable>
#include <list>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <thread>
#include <unordered_map>

namespace slate {

class LockManager {
 public:
  // The timeout is a backstop, not the primary mechanism. Deadlock detection
  // (phase 8b) is what should resolve cycles; a timeout guarantees that a bug
  // in the detector turns a hang into an abort, because a hang in production is
  // worse than a rollback.
  explicit LockManager(std::chrono::milliseconds timeout = std::chrono::milliseconds(5000))
      : timeout_(timeout) {}

  Status LockTable(Transaction* txn, LockMode mode, table_oid_t table);
  Status UnlockTable(Transaction* txn, table_oid_t table);

  Status LockRow(Transaction* txn, LockMode mode, table_oid_t table, const RID& rid);

  // Grants immediately or returns kLockTimeout. Never waits, so it is safe to
  // call while holding a latch.
  Status TryLockRow(Transaction* txn, LockMode mode, table_oid_t table, const RID& rid);
  Status UnlockRow(Transaction* txn, table_oid_t table, const RID& rid);

  // Release everything at end of transaction. Rigorous 2PL: locks are released
  // exactly once, in one place, which removes a whole class of bugs at a modest
  // cost over strict 2PL.
  Status ReleaseAll(Transaction* txn);

  // --- deadlock detection -------------------------------------------------
  //
  // Detection, not prevention. Prevention schemes (wait-die, wound-wait) abort
  // transactions that would never actually have deadlocked, and that abort rate
  // costs more than a background thread does.

  // Waits-for graph: txn -> the transactions it is blocked behind. An edge
  // exists when an ungranted request conflicts with a granted one in the same
  // queue.
  [[nodiscard]] std::map<txn_id_t, std::set<txn_id_t>> BuildWaitsForGraph() const;

  // Returns the transaction to abort if a cycle exists.
  //
  // Deterministic by construction: nodes and edges are explored in ascending
  // txn_id order. A non-deterministic detector makes deadlock tests flaky,
  // flaky tests get disabled, and disabled tests are where the bugs live.
  //
  // The victim is the YOUNGEST transaction in the cycle -- highest id, so least
  // work done, so least work discarded.
  [[nodiscard]] std::optional<txn_id_t> FindCycleVictim() const;

  // Runs detection on a background thread until stopped. Safe to call twice.
  void StartDeadlockDetection(std::chrono::milliseconds interval);
  void StopDeadlockDetection();

  // Runs one detection pass synchronously. Aborts a victim if a cycle exists,
  // and returns whether it did. Exposed so tests need no sleeping.
  bool DetectAndBreakOnce();

  [[nodiscard]] uint64_t deadlocks_broken() const noexcept {
    return deadlocks_broken_.load(std::memory_order_relaxed);
  }

  // Diagnostics.
  [[nodiscard]] size_t table_queue_count() const;
  [[nodiscard]] size_t row_queue_count() const;
  [[nodiscard]] size_t waiter_count() const;

 private:
  struct LockRequest {
    txn_id_t txn_id;
    LockMode mode;
    bool granted = false;
  };

  struct LockQueue {
    std::list<LockRequest> requests;
    std::condition_variable cv;
    std::mutex latch;
    // At most ONE upgrade may be pending. Two transactions both holding S and
    // both wanting X is a guaranteed deadlock with no cycle through distinct
    // resources, so the second is rejected outright rather than left to the
    // detector.
    txn_id_t upgrading = kInvalidTxnId;
  };

  LockQueue* GetTableQueue(table_oid_t table);
  LockQueue* GetRowQueue(const RID& rid);

  // The shared acquisition path. `describe` names the object for error messages.
  Status Acquire(Transaction* txn, LockMode mode, LockQueue* queue, const std::string& describe,
                 bool blocking = true);
  Status Release(Transaction* txn, LockQueue* queue, const std::string& describe);

  // Precondition: queue->latch held. A request may be granted only if it is
  // compatible with every granted lock and with everything queued ahead of it.
  static bool CanGrant(const LockQueue& queue, const std::list<LockRequest>::iterator& self);

  std::chrono::milliseconds timeout_;

  mutable std::shared_mutex table_map_latch_;
  std::unordered_map<table_oid_t, std::unique_ptr<LockQueue>> table_queues_;

  mutable std::shared_mutex row_map_latch_;
  std::unordered_map<RID, std::unique_ptr<LockQueue>, RidHash> row_queues_;

  // Every queue's latch, so a snapshot of the graph is consistent. Taken in a
  // fixed order (table queues then row queues, each in map order) to keep the
  // detector's own locking deadlock-free.
  void ForEachQueue(const std::function<void(const LockQueue&)>& fn) const;

  std::atomic<size_t> waiters_{0};

  // Active transactions, so the detector can abort by id.
  mutable std::mutex registry_latch_;
  std::unordered_map<txn_id_t, Transaction*> active_txns_;

  std::jthread detector_;
  std::atomic<uint64_t> deadlocks_broken_{0};
};

}  // namespace slate
