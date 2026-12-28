#include "txn_lock_adapter.h"

namespace slate {

Status TxnLockAdapter::LockTableForRead() {
  if (!TakesSharedLocks()) return Status::Ok();
  // IS is enough for reading rows beneath. Taking S on the table would block
  // every writer, which is exactly what row-level locking exists to avoid.
  return locks_->LockTable(txn_, LockMode::kIntentionShared, table_);
}

Status TxnLockAdapter::LockTableForScan() {
  // READ UNCOMMITTED reads through anything by definition.
  if (txn_->isolation() == IsolationLevel::kReadUncommitted) return Status::Ok();

  const auto held = txn_->table_locks();
  auto it = held.find(table_);
  // Already holding something that covers a full read.
  if (it != held.end() && (it->second == LockMode::kShared ||
                           it->second == LockMode::kSharedIntentionExclusive ||
                           it->second == LockMode::kExclusive)) {
    return Status::Ok();
  }
  // A scanner that already writes needs SIX, not S: it holds IX for its own
  // writes and requesting S would be neither an upgrade nor compatible.
  const LockMode mode = (it != held.end() && it->second == LockMode::kIntentionExclusive)
                            ? LockMode::kSharedIntentionExclusive
                            : LockMode::kShared;
  return locks_->LockTable(txn_, mode, table_);
}

Status TxnLockAdapter::LockTableForWrite() {
  return locks_->LockTable(txn_, LockMode::kIntentionExclusive, table_);
}

Status TxnLockAdapter::LockRowForRead(const RID& rid) {
  if (!TakesSharedLocks()) return Status::Ok();
  return locks_->LockRow(txn_, LockMode::kShared, table_, rid);
}

Status TxnLockAdapter::LockRowForWrite(const RID& rid) {
  return locks_->LockRow(txn_, LockMode::kExclusive, table_, rid);
}

Status TxnLockAdapter::TryLockRowForWrite(const RID& rid) {
  const auto held = txn_->row_locks();
  if (auto it = held.find(rid); it != held.end() && it->second == LockMode::kExclusive) {
    return Status::Ok();
  }
  return locks_->TryLockRow(txn_, LockMode::kExclusive, table_, rid);
}

Status TxnLockAdapter::ReleaseRowAfterRead(const RID& rid) {
  if (!TakesSharedLocks() || HoldsSharedLocks()) return Status::Ok();

  // READ COMMITTED only. Releasing here is a deliberate, documented departure
  // from two-phase locking: it is what makes the level non-repeatable, and it
  // is why UnlockRow would otherwise push the transaction into its shrinking
  // phase and abort the next acquisition. The state is restored on purpose.
  const TxnState before = txn_->state();
  const Status s = locks_->UnlockRow(txn_, table_, rid);
  if (before == TxnState::kGrowing) txn_->set_state(TxnState::kGrowing);
  return s.code() == StatusCode::kNotFound ? Status::Ok() : s;
}

}  // namespace slate
