#include "engine.h"

#include "../common/macros.h"
#include "../index/b_plus_tree.h"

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

  LogManagerOptions lopts = options.log;
  lopts.sync_mode = options.sync_mode;
  std::filesystem::path wal = path;
  wal += ".wal";
  SLATE_ASSIGN_OR_RETURN(engine->log_, LogManager::Open(wal, lopts));

  SLATE_ASSIGN_OR_RETURN(engine->pool_,
                         BufferPoolManager::Create(engine->disk_.get(), options.buffer_pool));
  engine->pool_->set_log(engine->log_.get());

  // Recovery runs BEFORE the catalog is loaded. The catalog lives in ordinary
  // tables, so its own pages may be among those that need redoing -- loading it
  // first would mean reading pages that recovery has not yet repaired.
  if (options.run_recovery && !clean) {
    RecoveryManager recovery(engine->log_.get(), engine->pool_.get(), engine->disk_.get());
    recovery.set_index_redo(&BPlusTree::RedoIndexRecord);
    SLATE_ASSIGN_OR_RETURN(engine->recovery_.analysis, recovery.Analyze());
    SLATE_ASSIGN_OR_RETURN(engine->recovery_.redo, recovery.Redo(engine->recovery_.analysis));
    SLATE_ASSIGN_OR_RETURN(engine->recovery_.undo, recovery.Undo(engine->recovery_.analysis));
    SLATE_RETURN_IF_ERROR(engine->pool_->FlushAll());
    SLATE_RETURN_IF_ERROR(engine->disk_->Checkpoint());
    engine->recovery_.ran = true;
  }

  SLATE_ASSIGN_OR_RETURN(engine->catalog_,
                         Catalog::Open(engine->pool_.get(), engine->disk_.get()));

  // Every heap logs from here on. Forgetting this on even one table would make
  // that table silently unrecoverable, so it is done centrally rather than by
  // each caller.
  //
  // NOTE: this covers USER tables. The catalog's own system tables still write
  // unlogged, which is why a root split does not currently survive a crash --
  // see DISABLED_RootSplitSurvivesACrash and REVIEW-btree.md.
  engine->catalog_->AttachLog(engine->log_.get());
  return engine;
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
  if (pool_) SLATE_RETURN_IF_ERROR(pool_->FlushAll());
  if (log_) SLATE_RETURN_IF_ERROR(log_->FlushAll());
  if (disk_) SLATE_RETURN_IF_ERROR(disk_->Close());
  return Status::Ok();
}

}  // namespace slate
