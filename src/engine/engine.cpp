#include "engine.h"

#include "../common/macros.h"
#include "../index/b_plus_tree.h"
#include "../storage/page/slotted_page.h"

#include <algorithm>

namespace slate {

Result<std::unique_ptr<Engine>> Engine::Open(const std::filesystem::path& path,
                                             const EngineOptions& options) {
  auto engine = std::unique_ptr<Engine>(new Engine());

  DiskManagerOptions dopts;
  dopts.sync_mode = options.sync_mode;
  // The log comes first. If the database were marked as in use before its log was
  // there, a crash between the two would look like a log that has been lost.
  const auto open_log = [&](const DatabaseHeader& header) -> Status {
    const bool closed_properly = header.clean_shutdown();
    LogManagerOptions lopts = options.log;
    lopts.sync_mode = options.sync_mode;
    lopts.trim_torn_tail = !closed_properly;   // only a crash can leave one
    std::filesystem::path wal = path;
    wal += ".wal";
    SLATE_ASSIGN_OR_RETURN(engine->log_, LogManager::Open(wal, lopts));

    // A log that ends before the last checkpoint is not this database's: the file
    // was deleted, or left behind when the database was copied.
    const lsn_t checkpoint = header.last_checkpoint_lsn;
    if (checkpoint == kInvalidLsn || engine->log_->next_lsn() >= checkpoint) return Status::Ok();
    if (!closed_properly) {
      return Status::Corruption("the database was not closed properly, and its log " +
                                wal.string() + " is missing or out of date");
    }
    // After a clean shutdown nothing in it is needed, but LSNs must still go on
    // from where they were, or recovery would take new changes for old ones.
    return engine->log_->Reset(checkpoint);
  };
  dopts.before_use = open_log;
  SLATE_ASSIGN_OR_RETURN(engine->disk_, DiskManager::Open(path, dopts));

  // Whether recovery is needed is decided BEFORE anything else touches the
  // header: opening the disk manager itself marks the database dirty, so the
  // flag has to be read while it still describes the previous session.
  const bool clean = engine->disk_->opened_cleanly();
  // Until Close() has saved everything, any other way out -- this function
  // failing included -- must leave the next open to run recovery.
  engine->disk_->set_clean_on_close(false);

  if (engine->log_ == nullptr) {   // a new file
    DatabaseHeader fresh;
    fresh.set_clean_shutdown(true);
    SLATE_RETURN_IF_ERROR(open_log(fresh));
  }

  SLATE_ASSIGN_OR_RETURN(engine->pool_,
                         BufferPoolManager::Create(engine->disk_.get(), options.buffer_pool));
  engine->pool_->set_log(engine->log_.get());

  // All of recovery runs BEFORE the catalog is loaded. The catalog lives in
  // ordinary tables that transactions change like any other, so until redo has
  // repaired its pages and undo has taken back unfinished DDL, what it says is
  // not yet true.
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

  if (recovering) {
    SLATE_ASSIGN_OR_RETURN(engine->recovery_.undo, recovery.Undo(engine->recovery_.analysis));
    SLATE_RETURN_IF_ERROR(engine->pool_->FlushAll());
    SLATE_RETURN_IF_ERROR(engine->disk_->Checkpoint());
    engine->recovery_.ran = true;
  }

  SLATE_ASSIGN_OR_RETURN(engine->catalog_,
                         Catalog::Open(engine->pool_.get(), engine->disk_.get()));

  // Every heap logs from here on, system tables included. Forgetting this on
  // even one table would make that table silently unrecoverable, so it is done
  // centrally rather than by each caller.
  engine->catalog_->AttachLog(engine->log_.get());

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
  // What the log said is on disk now. Starting afresh keeps the next recovery
  // from reading all of it again.
  if (recovering) SLATE_RETURN_IF_ERROR(engine->TrimLog(engine->next_txn_id_));

  if (engine->disk_->header().format_version < kFormatVersion) {
    // The version is written before anything can use what is new in it.
    SLATE_RETURN_IF_ERROR(engine->catalog_->AddMissingSystemTables().status());
    engine->disk_->mutable_header().format_version = kFormatVersion;
    SLATE_RETURN_IF_ERROR(engine->TrimLog(engine->next_txn_id_));
  }
  engine->opened_ = true;
  return engine;
}

Status Engine::UndoIndexRecord(const LogRecord& record) {
  // The record names the root page, so this works before there is a catalog, and
  // for an index whose own creation is about to be undone as well.
  //
  {
    SLATE_ASSIGN_OR_RETURN(auto root, pool_->FetchPageRead(record.index_root, AccessType::kLookup));
    const PageType type = PageHeader::Decode(root.data()).page_type;
    if (type != PageType::kBTreeLeaf && type != PageType::kBTreeInternal) {
      return Status::Corruption("the log names page " + std::to_string(record.index_root) +
                                " as the root of an index, and it is not one");
    }
  }
  // The key arrives already encoded, so the tree never needs its key schema.
  BPlusTree tree = BPlusTree::Open(pool_.get(), record.index_root, KeySchema{});
  // Logged, but outside any transaction: redo must repeat this, and nothing may
  // undo it. The CLR the caller writes is what ties it to the rollback.
  tree.set_log(log_.get());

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

Status Engine::FreeStorage(const std::vector<StorageRef>& storage, lsn_t lsn) {
  for (const StorageRef& ref : storage) {
    std::vector<page_id_t> pages;
    if (ref.is_index) {
      SLATE_ASSIGN_OR_RETURN(pages,
                             BPlusTree::Open(pool_.get(), ref.first_page, KeySchema{}).PageIds());
    } else {
      for (page_id_t page = ref.first_page; page != kInvalidPageId;) {
        pages.push_back(page);
        SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(page, AccessType::kScan));
        page = ConstSlottedPage{guard.data()}.next_page();
      }
    }
    for (const page_id_t page : pages) SLATE_RETURN_IF_ERROR(pool_->DeletePageAfter(page, lsn));
  }
  return Status::Ok();
}

Status Engine::TrimLog(txn_id_t next_txn_id) {
  next_txn_id_ = next_txn_id;
  SLATE_RETURN_IF_ERROR(log_->FlushAll());
  SLATE_RETURN_IF_ERROR(pool_->ReclaimDeletedPages());
  SLATE_RETURN_IF_ERROR(pool_->FlushAll());
  disk_->mutable_header().next_txn_id = next_txn_id_;
  disk_->mutable_header().last_checkpoint_lsn = log_->next_lsn();
  SLATE_RETURN_IF_ERROR(disk_->Checkpoint());
  if (log_->size_bytes() <= kWalHeaderSize) return Status::Ok();
  return log_->Reset();
}

void Engine::Fail(Status why) {
  std::lock_guard lock(failure_latch_);
  if (failure_.ok()) failure_ = std::move(why);
  failed_.store(!failure_.ok(), std::memory_order_release);
}

Status Engine::failure() const {
  if (!failed_.load(std::memory_order_acquire)) return Status::Ok();
  std::lock_guard lock(failure_latch_);
  if (failure_.ok()) return Status::Ok();
  return Status{failure_.code(),
                "the database stopped after an earlier error and must be reopened: " +
                    std::string{failure_.message()}};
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
  // Left marked unclean, so that the next open recovers.
  SLATE_RETURN_IF_ERROR(failure());
  if (disk_) {
    SLATE_RETURN_IF_ERROR(TrimLog(next_txn_id_));
    disk_->set_clean_on_close(true);
    SLATE_RETURN_IF_ERROR(disk_->Close());
  }
  return Status::Ok();
}

}  // namespace slate
