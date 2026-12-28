// Write-ahead log record format.
//
// LSN == BYTE OFFSET IN THE WAL FILE. That one decision makes everything else
// cheap: seeking to an LSN is a pread, comparing LSNs is comparing positions,
// and "has this page's change reached stable storage" is a single integer
// comparison. Every serious implementation does this.
//
// Header, 32 bytes, then payload, then a CRC32C over everything before it:
//
//    0  4  size      total record length including header and trailer
//    4  8  lsn       this record's own LSN, i.e. its byte offset
//   12  8  prev_lsn  previous record OF THE SAME TRANSACTION
//   20  8  txn_id
//   28  2  type
//   30  2  flags
//   ..     payload
//   -4  4  crc32c over bytes [0, size-4)
//
// `prev_lsn` is what makes rollback O(records this transaction wrote) rather
// than O(log size): abort walks the chain backwards instead of scanning.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../storage/page/page_layout.h"
#include "../storage/tuple/tuple.h"

#include <cstdint>
#include <span>
#include <vector>

namespace slate {

enum class LogRecordType : uint16_t {
  kInvalid = 0,

  // Transaction boundaries.
  kBegin = 1,
  kCommit = 2,
  kAbort = 3,
  kTxnEnd = 4,   // logged after undo completes; lets recovery forget the txn

  // Data changes. Physiological: logical within a page, physical across pages.
  kInsert = 10,
  kUpdate = 11,
  kDelete = 12,
  // A page was appended to a heap's chain. page_id names the PREDECESSOR whose
  // next-pointer changed; after_image holds the new page id. Logging the link
  // rather than the allocation is what matters: DiskManager::AllocatePage
  // already writes an initialised page durably, but the pointer that makes it
  // reachable is an in-memory mutation and is lost without this record.
  kNewPage = 13,

  // Index changes.
  kIndexInsert = 20,
  kIndexDelete = 21,

  // Structure-modification operations (B-tree split/merge). Redo-only: undoing
  // a half-finished split is far harder than finishing it, so recovery always
  // replays these to completion and transaction undo skips over them.
  kBTreeSmo = 22,

  // ARIES machinery, arriving in phase 7. Declared now so the on-disk format
  // never has to change to accommodate them.
  kClr = 30,
  kCheckpointBegin = 31,
  kCheckpointEnd = 32,
};

const char* LogRecordTypeName(LogRecordType type) noexcept;
bool IsValidLogRecordType(uint16_t raw) noexcept;
bool IsRedoable(LogRecordType type) noexcept;
bool IsUndoable(LogRecordType type) noexcept;

struct LogRecord {
  static constexpr size_t kHeaderSize = 32;
  static constexpr size_t kTrailerSize = 4;   // CRC32C
  static constexpr size_t kOverhead = kHeaderSize + kTrailerSize;
  // Bound on a single record, so a corrupt size field cannot make the decoder
  // try to allocate gigabytes.
  static constexpr uint32_t kMaxRecordSize = 4u * 1024 * 1024;

  // Flag: this record exists for undo, and redo must pass over it. See
  // BPlusTree::SplitLeafAndInsert, whose page images redo the insert but give
  // undo nothing to reverse.
  static constexpr uint16_t kUndoOnly = 1;
  // Flags: the before / after image is not a row but an encoded RID -- the slot
  // forwards to wherever the row moved. A CLR's image is its after image.
  static constexpr uint16_t kBeforeIsForward = 2;
  static constexpr uint16_t kAfterIsForward = 4;
  // Flag on kNewPage: page_id itself was just allocated to a heap, so redo starts
  // it empty. A page is reused after a DROP, and the log still holds the rows it
  // had in its earlier life; without this, redo would bring them back.
  static constexpr uint16_t kFormatPage = 8;

  lsn_t lsn = kInvalidLsn;
  lsn_t prev_lsn = kInvalidLsn;
  txn_id_t txn_id = kInvalidTxnId;
  LogRecordType type = LogRecordType::kInvalid;
  uint16_t flags = 0;

  // Payload. Which fields are meaningful depends on `type`.
  // For a CLR: where undo resumes if it is interrupted after this record.
  // Always the prev_lsn of the record being compensated, so a restarted undo
  // skips straight past work already done rather than repeating it.
  lsn_t undo_next_lsn = kInvalidLsn;

