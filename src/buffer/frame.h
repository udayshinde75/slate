#pragma once

#include <slate/config.h>

#include <cstddef>
#include <shared_mutex>
#include <span>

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
struct Frame {
  std::span<std::byte> data;                  // a window into the pool's slab
  page_id_t page_id = kInvalidPageId;
  int32_t pin_count = 0;
  bool is_dirty = false;
  FrameState state = FrameState::kFree;
  std::shared_mutex latch;                    // page contents
  BufferPoolShard* shard = nullptr;           // owner, for O(1) unpin

  Frame() = default;
  Frame(const Frame&) = delete;
  Frame& operator=(const Frame&) = delete;
};

}  // namespace slate
