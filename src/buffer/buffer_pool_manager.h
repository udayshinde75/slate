// Sharded buffer pool.
//
// A single global latch over the page table is the classic scalability wall:
// it serializes every page access in the system. The pool is therefore split
// into N fully independent shards -- each with its own latch, page table,
// frames, free list and replacer -- selected by a hash of the page id.
// Contention drops by roughly N.
//
// This is not premature optimization. Retrofitting sharding means re-reasoning
// about every latch in the engine, so it is done now, while there are two
// callers instead of twenty.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../storage/disk/disk_manager.h"
#include "frame.h"
#include "log_flush_interface.h"
#include "page_guard.h"
#include "replacer/replacer.h"

#include <atomic>
#include <condition_variable>
#include <cstddef>
#include <memory>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace slate {

struct BufferPoolOptions {
  size_t pool_bytes = 64ull << 20;
  size_t num_shards = 0;              // 0 => by the number of cores and frames; see Create
  ReplacerPolicy policy = ReplacerPolicy::kLruK;
  size_t lru_k = 2;
  uint64_t correlated_period = 8;     // LRU-K damping, in logical ticks
};

struct BufferPoolStats {
  uint64_t hits = 0, misses = 0;
  uint64_t evictions = 0, dirty_evictions = 0;
  uint64_t pages_written = 0, pages_read = 0;
  uint64_t load_waits = 0;            // threads that blocked on someone else's read

  [[nodiscard]] double hit_rate() const {
    const uint64_t total = hits + misses;
    return total == 0 ? 0.0 : static_cast<double>(hits) / static_cast<double>(total);
  }
};

// Page-aligned slab. One contiguous allocation rather than N separate ones:
// it is what makes F_NOCACHE/O_DIRECT possible (both require aligned buffers),
// it lets frame_id -> address be a multiply instead of a pointer chase, and it
// keeps a database page from ever straddling two VM pages.
class AlignedSlab {
 public:
  AlignedSlab() = default;
  ~AlignedSlab();
  AlignedSlab(AlignedSlab&&) noexcept;
  AlignedSlab& operator=(AlignedSlab&&) noexcept;
  AlignedSlab(const AlignedSlab&) = delete;

  static Result<AlignedSlab> Allocate(size_t bytes, size_t alignment = kVmPageSize);
  [[nodiscard]] std::span<std::byte> bytes() const noexcept { return {data_, size_}; }

 private:
  std::byte* data_ = nullptr;
  size_t size_ = 0;
};

class BufferPoolShard {
 public:
  BufferPoolShard(DiskManager* disk, std::span<std::byte> slab, size_t num_frames,
                  const BufferPoolOptions& options);

  Result<Frame*> FetchPage(page_id_t page_id, AccessType type);
  Result<Frame*> AdoptNewPage(page_id_t page_id);  // freshly allocated: skip the read
  void UnpinPage(Frame* frame, bool is_dirty);
  Status FlushPage(page_id_t page_id);
  Status FlushAll();
  Status Evict(page_id_t page_id);                 // drop from cache (page was freed)

  void set_log(LogFlushInterface* log) noexcept { log_ = log; }
  [[nodiscard]] BufferPoolStats stats() const;
  [[nodiscard]] size_t pinned_count() const;

 private:
  // Precondition: latch held. Writes `frame` back if dirty, honouring the
  // write-ahead rule. Releases and reacquires the latch around the I/O.
  Status FlushFrameLocked(std::unique_lock<std::mutex>& lock, Frame& frame);

  // Precondition: latch held. The frame to reuse, or nothing if all are pinned.
  std::optional<frame_id_t> PickVictim();

  DiskManager* disk_;
  LogFlushInterface* log_ = nullptr;

  mutable std::mutex latch_;
  std::condition_variable load_cv_;
  std::vector<Frame> frames_;
  std::unordered_map<page_id_t, frame_id_t> page_table_;
  std::vector<frame_id_t> free_list_;
  std::unique_ptr<Replacer> replacer_;

  alignas(kCacheLineSize) mutable std::atomic<uint64_t> hits_{0}, misses_{0};
  mutable std::atomic<uint64_t> evictions_{0}, dirty_evictions_{0};
  mutable std::atomic<uint64_t> pages_written_{0}, pages_read_{0}, load_waits_{0};
};

class BufferPoolManager {
 public:
  static Result<std::unique_ptr<BufferPoolManager>> Create(DiskManager* disk,
                                                           const BufferPoolOptions& options = {});
  ~BufferPoolManager();
  BufferPoolManager(const BufferPoolManager&) = delete;
  BufferPoolManager& operator=(const BufferPoolManager&) = delete;

