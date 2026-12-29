// A transaction: identity, state, and the locks it holds.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../storage/table/table_heap.h"
#include "../storage/tuple/tuple.h"

#include <atomic>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace slate {

enum class IsolationLevel {
  kReadUncommitted,  // no shared locks at all
  kReadCommitted,    // shared locks released immediately after the read
  kRepeatableRead,   // shared locks held to commit; phantoms still possible
  kSerializable,     // + range locking (phase 8b)
};

enum class TxnState { kGrowing, kShrinking, kCommitted, kAborted };

enum class AbortReason {
  kNone,
  kDeadlock,
  kLockTimeout,
  kUpgradeConflict,     // two transactions trying to upgrade the same lock
  kLockOnShrinking,     // acquiring a lock after releasing one breaks 2PL
};

const char* IsolationLevelName(IsolationLevel level) noexcept;
const char* TxnStateName(TxnState state) noexcept;
const char* AbortReasonName(AbortReason reason) noexcept;

enum class LockMode {
  kIntentionShared,           // IS: will take S locks below this
  kIntentionExclusive,        // IX: will take X locks below this
  kShared,                    // S
  kSharedIntentionExclusive,  // SIX: S here, X somewhere below
  kExclusive,                 // X
};

const char* LockModeName(LockMode mode) noexcept;

// The compatibility matrix. Intention modes exist so that table-level and
// row-level locking can coexist: to lock one row exclusively a transaction
// takes IX on the table and X on the row, and a transaction wanting the whole
// table with S sees the IX and waits -- without inspecting a million row locks.
bool AreLockModesCompatible(LockMode held, LockMode requested) noexcept;

// True when `to` is a strictly stronger mode than `from`, i.e. a legal upgrade.
bool IsLockUpgrade(LockMode from, LockMode to) noexcept;

class Transaction {
 public:
  Transaction(txn_id_t id, IsolationLevel isolation)
      : id_(id), isolation_(isolation) {}

  [[nodiscard]] txn_id_t id() const noexcept { return id_; }
  [[nodiscard]] IsolationLevel isolation() const noexcept { return isolation_; }

  [[nodiscard]] TxnState state() const {
    std::lock_guard lock(latch_);
    return state_;
  }
  void set_state(TxnState state) {
    std::lock_guard lock(latch_);
    state_ = state;
  }
  [[nodiscard]] bool IsAborted() const { return state() == TxnState::kAborted; }

  [[nodiscard]] AbortReason abort_reason() const {
    std::lock_guard lock(latch_);
    return abort_reason_;
  }
  void Abort(AbortReason reason) {
    std::lock_guard lock(latch_);
    state_ = TxnState::kAborted;
    abort_reason_ = reason;
  }

  // The write-ahead logging context, so the heap can log on this transaction's
  // behalf. Carried here rather than passed separately: one transaction, one
  // log chain.
  [[nodiscard]] TxnContext& context() noexcept { return context_; }

  // Where the log ended when the transaction began. Everything it logs comes
  // later, so a rollback need not read further back than this.
  [[nodiscard]] lsn_t begin_lsn() const noexcept { return begin_lsn_; }
  void set_begin_lsn(lsn_t lsn) noexcept { begin_lsn_ = lsn; }
  // True once anything has been logged. A transaction that only read never is.
  [[nodiscard]] bool has_changes() const noexcept { return context_.prev_lsn != kInvalidLsn; }

  // Locks held, for release at commit or abort.
  //
  // `slot` is where the lock manager noted a shared lock it granted without
  // queueing, or null; see LockManager::LockQueue.
  struct TableLock {
    LockMode mode;
    std::atomic<txn_id_t>* slot = nullptr;
  };
  void RecordTableLock(table_oid_t table, LockMode mode,
                       std::atomic<txn_id_t>* slot = nullptr) {
    std::lock_guard lock(latch_);
    table_locks_[table] = TableLock{mode, slot};
  }
  [[nodiscard]] std::optional<TableLock> table_lock(table_oid_t table) const {
    std::lock_guard lock(latch_);
    const auto it = table_locks_.find(table);
    return it == table_locks_.end() ? std::nullopt : std::optional{it->second};
  }
  // Every table lock, which the transaction then no longer has on record.
  [[nodiscard]] std::unordered_map<table_oid_t, TableLock> TakeTableLocks() {
    std::lock_guard lock(latch_);
    return std::exchange(table_locks_, {});
  }
  void ForgetTableLock(table_oid_t table) {
    std::lock_guard lock(latch_);
    table_locks_.erase(table);
  }
  void RecordRowLock(const RID& rid, LockMode mode) {
    std::lock_guard lock(latch_);
    row_locks_[rid] = mode;
  }
  void ForgetRowLock(const RID& rid) {
    std::lock_guard lock(latch_);
    row_locks_.erase(rid);
  }
  [[nodiscard]] std::unordered_map<table_oid_t, LockMode> table_locks() const {
    std::lock_guard lock(latch_);
    std::unordered_map<table_oid_t, LockMode> modes;
    for (const auto& [table, held] : table_locks_) modes.emplace(table, held.mode);
    return modes;
  }
  [[nodiscard]] std::unordered_map<RID, LockMode, RidHash> row_locks() const {
    std::lock_guard lock(latch_);
    return row_locks_;
  }

 private:
  const txn_id_t id_;
  const IsolationLevel isolation_;

  mutable std::mutex latch_;
  TxnState state_ = TxnState::kGrowing;
  AbortReason abort_reason_ = AbortReason::kNone;
  TxnContext context_{};
  lsn_t begin_lsn_ = kInvalidLsn;
  std::unordered_map<table_oid_t, TableLock> table_locks_;
  std::unordered_map<RID, LockMode, RidHash> row_locks_;
};

}  // namespace slate
