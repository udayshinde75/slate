#include "engine.h"

#include "../common/macros.h"
#include "../index/b_plus_tree.h"

#include <algorithm>

namespace slate {

Result<std::unique_ptr<Engine>> Engine::Open(const std::filesystem::path& path,
                                             const EngineOptions& options) {
  auto engine = std::unique_ptr<Engine>(new Engine());

  DiskManagerOptions dopts;
  dopts.sync_mode = options.sync_mode;
  SLATE_ASSIGN_OR_RETURN(engine->disk_, DiskManager::Open(path, dopts));

  // Whether recovery is needed is decided BEFORE anything else touches the
  // header: opening the disk manager itself marks the database dirty, so the
  // flag has to be read while it still describes the previous session.
  const bool clean = engine->disk_->opened_cleanly();
  // Until Close() has saved everything, any other way out -- this function
  // failing included -- must leave the next open to run recovery.
  engine->disk_->set_clean_on_close(false);

  LogManagerOptions lopts = options.log;
  lopts.sync_mode = options.sync_mode;
  lopts.trim_torn_tail = !clean;   // only a crash can leave one
  std::filesystem::path wal = path;
  wal += ".wal";
  SLATE_ASSIGN_OR_RETURN(engine->log_, LogManager::Open(wal, lopts));

  SLATE_ASSIGN_OR_RETURN(engine->pool_,
                         BufferPoolManager::Create(engine->disk_.get(), options.buffer_pool));
  engine->pool_->set_log(engine->log_.get());

  // Redo runs BEFORE the catalog is loaded, and undo AFTER it.
  //
  // The catalog lives in ordinary tables, so its own pages may be among those
  // that need redoing -- loading it first would mean reading pages that recovery
  // has not yet repaired. Undo, on the other hand, needs it: reversing an index
  // change means finding the index's current root. Loading it between the two is
  // safe because catalog writes are never undone, so redo leaves it final.
  const bool recovering = options.run_recovery && !clean;
  RecoveryManager recovery(engine->log_.get(), engine->pool_.get(), engine->disk_.get());
  recovery.set_index_redo(&BPlusTree::RedoIndexRecord);
  recovery.set_index_undo(
      [raw = engine.get()](const LogRecord& record) { return raw->UndoIndexRecord(record); });
  if (recovering) {
    SLATE_ASSIGN_OR_RETURN(engine->recovery_.analysis, recovery.Analyze());
    SLATE_ASSIGN_OR_RETURN(engine->recovery_.redo, recovery.Redo(engine->recovery_.analysis));

    // Put what redo rebuilt on disk before undo runs. Freeing a page writes to
    // disk at once, ahead of the log, so a page can be marked free there while
    // the surviving log says it is in use. Undo may free that page itself, and
    // the disk manager would refuse it as a double free -- failing the open.
    SLATE_RETURN_IF_ERROR(engine->pool_->FlushAll());

    // The free list is not logged. What the header holds is the list as of the
    // last clean shutdown, and pages on it may have been put to use since, so
    // allocating from it could hand out a page that is in use. Forget it: the
    // cost is some unused space, never someone's data. Before undo, which can
    // itself allocate.
    engine->disk_->mutable_header().first_free_page_id = kInvalidPageId;
  }

  SLATE_ASSIGN_OR_RETURN(engine->catalog_,
                         Catalog::Open(engine->pool_.get(), engine->disk_.get()));

  // Every heap logs from here on, system tables included. Forgetting this on
  // even one table would make that table silently unrecoverable, so it is done
  // centrally rather than by each caller. Before undo, which can split an index
  // root and must log the catalog row recording it.
  engine->catalog_->AttachLog(engine->log_.get());

  if (recovering) {
    SLATE_ASSIGN_OR_RETURN(engine->recovery_.undo, recovery.Undo(engine->recovery_.analysis));
    SLATE_RETURN_IF_ERROR(engine->pool_->FlushAll());
    SLATE_RETURN_IF_ERROR(engine->disk_->Checkpoint());
    engine->recovery_.ran = true;
  }

  // The header's value is only as fresh as the last clean shutdown, and files
  // from before ids were persisted hold a placeholder. Either way the log knows.
  engine->next_txn_id_ = std::max(engine->disk_->header().next_txn_id, kFirstUserTxnId);
  if (!clean || engine->next_txn_id_ == kFirstUserTxnId) {
    txn_id_t highest = engine->recovery_.analysis.max_txn_id;
    if (!recovering) {
      SLATE_ASSIGN_OR_RETURN(const AnalysisResult history, recovery.Analyze());
      highest = history.max_txn_id;
    }
    engine->next_txn_id_ = std::max(engine->next_txn_id_, highest + 1);
  }
  engine->opened_ = true;
  return engine;
}

Status Engine::UndoIndexRecord(const LogRecord& record) {
  IndexInfo* index = catalog_->GetIndex(record.index_oid);
  if (index == nullptr) return Status::Ok();   // no such index any more, so no entry either

  // The key arrives already encoded, so the tree never needs its key schema.
  BPlusTree tree = BPlusTree::Open(pool_.get(), index->root_page_id, KeySchema{});
  // Logged, but outside any transaction: redo must repeat this, and nothing may
  // undo it. The CLR the caller writes is what ties it to the rollback.
  tree.set_log(log_.get(), index->oid);
  tree.set_root_changed_handler([catalog = catalog_.get(), oid = index->oid](page_id_t root) {
    return catalog->UpdateIndexRoot(oid, root);
  });

  if (record.type == LogRecordType::kIndexInsert) {
    auto current = tree.Lookup(record.after_image);
    if (!current.ok()) {
      return current.status().code() == StatusCode::kNotFound ? Status::Ok()
                                                              : std::move(current).status();
    }
    // In a unique index the key may since have passed to another row, whose entry
    // is not ours to remove.
    if (!(current.value() == record.rid)) return Status::Ok();
    return tree.Remove(record.after_image);
  }
  const Status restored = tree.Insert(record.before_image, record.rid);
  return restored.code() == StatusCode::kConstraintViolation ? Status::Ok() : restored;
}

Engine::~Engine() {
  if (!closed_) (void)Close();
  // Explicit teardown in dependency order. The member declaration order in the
  // header already guarantees this, but stating it here means a future reorder
  // of the members fails loudly here rather than silently at destruction.
  catalog_.reset();
  pool_.reset();
  log_.reset();
  disk_.reset();
}

Status Engine::Close() {
  if (closed_) return Status::Ok();
  closed_ = true;
  if (!opened_) return Status::Ok();   // recovery did not finish; nothing to vouch for
  if (pool_) SLATE_RETURN_IF_ERROR(pool_->FlushAll());
  if (log_) SLATE_RETURN_IF_ERROR(log_->FlushAll());
  if (disk_) {
    disk_->mutable_header().next_txn_id = next_txn_id_;
    disk_->set_clean_on_close(true);
    SLATE_RETURN_IF_ERROR(disk_->Close());
  }
  return Status::Ok();
}

}  // namespace slate
