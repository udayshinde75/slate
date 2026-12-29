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
//
// SHARED TABLE LOCKS usually skip the queue. Every statement takes one, on the
// catalog at least, and when all of them met at one mutex, connections that only
// read spent their time waiting for each other. While nobody wants anything
// stronger, a shared lock is a transaction id written into one of the table's
// reader slots. Whoever does want something stronger first moves those ids into
// the queue, so everything there -- fairness, upgrades, deadlock detection --
// sees all the holders and needs to know nothing about slots.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "transaction.h"

#include <array>
#include <atomic>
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
#include <vector>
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
  // Apart, so that readers on different threads do not share a cache line: 128
  // bytes on Apple silicon.
  struct alignas(128) ReaderSlot {
    std::atomic<txn_id_t> txn{kInvalidTxnId};
  };
  using ReaderSlots = std::array<ReaderSlot, 32>;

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

    // Tables only; null for a row.
    //
    // A reader writes its id into a slot and THEN looks at `strong`; a writer
    // sets `strong` and THEN reads the slots. With both sequentially consistent
    // at least one of them sees the other, so a writer never misses a reader.
    // True exactly while something stronger than S is in `requests`. Whoever
    // raises it moves the readers; an id that shows up in a slot after that is
    // on its way out again.
    std::atomic<bool> strong{false};
    std::unique_ptr<ReaderSlots> readers;
  };

  // In a chain per hash bucket. Never removed while the manager lives, so that
  // finding a table's queue takes no lock.
  struct TableEntry {
    table_oid_t table;
    LockQueue queue;
    TableEntry* next;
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

  // A shared lock without the queue. Null when it has to go through the queue
  // after all: someone wants more than S, or every slot tried was taken.
  static std::atomic<txn_id_t>* TryShareWithoutQueue(txn_id_t txn, LockQueue* queue);
  // Gives up a table lock, whether it still is in its slot or in the queue.
  Status ReleaseTable(Transaction* txn, table_oid_t table, std::atomic<txn_id_t>* slot);

  // Preconditions: queue->latch held.
  static void MoveReadersToQueue(LockQueue* queue);
  static void UpdateStrong(LockQueue* queue);

  std::chrono::milliseconds timeout_;

  std::array<std::atomic<TableEntry*>, 256> table_buckets_{};
  mutable std::mutex table_entries_latch_;               // held to add one
  std::vector<std::unique_ptr<TableEntry>> table_entries_;

  mutable std::shared_mutex row_map_latch_;
  std::unordered_map<RID, std::unique_ptr<LockQueue>, RidHash> row_queues_;

  // Every queue's latch, so a snapshot of the graph is consistent. Taken in a
  // fixed order (table queues then row queues, each in map order) to keep the
  // detector's own locking deadlock-free.
  void ForEachQueue(const std::function<void(const LockQueue&)>& fn) const;

  std::atomic<size_t> waiters_{0};

  // Transactions waiting for a lock, so the detector can abort one by id. Only a
  // waiting transaction can be part of a deadlock.
  mutable std::mutex registry_latch_;
  std::unordered_map<txn_id_t, Transaction*> waiting_txns_;

  std::jthread detector_;
  std::atomic<uint64_t> deadlocks_broken_{0};
};

}  // namespace slate
