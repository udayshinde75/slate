// Transaction lifecycle: begin, commit, roll back.
//
// COMMIT ORDER IS NOT NEGOTIABLE
//
//   1. append the COMMIT record
//   2. flush the log up to it        <-- the transaction is committed HERE
//   3. release locks
//   4. append TXN-END, mark committed
//
// Step 2 is the durability point: once it returns, the transaction survives a
// crash whatever happens to memory next. Releasing locks before it would let
// another transaction read data that is not yet durable, and a crash would then
// have committed the reader on the strength of a writer that never committed.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../buffer/buffer_pool_manager.h"
#include "../recovery/log_manager.h"
#include "../recovery/recovery_manager.h"
#include "lock_manager.h"
#include "transaction.h"

#include <array>
#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace slate {

struct TxnStats {
  uint64_t started = 0;
  uint64_t committed = 0;
  uint64_t aborted = 0;
  uint64_t records_rolled_back = 0;
};

class TransactionManager {
 public:
  TransactionManager(LockManager* locks, LogManager* log, BufferPoolManager* pool)
      : locks_(locks), log_(log), pool_(pool) {}

  Transaction* Begin(IsolationLevel isolation = IsolationLevel::kRepeatableRead);

  Status Commit(Transaction* txn);

  // Rolls the transaction back by walking its prev_lsn chain, writing a CLR per
  // step -- the same machinery recovery uses, so a live rollback and a
  // crash-recovery rollback cannot diverge.
  //
  // LIFETIME: on return the transaction has been removed from the active set
  // and DESTROYED. `txn` is dangling afterwards. Aborting twice is therefore a
  // use-after-free, not a no-op -- ASan caught exactly that in a test asserting
  // idempotent rollback. The second call is now rejected before dereferencing,
  // but the caller still owns the rule: one Commit or one Abort per
  // transaction, never both and never twice.
  Status Abort(Transaction* txn);

  // Undoes everything the transaction did after `savepoint` -- a value its
  // context().prev_lsn once held -- and leaves it open. This is how one failed
  // statement is taken back without losing the statements before it.
  Status RollbackTo(Transaction* txn, lsn_t savepoint);

  // How to reverse an index change; the same handler recovery is given, so a
  // live rollback and a crash rollback cannot diverge. Without one, rolling back
  // a transaction that changed an index is an error.
  void set_index_undo(RecoveryManager::IndexUndoFn fn) { index_undo_ = std::move(fn); }

  // Runs `work` if no transaction is open, and keeps new ones from starting until
  // it is done. Returns Ok without running it otherwise.
  Status RunIfIdle(const std::function<Status()>& work);

  [[nodiscard]] Transaction* Get(txn_id_t id);
  [[nodiscard]] size_t active_count() const;
  [[nodiscard]] TxnStats stats() const;

  // The id the next transaction will receive. Seeded by the Engine from the last
  // session's value, because ids must never repeat while the log remembers them.
  [[nodiscard]] txn_id_t next_txn_id() const noexcept {
    return next_txn_id_.load(std::memory_order_acquire);
  }
  void set_next_txn_id(txn_id_t id) noexcept {
    next_txn_id_.store(id, std::memory_order_release);
  }

 private:
  // Walks back from the newest record to `stop`, or to the first if that is invalid.
  Status RollbackChain(Transaction* txn, lsn_t stop);

  LockManager* locks_;
  LogManager* log_;
  BufferPoolManager* pool_;

  RecoveryManager::IndexUndoFn index_undo_;

  // Above the catalog's reserved id. Recovery treats that one as permanently
  // committed, so a user transaction holding it could never be rolled back.
  std::atomic<txn_id_t> next_txn_id_{kFirstUserTxnId};
  // The open transactions, by id modulo the number of shards. Ids are handed out
  // in turn, so connections starting transactions at once meet different latches.
  // Whoever needs more than one takes them in order.
  struct alignas(128) Shard {
    std::mutex latch;
    std::unordered_map<txn_id_t, std::unique_ptr<Transaction>> active;
  };
  mutable std::array<Shard, 16> shards_;
  [[nodiscard]] Shard& ShardOf(txn_id_t id) const { return shards_[id % shards_.size()]; }

  std::atomic<uint64_t> started_{0}, committed_{0}, aborted_{0}, rolled_back_{0};
};

}  // namespace slate
