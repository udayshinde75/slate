// Bump ("arena") allocator.
//
// ASTs and query plans are allocate-many / free-all-at-once, which is the
// textbook case for an arena: allocation is a pointer bump, teardown is a
// handful of free() calls, and every node pointer is a plain T* with no
// refcount traffic. See docs/design/03 section 2.2.
#pragma once

#include <slate/config.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>

namespace slate {

class Arena {
 public:
  static constexpr size_t kDefaultBlockSize = 4096;
  static constexpr size_t kMaxBlockSize = 1u << 20;

  explicit Arena(size_t first_block_size = kDefaultBlockSize);
  ~Arena() = default;

  Arena(const Arena&) = delete;
  Arena& operator=(const Arena&) = delete;
  Arena(Arena&&) noexcept = default;
  Arena& operator=(Arena&&) noexcept = default;

  // Raw allocation. `alignment` must be a power of two.
  void* Allocate(size_t bytes, size_t alignment = alignof(std::max_align_t));

  // Construct a T in the arena. T must be trivially destructible: the arena
  // never runs destructors, it just drops the memory. Enforced at compile
  // time so the rule cannot be violated by accident.
  template <typename T, typename... Args>
  T* Make(Args&&... args) {
    static_assert(std::is_trivially_destructible_v<T>,
                  "arena-allocated types must be trivially destructible; use an "
                  "arena-allocated span instead of a std::vector member");
    void* mem = Allocate(sizeof(T), alignof(T));
    return new (mem) T(std::forward<Args>(args)...);
  }

  template <typename T>
  std::span<T> MakeArray(size_t count) {
    static_assert(std::is_trivially_destructible_v<T>);
    if (count == 0) return {};
    T* mem = static_cast<T*>(Allocate(sizeof(T) * count, alignof(T)));
    for (size_t i = 0; i < count; ++i) new (mem + i) T();
    return {mem, count};
  }

  // Copy a string into the arena. The returned view is valid until Reset().
  // This is how the parser keeps identifiers alive without allocating.
  std::string_view CopyString(std::string_view s);

  // Drop everything, retaining the first block so the common
  // parse -> plan -> reset cycle does not re-acquire memory each time.
  void Reset();

  [[nodiscard]] size_t BytesUsed() const noexcept { return bytes_used_; }
  [[nodiscard]] size_t BytesAllocated() const noexcept { return bytes_allocated_; }
  [[nodiscard]] size_t BlockCount() const noexcept { return blocks_.size(); }

 private:
  void AddBlock(size_t min_bytes);

  struct Block {
    std::unique_ptr<std::byte[]> data;
    size_t size;
  };

  std::vector<Block> blocks_;
  std::byte* cursor_ = nullptr;
  size_t remaining_ = 0;
  size_t next_block_size_;
  size_t bytes_used_ = 0;       // handed out to callers
  size_t bytes_allocated_ = 0;  // acquired from the system
};

}  // namespace slate
