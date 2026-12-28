#include "arena.h"

#include "macros.h"

#include <algorithm>
#include <bit>
#include <cstring>

namespace slate {

Arena::Arena(size_t first_block_size)
    : next_block_size_(std::max<size_t>(first_block_size, 64)) {}

void Arena::AddBlock(size_t min_bytes) {
  const size_t size = std::max(min_bytes, next_block_size_);
  blocks_.push_back(Block{std::make_unique<std::byte[]>(size), size});
  cursor_ = blocks_.back().data.get();
  remaining_ = size;
  bytes_allocated_ += size;
  // Geometric growth, capped: large ASTs stop paying per-block overhead, but a
  // single huge block never gets requested for a long-lived arena.
  next_block_size_ = std::min(next_block_size_ * 2, kMaxBlockSize);
}

void* Arena::Allocate(size_t bytes, size_t alignment) {
  SLATE_ASSERT(std::has_single_bit(alignment), "alignment must be a power of two");
  if (bytes == 0) bytes = 1;

  // Align the cursor up. Done with uintptr_t arithmetic rather than
  // std::align so the fast path stays a couple of instructions.
  auto addr = reinterpret_cast<uintptr_t>(cursor_);
  const uintptr_t aligned = (addr + (alignment - 1)) & ~(static_cast<uintptr_t>(alignment) - 1);
  const size_t padding = static_cast<size_t>(aligned - addr);

  if (SLATE_UNLIKELY(cursor_ == nullptr || padding + bytes > remaining_)) {
    AddBlock(bytes + alignment);
    addr = reinterpret_cast<uintptr_t>(cursor_);
    const uintptr_t a2 = (addr + (alignment - 1)) & ~(static_cast<uintptr_t>(alignment) - 1);
    const size_t pad2 = static_cast<size_t>(a2 - addr);
    cursor_ = reinterpret_cast<std::byte*>(a2);
    remaining_ -= pad2 + bytes;
    bytes_used_ += bytes;
    std::byte* out = cursor_;
    cursor_ += bytes;
    return out;
  }

  cursor_ = reinterpret_cast<std::byte*>(aligned);
  remaining_ -= padding + bytes;
  bytes_used_ += bytes;
  std::byte* out = cursor_;
  cursor_ += bytes;
  return out;
}

std::string_view Arena::CopyString(std::string_view s) {
  if (s.empty()) return {};
  char* mem = static_cast<char*>(Allocate(s.size(), alignof(char)));
  std::memcpy(mem, s.data(), s.size());
  return {mem, s.size()};
}

void Arena::Reset() {
  if (blocks_.empty()) {
    cursor_ = nullptr;
    remaining_ = 0;
  } else {
    blocks_.resize(1);
    cursor_ = blocks_[0].data.get();
    remaining_ = blocks_[0].size;
    bytes_allocated_ = blocks_[0].size;
  }
  bytes_used_ = 0;
}

}  // namespace slate
