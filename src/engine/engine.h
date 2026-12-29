// Assembles the storage stack and runs recovery.
//
// TWO PROBLEMS THIS SOLVES
//
// 1. DESTRUCTION ORDER. ~BufferPoolManager flushes, and flushing consults the
//    log to honour the write-ahead rule. Destroy the log first and the pool
//    dereferences a dangling pointer -- a use-after-free that surfaces as a
//    segfault blamed on whichever test ran last. It has bitten twice. Members
//    are declared here in construction order so destruction unwinds correctly
//    by language rule rather than by everyone remembering.
//
// 2. RECOVERY IS EASY TO FORGET. An engine that only recovers when the caller
//    remembers to ask is an engine that loses data. Open() checks whether the
//    previous shutdown was clean and runs all three ARIES passes if it was not.
//
// This is the seed of the phase 10 Database facade, kept deliberately small:
// it owns lifetime and startup, and nothing else.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../buffer/buffer_pool_manager.h"
#include "../catalog/catalog.h"
#include "../recovery/recovery_manager.h"
#include "../storage/disk/disk_manager.h"

#include <atomic>
#include <filesystem>
#include <memory>
#include <mutex>
#include <vector>

namespace slate {

struct EngineOptions {
  BufferPoolOptions buffer_pool;
  LogManagerOptions log;
  SyncMode sync_mode = SyncMode::kFull;
  bool run_recovery = true;   // off only for tests that want the raw state
};

struct RecoveryReport {
  bool ran = false;           // false when the previous shutdown was clean
  AnalysisResult analysis;
  RedoStats redo;
  UndoStats undo;
};

class Engine {
 public:
  // The WAL lives alongside the database as "<path>.wal".
  static Result<std::unique_ptr<Engine>> Open(const std::filesystem::path& path,
                                              const EngineOptions& options = {});
  ~Engine();
  Engine(const Engine&) = delete;
  Engine& operator=(const Engine&) = delete;

  [[nodiscard]] DiskManager* disk() const noexcept { return disk_.get(); }
  [[nodiscard]] BufferPoolManager* pool() const noexcept { return pool_.get(); }
  [[nodiscard]] LogManager* log() const noexcept { return log_.get(); }
  [[nodiscard]] Catalog* catalog() const noexcept { return catalog_.get(); }
  [[nodiscard]] const RecoveryReport& recovery() const noexcept { return recovery_; }

  // Where transaction ids resume. Whoever hands ids out must start here and
  // report back before Close(), which persists it: the log outlives a session,
  // so an id used twice would inherit the first user's COMMIT.
  [[nodiscard]] txn_id_t next_txn_id() const noexcept { return next_txn_id_; }
  void set_next_txn_id(txn_id_t id) noexcept { next_txn_id_ = id; }

  // Reverses one kIndexInsert / kIndexDelete record, for a live rollback and for
  // recovery alike.
  //
  // Idempotent: removing an absent key and restoring a present one both succeed.
  // A crash can repeat a step whose CLR was lost, so they have to.
  Status UndoIndexRecord(const LogRecord& record);

  // Gives back the pages of tables and indexes nothing refers to any more, once
  // the log is durable up to `lsn`, the record that made it so.
  Status FreeStorage(const std::vector<StorageRef>& storage, lsn_t lsn);

  // Puts everything on disk and empties the log, which otherwise only grows.
  // Precondition: no transaction is open. `next_txn_id` is saved first, because
  // the log is what remembers ids after a crash.
  Status TrimLog(txn_id_t next_txn_id);

  // For when a change can be neither finished nor taken back: memory no longer
  // says what the log says. Nothing more is accepted or written, and the next
  // Open() recovers from the log.
  void Fail(Status why);
  [[nodiscard]] Status failure() const;

  // Flush, checkpoint, and mark the database cleanly shut down so the next
  // Open() can skip recovery. Idempotent.
  Status Close();

 private:
  Engine() = default;

  // Declaration order IS destruction order, reversed. Do not reorder: the pool
  // must die before the log it flushes through.
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<LogManager> log_;
  std::unique_ptr<BufferPoolManager> pool_;
  std::unique_ptr<Catalog> catalog_;
  RecoveryReport recovery_;
  txn_id_t next_txn_id_ = kFirstUserTxnId;
  bool opened_ = false;   // Open() finished, recovery included
  bool closed_ = false;
  mutable std::mutex failure_latch_;
  Status failure_;
  std::atomic<bool> failed_{false};   // set after failure_, so that asking is cheap
};

}  // namespace slate
