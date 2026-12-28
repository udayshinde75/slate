// ARIES recovery.
//
// Three principles, and they are the whole design:
//
//  1. WRITE-AHEAD LOGGING -- log the change before writing the page.
//     (Phase 6; enforced by the buffer pool and tested end to end.)
//  2. REPEATING HISTORY DURING REDO -- on restart, redo EVERYTHING, including
//     the work of transactions that will subsequently be rolled back. That
//     restores the exact page state at the moment of the crash, which is what
//     makes undo well defined.
//  3. LOGGING CHANGES DURING UNDO -- compensation log records, so that a crash
//     *during* recovery does not repeat undo work.
//
// This file currently implements phase one of three: ANALYSIS. Redo and undo
// follow; the interfaces they need are declared here so their shape is fixed
// before they are written.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../buffer/buffer_pool_manager.h"
#include "log_manager.h"

#include <functional>
#include <span>
#include <unordered_map>
#include <vector>

namespace slate {

// The transaction id reserved for the catalog's own writes.
//
// Catalog changes belong to no user transaction: creating a table or recording
// a new index root is not something anyone rolls back. They are logged under
// this reserved id, and analysis records it as permanently committed so undo
// leaves them alone.
//
// The alternative -- wrapping each catalog write in a real transaction with a
// COMMIT record -- is more machinery for the same outcome, and would make
// bootstrap depend on a transaction manager that does not exist yet.
//
// Verified by mutation: replacing the check below with `if (false)` makes
// CreatedTableSurvivesACrash fail with "a table created before the crash was
// not recovered". Undo rolls the catalog's own writes back, because a
// transaction with no COMMIT record is a loser by definition and the catalog
// never commits.
//
// (This was NOT load-bearing when only CreateIndex was logged -- undo had
// almost nothing of the catalog to find. It became so once CreateTable and the
// column rows were logged too.)
inline constexpr txn_id_t kCatalogTxnId = 1;
// Ids below this belong to the engine and are never handed to a user.
inline constexpr txn_id_t kFirstUserTxnId = kCatalogTxnId + 1;

enum class TxnOutcome {
  kActive,     // no COMMIT or ABORT seen: a LOSER, must be rolled back
  kCommitted,  // durable; redo must reinstate its effects
  kAborted,    // rolled back before the crash; still a loser for undo purposes
};

const char* TxnOutcomeName(TxnOutcome outcome) noexcept;

// Active Transaction Table entry.
struct TxnTableEntry {
  txn_id_t txn_id = kInvalidTxnId;
  lsn_t last_lsn = kInvalidLsn;  // head of this transaction's prev_lsn chain
  TxnOutcome outcome = TxnOutcome::kActive;
};

struct AnalysisResult {
  // Transactions still in flight at the crash, by id.
  std::unordered_map<txn_id_t, TxnTableEntry> txn_table;

  // Dirty Page Table: page -> recLSN, the LSN of the record that FIRST dirtied
  // it since it was last written. recLSN is the key quantity: it is the
  // earliest log record that might still need replaying for that page.
  std::unordered_map<page_id_t, lsn_t> dirty_pages;

  // Where redo begins: min(recLSN) over the DPT. Everything before this is
  // known to be on disk already, so replaying it would be wasted work.
  lsn_t redo_lsn = kInvalidLsn;

  // Transactions with no COMMIT record. Their effects must be undone.
  std::vector<txn_id_t> losers;

  // The highest id in the log. New transactions must start above it: the log
  // keeps its history, so a reused id would inherit an old transaction's COMMIT.
  txn_id_t max_txn_id = kInvalidTxnId;

  uint64_t records_scanned = 0;
  lsn_t end_of_log = kInvalidLsn;

  [[nodiscard]] std::string ToString() const;
};

struct RedoStats {
  uint64_t records_examined = 0;
  uint64_t records_applied = 0;
  uint64_t skipped_not_dirty = 0;    // page was already flushed before the crash
  uint64_t skipped_rec_lsn = 0;      // change predates the page's recLSN
  uint64_t skipped_page_lsn = 0;     // the page already carries this change
  uint64_t skipped_missing_page = 0; // page no longer exists

  [[nodiscard]] std::string ToString() const;
};

struct UndoStats {
  uint64_t records_undone = 0;
  uint64_t clrs_written = 0;
  uint64_t clrs_skipped = 0;      // already-compensated work, found on a retry
  uint64_t transactions_ended = 0;

  [[nodiscard]] std::string ToString() const;
};

// Reverses one heap record (insert, update, delete) on its page, and returns the
// CLR that says so. The caller appends the CLR and stamps the page with its LSN.
//
// One function for both users, RecoveryManager::Undo and a live rollback, so the
// two cannot drift apart.
Result<LogRecord> UndoHeapRecord(const LogRecord& record, lsn_t prev_lsn,
                                 std::span<std::byte> page_bytes);

class RecoveryManager {
 public:
  RecoveryManager(LogManager* log, BufferPoolManager* pool, DiskManager* disk)
      : log_(log), pool_(pool), disk_(disk) {}

  // How to replay an index record onto a page.
  //
  // Injected rather than called directly, because recovery is layer 2 and the
  // B+ tree is layer 3: a direct call would invert the layering and produce a
  // link cycle between slate_recovery and slate_index. See
  // BPlusTree::RedoIndexRecord for the implementation.
  using IndexRedoFn = std::function<Status(const LogRecord&, std::span<std::byte>)>;
  void set_index_redo(IndexRedoFn fn) { index_redo_ = std::move(fn); }

  // How to reverse an index record. Injected for the same reason.
  //
  // Unlike redo this is LOGICAL: it goes through the tree, not to a page. By the
  // time a change is undone, splits and merges -- which are never undone -- may
  // have moved its key to another leaf. Finding the tree takes the catalog, so
  // the catalog has to be loaded between Redo and Undo.
  using IndexUndoFn = std::function<Status(const LogRecord&)>;
  void set_index_undo(IndexUndoFn fn) { index_undo_ = std::move(fn); }

  // Scans forward from the last checkpoint to the end of the log, rebuilding
  // the transaction and dirty-page tables as they stood at the crash.
  //
  // Starting from the checkpoint rather than the start of the log is the whole
  // point of checkpointing: the log grows without bound, but the work of
  // recovery is bounded by how much has happened since the last one.
  Result<AnalysisResult> Analyze(lsn_t begin_checkpoint_lsn = kInvalidLsn);

  // REPEATING HISTORY. Replays every redoable record from redo_lsn forward --
  // including the work of losers, which undo will subsequently roll back.
  // Redoing losers may look wasteful, but it is what makes undo well defined:
  // undo can only reverse a change it can see, so the page must first be
  // returned to its exact state at the crash.
  Result<RedoStats> Redo(const AnalysisResult& analysis);

  // Rolls back every loser, walking each transaction's prev_lsn chain backwards
  // and writing a CLR for each step.
  //
  // Records are processed in GLOBALLY descending LSN order, not one transaction
  // at a time. That is what makes undo a single backward pass over the log
  // regardless of how many transactions are being rolled back.
  Result<UndoStats> Undo(const AnalysisResult& analysis);

  // Analyze -> Redo -> Undo.
  Status Recover();

 private:
  LogManager* log_;
  BufferPoolManager* pool_;
  DiskManager* disk_;
  IndexRedoFn index_redo_;
  IndexUndoFn index_undo_;
};

}  // namespace slate