  RID rid{};                            // data records
  page_id_t page_id = kInvalidPageId;   // kNewPage, kBTreeSmo
  page_id_t index_root = kInvalidPageId;
  std::vector<std::byte> before_image;  // undo: what to put back
  std::vector<std::byte> after_image;   // redo: what to apply

  // Factories, so call sites read as intent rather than field assignment.
  static LogRecord Begin(txn_id_t txn);
  static LogRecord Commit(txn_id_t txn, lsn_t prev);
  static LogRecord Abort(txn_id_t txn, lsn_t prev);
  static LogRecord TxnEnd(txn_id_t txn, lsn_t prev);
  static LogRecord Insert(txn_id_t txn, lsn_t prev, RID rid,
                          std::span<const std::byte> after);
  static LogRecord Update(txn_id_t txn, lsn_t prev, RID rid,
                          std::span<const std::byte> before,
                          std::span<const std::byte> after);
  static LogRecord Delete(txn_id_t txn, lsn_t prev, RID rid,
                          std::span<const std::byte> before);
  static LogRecord LinkPage(txn_id_t txn, lsn_t prev, page_id_t predecessor,
                            page_id_t successor);
  static LogRecord FormatPage(txn_id_t txn, lsn_t prev, page_id_t page);

  // An index entry was added or removed. `page_id` names the leaf, and the
  // key travels in after_image so redo can re-apply it without the tree.
  static LogRecord IndexInsert(txn_id_t txn, lsn_t prev, page_id_t index, page_id_t leaf,
                               std::span<const std::byte> key, RID rid);
  static LogRecord IndexDelete(txn_id_t txn, lsn_t prev, page_id_t index, page_id_t leaf,
                               std::span<const std::byte> key, RID rid);

  // A structure-modification operation: a split or a merge.
  //
  // REDO-ONLY, and that is the whole point. Undoing a half-finished split is far
  // harder than finishing it -- the tree is structurally invalid in between, so
  // there is no consistent state to roll back to. Recovery therefore always
  // replays an SMO to completion, and transaction undo skips over it via the
  // CLR chain. The full after-image of the affected page travels in
  // after_image, so replay needs no knowledge of tree shape.
  //
  // EVERY page the operation touched goes into ONE record. A record is recovered
  // whole or not at all, so a crash can never leave half a split behind. Each
  // image in after_image is a page id followed by the page.
  static LogRecord BTreeSmo(txn_id_t txn, lsn_t prev);
  void AddPageImage(page_id_t page, std::span<const std::byte> image);
  [[nodiscard]] size_t PageImageCount() const noexcept;
  // Precondition: i < PageImageCount().
  [[nodiscard]] page_id_t PageImageId(size_t i) const;
  [[nodiscard]] std::span<const std::byte> PageImage(size_t i) const;

  // The pages redo has to look at for this record.
  [[nodiscard]] std::vector<page_id_t> RedoPages() const;

  // Compensation log record: the durable evidence that one undo step happened.
  //
  // A CLR is redo-only and is NEVER undone -- that is its entire purpose. If a
  // crash interrupts rollback, redo replays the CLRs (so the undone work stays
  // undone) and undo resumes at undo_next_lsn, skipping what was already
  // compensated. Without them, repeated crashes during recovery would undo the
  // same action many times, which for non-idempotent operations is corruption.
  //
  // `after` is the row as undo left it, and EMPTY means undo removed the row (it
  // compensated an insert). An invalid `rid` marks a step redo has nothing to do
  // for: undoing an index change logs the tree's own records as it goes.
  static LogRecord Clr(txn_id_t txn, lsn_t prev, RID rid, lsn_t undo_next,
                       std::span<const std::byte> after);

  // True when redo has a page to apply this record to.
  [[nodiscard]] bool NeedsRedo() const noexcept {
    return IsRedoable(type) && (flags & kUndoOnly) == 0 && page_id != kInvalidPageId;
  }

  [[nodiscard]] size_t EncodedSize() const;

  // Writes exactly EncodedSize() bytes, stamping `lsn` and the CRC.
  Status EncodeInto(std::span<std::byte> out) const;

  // Parses one record from the front of `bytes`. Verifies the CRC, so a torn
  // tail at the end of the log is detected rather than replayed.
  static Result<LogRecord> Decode(std::span<const std::byte> bytes);

  // Size field only, without validating the rest. Lets a scanner advance
  // through the log without decoding payloads it does not need.
  static Result<uint32_t> PeekSize(std::span<const std::byte> bytes);

  [[nodiscard]] std::string ToString() const;
};

}  // namespace slate
