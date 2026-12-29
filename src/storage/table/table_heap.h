// Heap-organised table: an unordered collection of tuples addressed by RID.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../../buffer/buffer_pool_manager.h"
#include "../../catalog/schema.h"
#include "../../recovery/log_manager.h"
#include "lock_interface.h"
#include "../page/slotted_page.h"
#include "../tuple/tuple.h"

#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <utility>

namespace slate {

// A transaction's identity and the tail of its log chain.
//
// A placeholder for the real Transaction of phase 8, deliberately minimal: it
// carries exactly what write-ahead logging needs and nothing else, so wiring
// the heap to the log does not have to wait for a transaction manager.
//
// Passing nullptr disables logging, which keeps every pre-existing caller --
// and the catalog, which bootstraps before a log exists -- working unchanged.
struct TxnContext {
  txn_id_t txn_id = kInvalidTxnId;
  lsn_t prev_lsn = kInvalidLsn;   // advanced as each record is appended

  // Null means no locking, which is correct for the catalog's own bootstrap
  // (it runs before a lock manager exists) and for single-threaded tests.
  RowLockInterface* locks = nullptr;
};

class TableHeap;

// Forward-only scan over every live tuple.
//
// Works from a copy of the page it is on, so it pins and latches each page once,
// not once per row, and holds neither between rows. What the caller does to the
// table meanwhile shows up from the next page on.
//
// Iterates page ids numerically within a page chain rather than following a
// per-tuple pointer, so a future prefetching scan (phase 3b, once the catalog
// can store extents) is a change of one loop rather than a redesign.
class TableIterator {
 public:
  TableIterator() = default;

  [[nodiscard]] bool AtEnd() const noexcept { return !rid_.IsValid(); }
  [[nodiscard]] const RID& rid() const noexcept { return rid_; }
  // Points into the iterator: gone once it advances.
  [[nodiscard]] TupleRef tuple() const noexcept { return tuple_; }
  [[nodiscard]] const Status& status() const noexcept { return status_; }

  TableIterator& operator++();
  [[nodiscard]] bool operator==(const TableIterator& o) const noexcept { return rid_ == o.rid_; }
  [[nodiscard]] bool operator!=(const TableIterator& o) const noexcept { return !(*this == o); }

 private:
  friend class TableHeap;
  TableIterator(const TableHeap* heap, RID start, Status lock_status);
  // Moves to the first row at or after rid_.
  void FindRow();
  Status CopyPage(page_id_t page_id);
  // Reads the row that rid_ was forwarded to. False if it is gone.
  Result<bool> ReadForwarded();
  void Fail(Status status);

  using PageCopy = std::array<std::byte, kPageSize>;

  const TableHeap* heap_ = nullptr;
  RID rid_{};
  std::unique_ptr<PageCopy> page_;   // the page rid_ is on
  Tuple forwarded_;                  // that row, if it lives on another page
  TupleRef tuple_;                   // into one of those two
  Status status_;
};

class TableHeap {
 public:
  // Allocates the table's first page.
  // `log` and `txn` are optional. Supplying them logs the first page's
  // initialisation, without which the page is allocated but never given a
  // slotted layout during recovery -- the table comes back and its heap is
  // unusable.
  static Result<TableHeap> Create(BufferPoolManager* pool, LogManager* log = nullptr,
                                  TxnContext* txn = nullptr);
  // Attaches to an existing chain.
  static TableHeap Open(BufferPoolManager* pool, page_id_t first_page_id);

  // std::atomic is not movable, so the move operations are written out. The
  // hint is only a hint, so a relaxed load is all it deserves.
  TableHeap(TableHeap&& other) noexcept
      : insert_hint_(other.insert_hint_.load(std::memory_order_relaxed)),
        pool_(other.pool_),
        log_(other.log_),
        first_page_id_(other.first_page_id_) {}

