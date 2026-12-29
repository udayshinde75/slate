#include "buffer_pool_manager.h"

#include "../common/macros.h"
#include "../storage/page/page_layout.h"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <limits>
#include <thread>
#include <utility>

namespace slate {
namespace {

// splitmix64 finalizer. Plain `page_id % shards` clusters badly under the
// strided access patterns a scan produces, which would defeat the point of
// sharding exactly when contention matters most.
inline uint64_t MixPageId(page_id_t page_id) noexcept {
  uint64_t x = page_id + 0x9E3779B97F4A7C15ull;
  x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
  x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
  return x ^ (x >> 31);
}

}  // namespace

// ---------------------------------------------------------------------------
// AlignedSlab
// ---------------------------------------------------------------------------
AlignedSlab::~AlignedSlab() {
  if (data_) std::free(data_);
}

AlignedSlab::AlignedSlab(AlignedSlab&& other) noexcept
    : data_(std::exchange(other.data_, nullptr)), size_(std::exchange(other.size_, 0)) {}

AlignedSlab& AlignedSlab::operator=(AlignedSlab&& other) noexcept {
  if (this != &other) {
    if (data_) std::free(data_);
    data_ = std::exchange(other.data_, nullptr);
    size_ = std::exchange(other.size_, 0);
  }
  return *this;
}

Result<AlignedSlab> AlignedSlab::Allocate(size_t bytes, size_t alignment) {
  SLATE_CHECK(std::has_single_bit(alignment), "slab alignment must be a power of two");
  const size_t rounded = ((bytes + alignment - 1) / alignment) * alignment;
  void* mem = std::aligned_alloc(alignment, rounded);
  if (mem == nullptr) {
    return Status::OutOfMemory("could not allocate a " + std::to_string(rounded) +
                               " byte buffer pool slab");
  }
  AlignedSlab slab;
  slab.data_ = static_cast<std::byte*>(mem);
  slab.size_ = rounded;
  return slab;
}

// ---------------------------------------------------------------------------
// BufferPoolShard
// ---------------------------------------------------------------------------
BufferPoolShard::BufferPoolShard(DiskManager* disk, std::span<std::byte> slab, size_t num_frames,
                                 const BufferPoolOptions& options)
    : disk_(disk), frames_(num_frames) {
  ReplacerConfig cfg;
  cfg.num_frames = num_frames;
  cfg.k = options.lru_k;
  cfg.correlated_period = options.correlated_period;
  replacer_ = MakeReplacer(options.policy, cfg);

  free_list_.reserve(num_frames);
  page_table_.reserve(num_frames * 2);
  for (size_t i = 0; i < num_frames; ++i) {
    frames_[i].data = slab.subspan(i * kPageSize, kPageSize);
    frames_[i].shard = this;
    // Reverse order so the first allocations come off in ascending frame id,
    // which keeps early access patterns contiguous in the slab.
    free_list_.push_back(static_cast<frame_id_t>(num_frames - 1 - i));
  }
}

// Precondition: `lock` is held. Releases it across the write, so whatever the
// caller knew about other pages may no longer be true afterwards.
Status BufferPoolShard::FlushFrameLocked(std::unique_lock<std::mutex>& lock, Frame& frame) {
  if (!frame.is_dirty || frame.state != FrameState::kValid) return Status::Ok();

  const page_id_t pid = frame.page_id;
  const lsn_t page_lsn = PageHeader::Decode(frame.data).lsn;
  const auto fid = static_cast<frame_id_t>(&frame - frames_.data());
  frame.state = FrameState::kLoading;  // fence others off during the write
  // The pin keeps the frame from being reused meanwhile. The page counts as clean
  // from here on, so that a change made during the write marks it dirty again.
  ++frame.pin_count;
  replacer_->SetEvictable(fid, false);
  frame.is_dirty = false;

  lock.unlock();
  Status s;
  // WRITE-AHEAD RULE. A dirty page may reach disk before its transaction
  // commits, but never before the log record describing the change is durable.
  // This is the single line connecting the cache to crash recovery.
  if (log_ != nullptr && page_lsn != kInvalidLsn) {
    s = log_->EnsureFlushed(page_lsn);
  }
  if (s.ok()) s = disk_->WritePage(pid, frame.data);
  lock.lock();

  frame.state = FrameState::kValid;
  if (s.ok()) {
    pages_written_.fetch_add(1, std::memory_order_relaxed);
  } else {
    frame.is_dirty = true;
  }
  if (--frame.pin_count == 0) replacer_->SetEvictable(fid, true);
  load_cv_.notify_all();
  return s;
}

std::optional<frame_id_t> BufferPoolShard::PickVictim() {
  std::vector<frame_id_t> spared;
  std::optional<frame_id_t> victim;
  while ((victim = replacer_->Evict()).has_value()) {
    std::atomic<uint8_t>& left = frames_[*victim].spared;
    const uint8_t times = left.load(std::memory_order_relaxed);
    if (times == 0) break;
    // Readers may set it again at any moment. Then it has earned that.
    left.store(static_cast<uint8_t>(times - 1), std::memory_order_relaxed);
    spared.push_back(*victim);
  }
  if (!victim.has_value() && !spared.empty()) {
    victim = spared.front();
    spared.erase(spared.begin());
  }
  // Only now, or Evict would name the same ones over and over.
  for (const frame_id_t frame : spared) {
    replacer_->RecordAccess(frame, AccessType::kLookup);
    replacer_->SetEvictable(frame, true);
  }
  return victim;
}

Result<Frame*> BufferPoolShard::FetchPage(page_id_t page_id, AccessType type) {
  std::unique_lock lock(latch_);

  bool missed = false;
  frame_id_t fid = kInvalidFrameId;
  for (;;) {
    if (auto it = page_table_.find(page_id); it != page_table_.end()) {
      Frame& f = frames_[it->second];
      if (f.state == FrameState::kLoading) {
        // Another thread is already reading this page. Waiting is what stops two
        // threads issuing the same read, and what stops us holding the latch
        // across someone else's I/O.
        load_waits_.fetch_add(1, std::memory_order_relaxed);
        load_cv_.wait(lock);
        continue;
      }
      ++f.pin_count;
      fid = static_cast<frame_id_t>(it->second);
      replacer_->RecordAccess(fid, type);
      replacer_->SetEvictable(fid, false);
      if (!missed) hits_.fetch_add(1, std::memory_order_relaxed);
      return &f;
    }

    if (!missed) misses_.fetch_add(1, std::memory_order_relaxed);
    missed = true;

    if (!free_list_.empty()) {
      fid = free_list_.back();
      free_list_.pop_back();
      break;
    }
    auto victim = PickVictim();
    if (!victim.has_value()) {
      return Status{StatusCode::kBufferPoolFull,
                    "every frame in this shard is pinned; cannot fetch page " +
                        std::to_string(page_id)};
    }
    fid = *victim;
    if (!frames_[fid].is_dirty) {
      evictions_.fetch_add(1, std::memory_order_relaxed);
      break;
    }

    dirty_evictions_.fetch_add(1, std::memory_order_relaxed);
    // Afterwards the frame is a candidate again, whether or not that worked: it
    // still holds its page.
    SLATE_RETURN_IF_ERROR(FlushFrameLocked(lock, frames_[fid]));
    if (page_table_.count(page_id) != 0) {
      // Somebody else brought the page in during the write. A second copy of it
      // would lose whatever is changed in the first.
      continue;
    }
    if (frames_[fid].pin_count == 0 && !frames_[fid].is_dirty) {
      replacer_->SetEvictable(fid, false);
      evictions_.fetch_add(1, std::memory_order_relaxed);
      break;
    }
  }

  Frame& f = frames_[fid];
  const page_id_t old_page_id = f.page_id;

  // Claim the frame for the new page *before* releasing the latch, marking it
  // kLoading. No other thread can now select it, and anyone asking for this
  // page will block on the condition variable instead of issuing a second read.
  f.StopUnpinnedReads();
  f.spared.store(0, std::memory_order_relaxed);
  if (old_page_id != kInvalidPageId) page_table_.erase(old_page_id);
  page_table_[page_id] = fid;
  f.page_id = page_id;
  f.pin_count = 1;
  f.is_dirty = false;
  f.state = FrameState::kLoading;
  replacer_->SetEvictable(fid, false);

  lock.unlock();
  const Status s = disk_->ReadPage(page_id, f.data);
  lock.lock();

  if (!s.ok()) {
    page_table_.erase(page_id);
    f.page_id = kInvalidPageId;
    f.pin_count = 0;
    f.state = FrameState::kFree;
    replacer_->Remove(fid);
    free_list_.push_back(fid);
    load_cv_.notify_all();
    return s;
  }

  f.state = FrameState::kValid;
  pages_read_.fetch_add(1, std::memory_order_relaxed);
  replacer_->RecordAccess(fid, type);
  load_cv_.notify_all();
  return &f;
}

Result<Frame*> BufferPoolShard::AdoptNewPage(page_id_t page_id) {
  auto fetched = FetchPage(page_id, AccessType::kLookup);
  return fetched;
}

void BufferPoolShard::UnpinPage(Frame* frame, bool is_dirty) {
  std::lock_guard lock(latch_);
  if (frame->pin_count <= 0) return;
  if (is_dirty) frame->is_dirty = true;
  if (--frame->pin_count == 0) {
    const auto fid = static_cast<frame_id_t>(frame - frames_.data());
    replacer_->SetEvictable(fid, true);
  }
}

Status BufferPoolShard::FlushPage(page_id_t page_id) {
  std::unique_lock lock(latch_);
  auto it = page_table_.find(page_id);
  // Somebody else's write of it has to be over before this says that it is.
  while (it != page_table_.end() && frames_[it->second].state == FrameState::kLoading) {
    load_cv_.wait(lock);
    it = page_table_.find(page_id);
  }
  if (it == page_table_.end()) return Status::Ok();
  return FlushFrameLocked(lock, frames_[it->second]);
}

Status BufferPoolShard::FlushAll() {
  std::unique_lock lock(latch_);
  for (Frame& f : frames_) {
    // Likewise: a checkpoint must not get ahead of a page still being written.
    load_cv_.wait(lock, [&] { return f.state != FrameState::kLoading; });
    if (f.state == FrameState::kValid && f.is_dirty) {
      SLATE_RETURN_IF_ERROR(FlushFrameLocked(lock, f));
    }
  }
  return Status::Ok();
}

Status BufferPoolShard::Evict(page_id_t page_id) {
  std::unique_lock lock(latch_);
  auto it = page_table_.find(page_id);
  // Whoever is reading or writing the page is still using its frame.
  while (it != page_table_.end() && frames_[it->second].state == FrameState::kLoading) {
    load_cv_.wait(lock);
    it = page_table_.find(page_id);
  }
  if (it == page_table_.end()) return Status::Ok();

  Frame& f = frames_[it->second];
  if (f.pin_count > 0) {
    return Status::InvalidArgument("cannot drop page " + std::to_string(page_id) +
                                   ": it is pinned " + std::to_string(f.pin_count) + " time(s)");
  }
  f.StopUnpinnedReads();
  f.spared.store(0, std::memory_order_relaxed);
  const auto fid = static_cast<frame_id_t>(it->second);
  page_table_.erase(it);
  replacer_->Remove(fid);
  f.page_id = kInvalidPageId;
  f.is_dirty = false;
  f.state = FrameState::kFree;
  free_list_.push_back(fid);
  return Status::Ok();
}

BufferPoolStats BufferPoolShard::stats() const {
  BufferPoolStats s;
  s.hits            = hits_.load(std::memory_order_relaxed);
  s.misses          = misses_.load(std::memory_order_relaxed);
  s.evictions       = evictions_.load(std::memory_order_relaxed);
  s.dirty_evictions = dirty_evictions_.load(std::memory_order_relaxed);
  s.pages_written   = pages_written_.load(std::memory_order_relaxed);
  s.pages_read      = pages_read_.load(std::memory_order_relaxed);
  s.load_waits      = load_waits_.load(std::memory_order_relaxed);
  return s;
}

size_t BufferPoolShard::pinned_count() const {
  std::lock_guard lock(latch_);
  size_t n = 0;
  for (const Frame& f : frames_) {
    if (f.pin_count > 0) ++n;
  }
  return n;
}

// ---------------------------------------------------------------------------
// PageGuard::Drop -- defined here, where BufferPoolManager is complete
// ---------------------------------------------------------------------------
void PageGuard::Drop() noexcept {
  if (frame_ != nullptr && pool_ != nullptr) {
    pool_->UnpinFrame(frame_, dirty_);
  }
  pool_ = nullptr;
  frame_ = nullptr;
  dirty_ = false;
}

// ---------------------------------------------------------------------------
// BufferPoolManager
// ---------------------------------------------------------------------------
Result<std::unique_ptr<BufferPoolManager>> BufferPoolManager::Create(
    DiskManager* disk, const BufferPoolOptions& options) {
  SLATE_CHECK(disk != nullptr, "buffer pool needs a disk manager");

  size_t total_frames = options.pool_bytes / kPageSize;
  size_t shards = options.num_shards;
  if (shards == 0) {
    // Many more than there are cores, or two threads after different pages still
    // meet at one latch too often. But every shard needs frames to choose from.
    const unsigned hw = std::thread::hardware_concurrency();
    const size_t cores = std::bit_ceil<size_t>(hw == 0 ? 4 : hw);
    constexpr size_t kFramesWorthAShard = 64;
    shards = std::clamp(total_frames / kFramesWorthAShard, cores, cores * 16);
    shards = std::bit_floor(shards);
  }
  shards = std::bit_ceil(shards);

  if (total_frames < shards) total_frames = shards;
  const size_t frames_per_shard = total_frames / shards;
  if (frames_per_shard == 0) {
    return Status::InvalidArgument("buffer pool is too small for the requested shard count");
  }
  total_frames = frames_per_shard * shards;

  auto pool = std::unique_ptr<BufferPoolManager>(new BufferPoolManager());
  pool->disk_ = disk;
  pool->num_frames_ = total_frames;
  pool->shard_mask_ = shards - 1;

  SLATE_ASSIGN_OR_RETURN(pool->slab_, AlignedSlab::Allocate(total_frames * kPageSize));

  // Far more entries than pages worth reading that way.
  pool->unpinned_ = std::vector<std::atomic<Frame*>>(
      std::max<size_t>(std::bit_ceil(total_frames / 4), 64));

  pool->shards_.reserve(shards);
  for (size_t i = 0; i < shards; ++i) {
    auto window = pool->slab_.bytes().subspan(i * frames_per_shard * kPageSize,
                                              frames_per_shard * kPageSize);
    pool->shards_.push_back(
        std::make_unique<BufferPoolShard>(disk, window, frames_per_shard, options));
  }
  return pool;
}

BufferPoolManager::~BufferPoolManager() {
  // Best effort: a destructor cannot report failure, and callers who care
  // should have called FlushAll() themselves.
  (void)FlushAll();
}

BufferPoolShard& BufferPoolManager::ShardFor(page_id_t page_id) const {
  return *shards_[MixPageId(page_id) & shard_mask_];
}

Result<PageGuard> BufferPoolManager::FetchPage(page_id_t page_id, AccessType type) {
  SLATE_ASSIGN_OR_RETURN(Frame* frame, ShardFor(page_id).FetchPage(page_id, type));
  return PageGuard{this, frame};
}

size_t BufferPoolManager::UnpinnedBucket(page_id_t page_id) const noexcept {
  // Other bits than ShardFor uses, though nothing depends on it.
  return (MixPageId(page_id) >> 32) & (unpinned_.size() - kUnpinnedWays);
}

void BufferPoolManager::AllowUnpinnedReads(const ReadPageGuard& guard) {
  Frame* frame = guard.frame();
  const page_id_t page_id = guard.page_id();
  const size_t first = UnpinnedBucket(page_id);

  // Threads doing this at once may overwrite each other's entry. That page is
  // then not found, and comes here again.
  std::atomic<Frame*>* place = nullptr;
  for (size_t i = first; i < first + kUnpinnedWays; ++i) {
    Frame* other = unpinned_[i].load(std::memory_order_acquire);
    if (other == frame) {
      place = &unpinned_[i];
      break;
    }
    if (place == nullptr &&
        (other == nullptr ||
         other->readable_as.load(std::memory_order_relaxed) == kInvalidPageId)) {
      place = &unpinned_[i];
    }
  }
  // Every entry is in use: this page is read the ordinary way.
  if (place == nullptr) return;
  if (place->load(std::memory_order_relaxed) != frame) {
    place->store(frame, std::memory_order_release);
  }
  if (frame->readable_as.load(std::memory_order_relaxed) != page_id) {
    frame->readable_as.store(page_id, std::memory_order_seq_cst);
  }
}

Result<ReadPageGuard> BufferPoolManager::FetchPageRead(page_id_t page_id, AccessType type) {
  SLATE_ASSIGN_OR_RETURN(PageGuard guard, FetchPage(page_id, type));
  return ReadPageGuard{std::move(guard)};
}

Result<WritePageGuard> BufferPoolManager::FetchPageWrite(page_id_t page_id, AccessType type) {
  SLATE_ASSIGN_OR_RETURN(PageGuard guard, FetchPage(page_id, type));
  return WritePageGuard{std::move(guard)};
}

Result<PageGuard> BufferPoolManager::NewPage(PageType type) {
  SLATE_RETURN_IF_ERROR(ReclaimDeletedPages());
  SLATE_ASSIGN_OR_RETURN(const page_id_t page_id, disk_->AllocatePage(type));
  SLATE_ASSIGN_OR_RETURN(Frame* frame, ShardFor(page_id).AdoptNewPage(page_id));
  return PageGuard{this, frame};
}

void BufferPoolManager::UnpinFrame(Frame* frame, bool is_dirty) {
  frame->shard->UnpinPage(frame, is_dirty);
}

Status BufferPoolManager::FlushPage(page_id_t page_id) {
  return ShardFor(page_id).FlushPage(page_id);
}

Status BufferPoolManager::FlushAll() {
  for (auto& shard : shards_) SLATE_RETURN_IF_ERROR(shard->FlushAll());
  return Status::Ok();
}

Status BufferPoolManager::DeletePageAfter(page_id_t page, lsn_t lsn) {
  // Without a log there is only a reader to wait for, if anything.
  if (log_flush_ == nullptr && ShardFor(page).Evict(page).ok()) {
    return disk_->DeallocatePage(page);
  }
  std::lock_guard lock(pending_latch_);
  pending_frees_.push_back(PendingFree{page, lsn});
  return Status::Ok();
}

Status BufferPoolManager::ReclaimDeletedPages() {
  std::vector<PendingFree> ready;
  {
    std::lock_guard lock(pending_latch_);
    if (pending_frees_.empty()) return Status::Ok();
    // An LSN is the record's first byte, so its record is durable once the log
    // is durable past it.
    const lsn_t durable = log_flush_ != nullptr ? log_flush_->GetFlushedLsn()
                                                : std::numeric_limits<lsn_t>::max();
    const auto keep = std::partition(pending_frees_.begin(), pending_frees_.end(),
                                     [&](const PendingFree& f) { return f.lsn >= durable; });
    ready.assign(keep, pending_frees_.end());
    pending_frees_.erase(keep, pending_frees_.end());
  }
  for (size_t i = 0; i < ready.size(); ++i) {
    // A reader may still hold the page. It will let go; try again next time.
    if (ShardFor(ready[i].page).Evict(ready[i].page).ok()) {
      SLATE_RETURN_IF_ERROR(disk_->DeallocatePage(ready[i].page));
    } else {
      SLATE_RETURN_IF_ERROR(DeletePageAfter(ready[i].page, ready[i].lsn));
    }
  }
  return Status::Ok();
}

Status BufferPoolManager::DeletePage(page_id_t page_id) {
  SLATE_RETURN_IF_ERROR(ShardFor(page_id).Evict(page_id));
  return disk_->DeallocatePage(page_id);
}

void BufferPoolManager::set_log(LogFlushInterface* log) {
  log_flush_ = log;
  for (auto& shard : shards_) shard->set_log(log);
}

BufferPoolStats BufferPoolManager::stats() const {
  BufferPoolStats total;
  for (const auto& shard : shards_) {
    const BufferPoolStats s = shard->stats();
    total.hits += s.hits;
    total.misses += s.misses;
    total.evictions += s.evictions;
    total.dirty_evictions += s.dirty_evictions;
    total.pages_written += s.pages_written;
    total.pages_read += s.pages_read;
    total.load_waits += s.load_waits;
  }
  return total;
}

size_t BufferPoolManager::pinned_count() const {
  size_t n = 0;
  for (const auto& shard : shards_) n += shard->pinned_count();
  return n;
}

}  // namespace slate
