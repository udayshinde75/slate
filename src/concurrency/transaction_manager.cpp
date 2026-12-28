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

  // Covers BEGIN too, so that RunIfIdle never sees a transaction that has written
  // to the log but is not in the table.
  std::lock_guard lock(latch_);
  if (log_ != nullptr) {
    LogRecord begin = LogRecord::Begin(id);
    if (auto lsn = log_->Append(begin); lsn.ok()) {
      raw->context().prev_lsn = lsn.value();
      raw->set_begin_lsn(lsn.value());
    }
  }
  active_[id] = std::move(txn);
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

  // Nothing was written, so there is nothing to make durable. A read would
  // otherwise wait for the disk.
  if (log_ != nullptr && txn->has_changes()) {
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
    SLATE_RETURN_IF_ERROR(RollbackChain(txn, kInvalidLsn));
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
Status TransactionManager::RollbackChain(Transaction* txn, lsn_t stop) {
  // Nothing this walk needs is older than where it stops, so the rest of the
  // log -- every transaction since the database was created -- goes unread.
  const lsn_t oldest = stop != kInvalidLsn ? stop : txn->begin_lsn();
  if (txn->context().prev_lsn == oldest) return Status::Ok();
  SLATE_RETURN_IF_ERROR(log_->FlushAll());
  SLATE_ASSIGN_OR_RETURN(std::vector<LogRecord> all,
                         log_->ReadFrom(oldest != kInvalidLsn ? oldest : kWalHeaderSize));

  std::map<lsn_t, const LogRecord*> by_lsn;
  for (const LogRecord& record : all) by_lsn.emplace(record.lsn, &record);

  lsn_t cursor = txn->context().prev_lsn;
  while (cursor != kInvalidLsn && cursor != stop) {
    auto found = by_lsn.find(cursor);
    if (found == by_lsn.end()) {
      return Status::Corruption("the log is missing record " + std::to_string(cursor) +
                                ", needed to roll back transaction " +
                                std::to_string(txn->id()));
    }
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

    // Reversed through the tree, not on a page; see the twin in
    // RecoveryManager::Undo.
    if (record.type == LogRecordType::kIndexInsert ||
        record.type == LogRecordType::kIndexDelete) {
      if (index_undo_ == nullptr) {
        return Status::Internal("a transaction that changed an index cannot be rolled back: "
                                "no index undo handler is set");
      }
      SLATE_RETURN_IF_ERROR(index_undo_(record));
      LogRecord clr =
          LogRecord::Clr(txn->id(), txn->context().prev_lsn, RID{}, record.prev_lsn, {});
      SLATE_ASSIGN_OR_RETURN(txn->context().prev_lsn, log_->Append(clr));
      rolled_back_.fetch_add(1, std::memory_order_relaxed);
      cursor = record.prev_lsn;
      continue;
    }

    auto guard = pool_->FetchPageWrite(record.rid.page_id, AccessType::kLookup);
    // Unlike recovery, nothing can have freed this page: that waits for commit.
    if (!guard.ok()) return std::move(guard).status();
    auto bytes = guard.value().mutable_data();
    SLATE_ASSIGN_OR_RETURN(LogRecord clr,
                           UndoHeapRecord(record, txn->context().prev_lsn, bytes));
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

Status TransactionManager::RunIfIdle(const std::function<Status()>& work) {
  std::lock_guard lock(latch_);
  return active_.empty() ? work() : Status::Ok();
}

Status TransactionManager::RollbackTo(Transaction* txn, lsn_t savepoint) {
  SLATE_CHECK(txn != nullptr, "RollbackTo needs a transaction");
  if (log_ == nullptr || pool_ == nullptr) return Status::Ok();
  return RollbackChain(txn, savepoint);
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