  TableHeap& operator=(TableHeap&& other) noexcept {
    if (this != &other) {
      insert_hint_.store(other.insert_hint_.load(std::memory_order_relaxed),
                         std::memory_order_relaxed);
      pool_ = other.pool_;
      log_ = other.log_;
      first_page_id_ = other.first_page_id_;
    }
    return *this;
  }

  TableHeap(const TableHeap&) = delete;
  TableHeap& operator=(const TableHeap&) = delete;

  // `txn` may be null, in which case the change is not logged and therefore not
  // recoverable. That is the right default for the catalog's own bootstrap,
  // which runs before a log exists.
  Result<RID> InsertTuple(TupleRef tuple, TxnContext* txn = nullptr);

  // Follows a forward pointer if present. The returned Tuple owns its bytes,
  // so it stays valid after the page is unpinned.
  [[nodiscard]] Result<Tuple> GetTuple(RID rid, TxnContext* txn = nullptr) const;

  // In place when it fits, otherwise the row moves to another page and the
  // original slot becomes a forward pointer -- so `rid` remains valid.
  Status UpdateTuple(RID rid, TupleRef tuple, TxnContext* txn = nullptr);

  Status DeleteTuple(RID rid, TxnContext* txn = nullptr);

  // A scan takes a TABLE-level shared lock, not a lock per row.
  //
  // A scan reads everything, so row granularity buys nothing and costs a lock
  // acquisition per tuple. One table lock is both cheaper and stronger: it also
  // blocks the phantom inserts that per-row locking cannot see.
  //
  // Passing nullptr scans without locking, which is what the catalog's own
  // bootstrap needs and what single-threaded tests use.
  [[nodiscard]] TableIterator Begin(TxnContext* txn = nullptr) const;
  [[nodiscard]] TableIterator End() const { return TableIterator{}; }

  [[nodiscard]] page_id_t first_page_id() const noexcept { return first_page_id_; }
  [[nodiscard]] BufferPoolManager* pool() const noexcept { return pool_; }

  // Attach the log. Not owned; must outlive the heap.
  void set_log(LogManager* log) noexcept { log_ = log; }
  [[nodiscard]] LogManager* log() const noexcept { return log_; }

  // Diagnostics: O(table). Used by tests and by the scan benchmark.
  [[nodiscard]] Result<uint64_t> CountTuples() const;
  [[nodiscard]] Result<uint32_t> CountPages() const;

 private:
  friend class TableIterator;
  TableHeap(BufferPoolManager* pool, page_id_t first) : pool_(pool), first_page_id_(first) {}

  // Where to try inserting next.
  //
  // This is a hint, never a source of truth: the inserter re-checks actual free
  // space and walks forward if the hint is stale. A real free-space map -- one
  // byte of quantized free space per page, SIMD-scanned -- needs somewhere
  // persistent to live, which arrives with the catalog in phase 4. Until then a
  // hint plus a forward walk is correct, just O(pages) in the worst case.
  mutable std::atomic<page_id_t> insert_hint_{kInvalidPageId};

  // Appends `record`, stamps the resulting LSN into the page header and
  // re-seals. Must be called with the page's write latch still held.
  struct SlotImage {
    std::vector<std::byte> bytes;
    bool is_forward = false;   // `bytes` is an encoded RID, not a row
  };
  static Result<SlotImage> CaptureSlot(ConstSlottedPage page, slot_id_t slot);
  // Takes the page rather than fetching it, so the caller can test and write
  // under one latch. kOutOfRange means the row does not fit; nothing changed.
  Status OverwriteSlot(std::span<std::byte> page_bytes, RID rid,
                       std::span<const std::byte> payload, TxnContext* txn);
  Status ForwardSlot(RID rid, RID target, TxnContext* txn);
  Status VacateSlot(RID rid, TxnContext* txn);

  Status LogAndStamp(LogRecord record, TxnContext* txn, std::span<std::byte> page_bytes,
                     page_id_t page_id);

  BufferPoolManager* pool_ = nullptr;
  LogManager* log_ = nullptr;
  page_id_t first_page_id_ = kInvalidPageId;
};

}  // namespace slate
