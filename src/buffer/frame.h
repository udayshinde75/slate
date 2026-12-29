#pragma once

#include <slate/config.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <shared_mutex>
#include <span>

#include "read_marks.h"

namespace slate {

class BufferPoolShard;

enum class FrameState : uint8_t {
  kFree,     // holds no page; on the shard's free list
  kLoading,  // a thread is reading this page from disk; others must wait
  kValid,    // holds a readable page
};

// A slot in the buffer pool.
//
// Two independent locks are involved and conflating them is the classic bug:
//   * the SHARD LATCH protects this struct's metadata (page_id, pin_count,
//     state) and the shard's page table
//   * `latch` below protects the page CONTENTS and is held by readers and
//     writers of the data, never by the pool's bookkeeping
//
// The third way in is to read without either, which only BufferPoolManager::
// TryReadUnpinned does. `readable_as` is what makes that safe. A reader notes the
// frame in its ReadMark and then looks here again; whoever wants to change or
// reuse the frame clears it and then waits until no mark names the frame. Both
// write before they look, so one of them always sees the other.
struct Frame {
  // Read by every thread and seldom written, so kept apart from what follows.
  alignas(128) std::span<std::byte> data;     // a window into the pool's slab
  // The page that may be read that way, if any. Set by someone holding a pin and
  // the shared latch, cleared by whoever holds the exclusive latch or evicts it.
  std::atomic<page_id_t> readable_as{kInvalidPageId};
  // The replacer does not hear of such reads. Each sets this to kSpared, and that
  // is how many times the frame is then passed over when a victim is wanted.
  std::atomic<uint8_t> spared{0};
  static constexpr uint8_t kSpared = 4;

  alignas(128) page_id_t page_id = kInvalidPageId;
  int32_t pin_count = 0;
  bool is_dirty = false;
  FrameState state = FrameState::kFree;
  std::shared_mutex latch;                    // page contents
  BufferPoolShard* shard = nullptr;           // owner, for O(1) unpin

  Frame() = default;
  Frame(const Frame&) = delete;
  Frame& operator=(const Frame&) = delete;

  // Ends reading without a pin, and waits for those who are at it.
  void StopUnpinnedReads() noexcept {
    if (readable_as.load(std::memory_order_relaxed) == kInvalidPageId) return;
    readable_as.store(kInvalidPageId, std::memory_order_seq_cst);
    ReadMarks::WaitUntilUnread(this);
  }
};

}  // namespace slate
