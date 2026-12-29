// DiskManager: the boundary between page ids and bytes on disk.
//
// It knows what a *page* is -- an addressable, checksummed, self-identifying
// unit -- and nothing whatsoever about what is inside one. No tuples, no
// B-tree nodes, no schemas. That ignorance is what lets the buffer pool, the
// heap and the index all sit on top of it unchanged.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../page/page_layout.h"
#include "database_header.h"
#include "file_handle.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <span>
#include <vector>

namespace slate {

struct DiskManagerOptions {
  // Called with the header of an existing file, already locked, before the file
  // is marked as in use. If it fails nothing has been written, and Open fails.
  std::function<Status(const DatabaseHeader&)> before_use;
  bool create_if_missing = true;
  bool error_if_exists   = false;
  SyncMode sync_mode     = SyncMode::kFull;
  bool no_cache          = false;  // F_NOCACHE; only sensible once phase 2 owns the cache
  uint32_t extend_chunk_pages = kFileExtendChunkPages;
};

struct DiskStats {
  uint64_t reads = 0, writes = 0;
  uint64_t bytes_read = 0, bytes_written = 0;
  uint64_t allocations = 0, deallocations = 0;
  uint64_t extensions = 0, header_writes = 0, syncs = 0;
  uint64_t free_list_reuses = 0;
};

class DiskManager {
 public:
  ~DiskManager();
  DiskManager(const DiskManager&) = delete;
  DiskManager& operator=(const DiskManager&) = delete;

  static Result<std::unique_ptr<DiskManager>> Open(const std::filesystem::path& path,
                                                   const DiskManagerOptions& options = {});

  // --- page I/O ------------------------------------------------------------
  // Both are safe to call concurrently from multiple threads: pread/pwrite do
  // not share a file offset. Neither takes the allocation latch.

  // Verifies checksum, self-identification and page type. `dst` must be
  // exactly one page.
  Status ReadPage(page_id_t page_id, std::span<std::byte> dst) const;

  // Stamps page_id and checksum into `src` (hence non-const) and writes it.
  // Sealing here rather than trusting the caller is what makes the
  // misdirected-write check in ReadPage meaningful.
  Status WritePage(page_id_t page_id, std::span<std::byte> src);

  // --- space management ----------------------------------------------------
  // Serialized by an internal latch.

  // Reuses a page from the free list if one exists, otherwise extends the
  // high-water mark, growing the file in chunks when needed. The returned page
  // is already initialized on disk with `type`, so it always reads back clean.
  Result<page_id_t> AllocatePage(PageType type = PageType::kHeap);

  Status DeallocatePage(page_id_t page_id);

  // RECOVERY ONLY. Raises the high-water mark so that `page_id` is addressable,
  // extending the file if necessary.
  //
  // Page allocation bumps page_count in memory and only becomes durable at
  // Checkpoint(), so a crash reverts it and every page allocated since is
  // "beyond the high-water mark" -- unreadable, even though its bytes are on
  // disk. Redo repeats history for allocation exactly as it does for row
  // changes: the log names the page, so the mark is raised to reach it.
  Status EnsurePageCount(page_id_t page_id);

  // --- durability ----------------------------------------------------------

  // Persist the header (alternate slot) and sync the file. Until WAL lands in
  // phase 6 this is the only point at which allocation state becomes durable.
  Status Checkpoint();

  Status Sync();

  // Checkpoints and marks the database cleanly shut down, so the next Open
  // knows it may skip recovery. Idempotent.
  Status Close();

  // --- accessors -----------------------------------------------------------
  [[nodiscard]] page_id_t page_count() const;
  [[nodiscard]] const DatabaseHeader& header() const noexcept { return header_; }

  // Mutating the header does not persist it; call Checkpoint().
  [[nodiscard]] DatabaseHeader& mutable_header() noexcept { return header_; }

  // Whether Close() -- and so the destructor -- may record a clean shutdown,
  // which tells the next open to skip recovery. An owner with a log must turn
  // this off until everything the log promises is in the data file. Otherwise a
  // shutdown that failed halfway is remembered as a clean one.
  void set_clean_on_close(bool clean) noexcept { clean_on_close_ = clean; }

  // False when the previous process did not call Close(). Phase 7 uses this to
  // decide whether to run recovery.
  [[nodiscard]] bool opened_cleanly() const noexcept { return opened_cleanly_; }

  [[nodiscard]] DiskStats stats() const;

  // Number of pages currently on the free list. O(n): diagnostics and tests.
  [[nodiscard]] Result<uint64_t> CountFreeList() const;

 private:
  DiskManager() = default;

  Status CreateNew(const std::filesystem::path& path);
  Status LoadExisting();
  Status WriteHeaderLocked();
  Status ExtendFileLocked(uint32_t additional_pages);
  Status ReadPageUnchecked(page_id_t page_id, std::span<std::byte> dst) const;

  FileHandle file_;
  DatabaseHeader header_;
  DiskManagerOptions options_;
  std::filesystem::path path_;

  mutable std::mutex alloc_latch_;
  uint32_t capacity_pages_ = 0;   // pages the file physically has room for
  bool opened_cleanly_ = false;
  bool closed_ = false;
  bool clean_on_close_ = true;

  // Relaxed: these are diagnostics, never used to make a decision.
  mutable std::atomic<uint64_t> reads_{0}, writes_{0};
  mutable std::atomic<uint64_t> bytes_read_{0}, bytes_written_{0};
  std::atomic<uint64_t> allocations_{0}, deallocations_{0};
  std::atomic<uint64_t> extensions_{0}, header_writes_{0}, syncs_{0};
  std::atomic<uint64_t> free_list_reuses_{0};
};

}  // namespace slate
