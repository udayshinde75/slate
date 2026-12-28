// Implements the heap's RowLockInterface on top of LockManager, applying the
// transaction's isolation level.
//
// This is where isolation levels stop being an enum on Transaction and start
// meaning something:
//
//   READ UNCOMMITTED  no shared locks at all -> dirty reads possible
//   READ COMMITTED    shared lock taken, released as soon as the read returns
//                     -> no dirty reads, but non-repeatable reads possible
//   REPEATABLE READ   shared locks held to end of transaction
//                     -> repeatable, but phantoms still possible
//   SERIALIZABLE      as above; range locking (phase 8c) closes phantoms
//
// Exclusive locks are held to end of transaction at EVERY level. That is
// rigorous 2PL for writes and it is what prevents cascading aborts: nobody can
// read uncommitted data, so nobody has to be rolled back when a writer aborts.
#pragma once

#include "../storage/table/lock_interface.h"
#include "lock_manager.h"
#include "transaction.h"

namespace slate {

class TxnLockAdapter final : public RowLockInterface {
 public:
  TxnLockAdapter(LockManager* locks, Transaction* txn, table_oid_t table)
      : locks_(locks), txn_(txn), table_(table) {}

  Status LockTableForRead() override;
  Status LockTableForScan() override;
  Status LockTableForWrite() override;
  Status LockRowForRead(const RID& rid) override;
  Status LockRowForWrite(const RID& rid) override;
  Status TryLockRowForWrite(const RID& rid) override;
  Status ReleaseRowAfterRead(const RID& rid) override;

 private:
  [[nodiscard]] bool TakesSharedLocks() const noexcept {
    return txn_->isolation() != IsolationLevel::kReadUncommitted;
  }
  [[nodiscard]] bool HoldsSharedLocks() const noexcept {
    return txn_->isolation() == IsolationLevel::kRepeatableRead ||
           txn_->isolation() == IsolationLevel::kSerializable;
  }

  LockManager* locks_;
  Transaction* txn_;
  table_oid_t table_;
};

}  // namespace slate
