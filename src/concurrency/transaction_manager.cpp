#include "transaction_manager.h"

#include "../common/macros.h"
#include "../storage/page/slotted_page.h"

#include <map>
#include <vector>

namespace slate {

Transaction* TransactionManager::Begin(IsolationLevel isolation) {
  const txn_id_t id = next_txn_id_.fetch_add(1, std::memory_order_acq_rel);
  auto txn = std::make_unique<Transaction>(id, isolation);
  Transaction* raw = txn.get();
  raw->context().txn_id = id;

  if (log_ != nullptr) {
    LogRecord begin = LogRecord::Begin(id);
    if (auto lsn = log_->Append(begin); lsn.ok()) {
      raw->context().prev_lsn = lsn.value();
    }
  }
  {
    std::lock_guard lock(latch_);
    active_[id] = std::move(txn);
  }
  started_.fetch_add(1, std::memory_order_relaxed);
  return raw;
}

Status TransactionManager::Commit(Transaction* txn) {
  SLATE_CHECK(txn != nullptr, "Commit needs a transaction");
  if (txn->IsAborted()) {
    return Status{StatusCode::kTxnAborted,
                  "transaction " + std::to_string(txn->id()) + " was aborted (" +
                      AbortReasonName(txn->abort_reason()) + ") and cannot commit"};
  }

  if (log_ != nullptr) {
    LogRecord commit = LogRecord::Commit(txn->id(), txn->context().prev_lsn);
    SLATE_ASSIGN_OR_RETURN(const lsn_t lsn, log_->Append(commit));
    txn->context().prev_lsn = lsn;
    // THE durability point. Everything before this is provisional; everything
    // after is cleanup that a crash may safely interrupt.
    SLATE_RETURN_IF_ERROR(log_->Flush(lsn));
  }

  SLATE_RETURN_IF_ERROR(locks_->ReleaseAll(txn));
  txn->set_state(TxnState::kCommitted);

  if (log_ != nullptr) {
    LogRecord end = LogRecord::TxnEnd(txn->id(), txn->context().prev_lsn);
    (void)log_->Append(end);
  }
  {
    std::lock_guard lock(latch_);
    active_.erase(txn->id());
  }
  committed_.fetch_add(1, std::memory_order_relaxed);
  return Status::Ok();
}

Status TransactionManager::Abort(Transaction* txn) {
  SLATE_CHECK(txn != nullptr, "Abort needs a transaction");

  // A finished transaction has been DESTROYED, so there is no safe way to ask
  // it anything -- not even its own id. The first attempt at this guard called
  // txn->id() to look the pointer up, which is itself the use-after-free it was
  // meant to prevent; ASan reported it at transaction.h:61.
  //
  // Search by POINTER instead. The map owns the objects, so a pointer still
  // present is a pointer still alive, and one that is absent is never
  // dereferenced.
  {
    std::lock_guard lock(latch_);
    bool live = false;
    for (const auto& [id, owned] : active_) {
      if (owned.get() == txn) {
        live = true;
        break;
      }
    }
    if (!live) {
      return Status{StatusCode::kTxnAborted,
                    "transaction is no longer active; it was already committed or aborted"};
    }
  }

  if (log_ != nullptr && pool_ != nullptr) {
    SLATE_RETURN_IF_ERROR(RollbackChain(txn));
    LogRecord abort = LogRecord::Abort(txn->id(), txn->context().prev_lsn);
    if (auto lsn = log_->Append(abort); lsn.ok()) txn->context().prev_lsn = lsn.value();
  }

  SLATE_RETURN_IF_ERROR(locks_->ReleaseAll(txn));
  if (!txn->IsAborted()) txn->Abort(AbortReason::kNone);
  txn->set_state(TxnState::kAborted);

  if (log_ != nullptr) {
    LogRecord end = LogRecord::TxnEnd(txn->id(), txn->context().prev_lsn);
    (void)log_->Append(end);
  }
  {
    std::lock_guard lock(latch_);
    active_.erase(txn->id());
  }
  aborted_.fetch_add(1, std::memory_order_relaxed);
  return Status::Ok();
}

// Walks this transaction's prev_lsn chain backwards, undoing each change and
// writing a CLR for it. Deliberately the same shape as RecoveryManager::Undo:
// a live rollback and a crash-recovery rollback must not be able to diverge,
// because a bug in only one of them would be almost impossible to notice.
Status TransactionManager::RollbackChain(Transaction* txn) {
  SLATE_RETURN_IF_ERROR(log_->FlushAll());
  SLATE_ASSIGN_OR_RETURN(std::vector<LogRecord> all, log_->ReadFrom(kWalHeaderSize));

  std::map<lsn_t, const LogRecord*> by_lsn;
  for (const LogRecord& record : all) by_lsn.emplace(record.lsn, &record);

  lsn_t cursor = txn->context().prev_lsn;
  while (cursor != kInvalidLsn) {
    auto found = by_lsn.find(cursor);
    if (found == by_lsn.end()) break;
    const LogRecord& record = *found->second;

    // A CLR is never undone; jump to where the earlier attempt left off.
    if (record.type == LogRecordType::kClr) {
      cursor = record.undo_next_lsn;
      continue;
    }
    if (!IsUndoable(record.type)) {
      cursor = record.prev_lsn;
      continue;
    }

    auto guard = pool_->FetchPageWrite(record.rid.page_id, AccessType::kLookup);
    if (!guard.ok()) {
      cursor = record.prev_lsn;
      continue;
    }
    auto bytes = guard.value().mutable_data();
    SlottedPage page{bytes};

    Status applied;
    std::vector<std::byte> compensation;
    switch (record.type) {
      case LogRecordType::kInsert:
        applied = page.RedoDeleteAt(record.rid.slot_id);
        break;
      case LogRecordType::kUpdate:
      case LogRecordType::kDelete:
        applied = page.RedoPlaceAt(record.rid.slot_id, record.before_image);
        compensation = record.before_image;
        break;
      default:
        applied = Status::Internal("undoable record with no rollback handler");
        break;
    }
    SLATE_RETURN_IF_ERROR(applied);

    LogRecord clr = LogRecord::Clr(txn->id(), txn->context().prev_lsn, record.rid,
                                   record.prev_lsn, compensation);
    SLATE_ASSIGN_OR_RETURN(const lsn_t clr_lsn, log_->Append(clr));
    txn->context().prev_lsn = clr_lsn;

    PageHeader header = PageHeader::Decode(bytes);
    header.lsn = clr_lsn;
    header.Encode(bytes);
    SealPage(bytes, record.rid.page_id);

    rolled_back_.fetch_add(1, std::memory_order_relaxed);
    cursor = record.prev_lsn;
  }
  return Status::Ok();
}

Transaction* TransactionManager::Get(txn_id_t id) {
  std::lock_guard lock(latch_);
  auto it = active_.find(id);
  return it == active_.end() ? nullptr : it->second.get();
}

size_t TransactionManager::active_count() const {
  std::lock_guard lock(latch_);
  return active_.size();
}

TxnStats TransactionManager::stats() const {
  TxnStats s;
  s.started = started_.load(std::memory_order_relaxed);
  s.committed = committed_.load(std::memory_order_relaxed);
  s.aborted = aborted_.load(std::memory_order_relaxed);
  s.records_rolled_back = rolled_back_.load(std::memory_order_relaxed);
  return s;
}

}  // namespace slate
