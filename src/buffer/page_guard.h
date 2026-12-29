// RAII handles for pinned pages.
//
// A pin is a paired operation, and every paired operation in this codebase is
// owned by a guard. A leaked pin does not fail where it happens: it surfaces
// hours later as "buffer pool full, no evictable frame", with a stack trace
// pointing at an innocent caller. Making the pin un-leakable removes the whole
// bug class rather than making it easier to debug.
//
// Nothing outside the buffer pool's own tests should ever call FetchPage /
// UnpinPage directly.
#pragma once

#include <slate/config.h>

#include "frame.h"

#include <span>
#include <utility>

namespace slate {

class BufferPoolManager;

// Pins a page. Does not latch it -- use ReadPageGuard / WritePageGuard when
// the contents are actually being read or written concurrently.
class PageGuard {
 public:
  PageGuard() = default;
  PageGuard(BufferPoolManager* pool, Frame* frame) : pool_(pool), frame_(frame) {}
  ~PageGuard() { Drop(); }

  PageGuard(PageGuard&& other) noexcept
      : pool_(std::exchange(other.pool_, nullptr)),
        frame_(std::exchange(other.frame_, nullptr)),
        dirty_(std::exchange(other.dirty_, false)) {}

  PageGuard& operator=(PageGuard&& other) noexcept {
    if (this != &other) {
      Drop();
      pool_ = std::exchange(other.pool_, nullptr);
      frame_ = std::exchange(other.frame_, nullptr);
      dirty_ = std::exchange(other.dirty_, false);
    }
    return *this;
  }

  PageGuard(const PageGuard&) = delete;
  PageGuard& operator=(const PageGuard&) = delete;

  [[nodiscard]] bool valid() const noexcept { return frame_ != nullptr; }
  [[nodiscard]] page_id_t page_id() const noexcept {
    return frame_ ? frame_->page_id : kInvalidPageId;
  }

  [[nodiscard]] std::span<const std::byte> data() const noexcept { return frame_->data; }

  // Requesting mutable bytes *is* the declaration that the page changed, so
  // the dirty bit is set here rather than relying on the caller to remember.
  [[nodiscard]] std::span<std::byte> mutable_data() noexcept {
    dirty_ = true;
    return frame_->data;
  }

  void MarkDirty() noexcept { dirty_ = true; }

  // Release early. Safe to call more than once.
  void Drop() noexcept;

  [[nodiscard]] Frame* frame() const noexcept { return frame_; }

 private:
  BufferPoolManager* pool_ = nullptr;
  Frame* frame_ = nullptr;
  bool dirty_ = false;
};

// Pin + shared latch on the page contents.
class ReadPageGuard {
 public:
  ReadPageGuard() = default;
  explicit ReadPageGuard(PageGuard guard) : guard_(std::move(guard)) {
    if (guard_.valid()) guard_.frame()->latch.lock_shared();
  }
  ~ReadPageGuard() { Drop(); }

  ReadPageGuard(ReadPageGuard&&) noexcept = default;
  ReadPageGuard& operator=(ReadPageGuard&& other) noexcept {
    if (this != &other) {
      Drop();
      guard_ = std::move(other.guard_);
    }
    return *this;
  }
  ReadPageGuard(const ReadPageGuard&) = delete;
  ReadPageGuard& operator=(const ReadPageGuard&) = delete;

  [[nodiscard]] bool valid() const noexcept { return guard_.valid(); }
  [[nodiscard]] page_id_t page_id() const noexcept { return guard_.page_id(); }
  [[nodiscard]] std::span<const std::byte> data() const noexcept { return guard_.data(); }
  [[nodiscard]] Frame* frame() const noexcept { return guard_.frame(); }

  void Drop() noexcept {
    if (guard_.valid()) {
      guard_.frame()->latch.unlock_shared();
      guard_.Drop();
    }
  }

 private:
  PageGuard guard_;
};

// Pin + exclusive latch on the page contents. Marks the page dirty on release,
// because taking a write latch is a statement of intent to modify.
class WritePageGuard {
 public:
  WritePageGuard() = default;
  explicit WritePageGuard(PageGuard guard) : guard_(std::move(guard)) {
    if (!guard_.valid()) return;
    guard_.frame()->latch.lock();
    guard_.frame()->StopUnpinnedReads();
  }
  ~WritePageGuard() { Drop(); }

  WritePageGuard(WritePageGuard&&) noexcept = default;
  WritePageGuard& operator=(WritePageGuard&& other) noexcept {
    if (this != &other) {
      Drop();
      guard_ = std::move(other.guard_);
    }
    return *this;
  }
  WritePageGuard(const WritePageGuard&) = delete;
  WritePageGuard& operator=(const WritePageGuard&) = delete;

  [[nodiscard]] bool valid() const noexcept { return guard_.valid(); }
  [[nodiscard]] page_id_t page_id() const noexcept { return guard_.page_id(); }
  [[nodiscard]] std::span<const std::byte> data() const noexcept { return guard_.data(); }
  [[nodiscard]] std::span<std::byte> mutable_data() noexcept { return guard_.mutable_data(); }
  void MarkDirty() noexcept { guard_.MarkDirty(); }

  void Drop() noexcept {
    if (guard_.valid()) {
      guard_.frame()->latch.unlock();
      guard_.Drop();
    }
  }

 private:
  PageGuard guard_;
};

}  // namespace slate