  Result<PageGuard>      FetchPage(page_id_t, AccessType = AccessType::kUnknown);
  Result<ReadPageGuard>  FetchPageRead(page_id_t, AccessType = AccessType::kUnknown);
  Result<WritePageGuard> FetchPageWrite(page_id_t, AccessType = AccessType::kUnknown);

  // Calls `read` with the bytes of `page_id`, without pinning or latching it, and
  // returns true; or returns false if that is not possible just now, and then
  // FetchPageRead has to do. For pages that many threads read all the time.
  //
  // `read` must be short, must not throw, and must neither use the pool nor wait
  // for anything: whoever wants to change the page is waiting for it. It must not
  // look at the page header either, which is sealed whenever the page is written.
  template <class Read>
  [[nodiscard]] bool TryReadUnpinned(page_id_t page_id, Read&& read) const {
    const size_t first = UnpinnedBucket(page_id);
    for (size_t i = first; i < first + kUnpinnedWays; ++i) {
      Frame* frame = unpinned_[i].load(std::memory_order_acquire);
      if (frame == nullptr || frame->readable_as.load(std::memory_order_relaxed) != page_id) {
        continue;
      }
      ReadMarks::Mark* mark = ReadMarks::Mine();
      if (mark == nullptr) return false;
      mark->store(frame, std::memory_order_seq_cst);
      const bool readable = frame->readable_as.load(std::memory_order_seq_cst) == page_id;
      if (readable) {
        if (frame->spared.load(std::memory_order_relaxed) != Frame::kSpared) {
          frame->spared.store(Frame::kSpared, std::memory_order_relaxed);
        }
        read(std::span<const std::byte>{frame->data});
      }
      mark->store(nullptr, std::memory_order_release);
      return readable;
    }
    return false;
  }
  // Lets the page be read that way until somebody changes or evicts it.
  void AllowUnpinnedReads(const ReadPageGuard& guard);

  // Allocates a page on disk and returns it already pinned, without the
  // round-trip of writing it and reading it straight back.
  Result<PageGuard> NewPage(PageType type = PageType::kHeap);

  Status FlushPage(page_id_t);
  Status FlushAll();
  Status DeletePage(page_id_t);   // free on disk and drop from cache

  // Frees the page once the record at `lsn`, which says why nothing refers to it
  // any more, is durable. Freeing writes to disk at once and ahead of the log, so
  // doing it sooner lets a crash bring back whatever still points at the page
  // while the page itself is gone.
  Status DeletePageAfter(page_id_t page, lsn_t lsn);
  // Frees every such page whose record has since become durable.
  Status ReclaimDeletedPages();

  // Attach the log so evictions can honour the write-ahead rule.
  //
  // LIFETIME: the pool does NOT own the log, and ~BufferPoolManager flushes --
  // which consults it. The log must therefore outlive the pool. Destroying them
  // in the wrong order is a use-after-free that surfaces as a segfault during
  // teardown, blamed on whichever test ran last rather than on the real cause.
  // Destroy pool first, then log.
  void set_log(LogFlushInterface* log);

  [[nodiscard]] BufferPoolStats stats() const;
  [[nodiscard]] size_t num_shards() const noexcept { return shards_.size(); }
  [[nodiscard]] size_t num_frames() const noexcept { return num_frames_; }
  [[nodiscard]] size_t pinned_count() const;

  // Called by PageGuard::Drop(). Not for general use.
  void UnpinFrame(Frame* frame, bool is_dirty);

 private:
  BufferPoolManager() = default;
  [[nodiscard]] BufferPoolShard& ShardFor(page_id_t page_id) const;
  [[nodiscard]] size_t UnpinnedBucket(page_id_t page_id) const noexcept;

  DiskManager* disk_ = nullptr;
  AlignedSlab slab_;
  std::vector<std::unique_ptr<BufferPoolShard>> shards_;
  size_t shard_mask_ = 0;
  size_t num_frames_ = 0;

  // Finds the frame of a page that may be read unpinned: a page's bucket is
  // kUnpinnedWays entries long. Only a hint. An entry may be out of date, and
  // Frame::readable_as says so.
  static constexpr size_t kUnpinnedWays = 4;
  std::vector<std::atomic<Frame*>> unpinned_;

  LogFlushInterface* log_flush_ = nullptr;
  struct PendingFree {
    page_id_t page;
    lsn_t lsn;
  };
  std::mutex pending_latch_;
  std::vector<PendingFree> pending_frees_;
};

}  // namespace slate
