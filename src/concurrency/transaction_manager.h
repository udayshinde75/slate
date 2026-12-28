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
#include "lock_manager.h"
#include "transaction.h"

#include <atomic>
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

  [[nodiscard]] Transaction* Get(txn_id_t id);
  [[nodiscard]] size_t active_count() const;
  [[nodiscard]] TxnStats stats() const;

  // The id the next transaction will receive; persisted at checkpoint so ids
  // never repeat across restarts.
  [[nodiscard]] txn_id_t next_txn_id() const noexcept {
    return next_txn_id_.load(std::memory_order_acquire);
  }
  void set_next_txn_id(txn_id_t id) noexcept {
    next_txn_id_.store(id, std::memory_order_release);
  }

 private:
  Status RollbackChain(Transaction* txn);

  LockManager* locks_;
  LogManager* log_;
  BufferPoolManager* pool_;

  std::atomic<txn_id_t> next_txn_id_{1};
  mutable std::mutex latch_;
  std::unordered_map<txn_id_t, std::unique_ptr<Transaction>> active_;

  std::atomic<uint64_t> started_{0}, committed_{0}, aborted_{0}, rolled_back_{0};
};

}  // namespace slate
