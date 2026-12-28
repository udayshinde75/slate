// B+ tree node layouts.
//
// Both node kinds use a slotted layout -- fixed-size slot directory growing
// forward, variable-length key bytes growing backward -- for the same reason
// heap pages do: it supports variable-length keys without relocating anything,
// and one free-space number decides whether an entry fits.
//
//   offset size  field
//     0     24   PageHeader
//    24      2   key_count
//    26      2   free_ptr       (key bytes grow down from page end)
//    28      4   next_page_id   leaf sibling chain, for range scans
//    32      4   prev_page_id   leaf
//    36      4   right_link     RESERVED for the B-link tree in phase 8
//    40      2   level          0 = leaf, >0 = internal
//    42      2   flags
//    44      4   high_key_len   RESERVED for the B-link tree in phase 8
//    48    ...   slot directory
//
// right_link and high_key_len are reserved now, unused until phase 8. A B-link
// tree lets a split publish its new sibling before the parent knows about it,
// which is what removes the deadlock-prone "latch the parent while splitting"
// pattern. Adding two fields to the node header later would mean rewriting
// every index page in every existing database; reserving them costs 8 bytes.
//
// LEAF slot     (10 bytes): key_off u16, key_len u16, rid 6 bytes
// INTERNAL slot  (8 bytes): key_off u16, key_len u16, child u32
//
// An internal node with n keys has n+1 children, stored as n+1 slots where
// slot[0]'s key is unused -- the leftmost child has no separator above it.
// Invariant: every key in child[i] lies in [key[i], key[i+1]).
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../storage/page/page_layout.h"
#include "../storage/tuple/tuple.h"
#include "key_codec.h"

#include <span>
#include <utility>
#include <vector>

namespace slate {

inline constexpr size_t kNodeHeaderSize = 48;
inline constexpr size_t kLeafSlotSize = 10;
inline constexpr size_t kInternalSlotSize = 8;
inline constexpr size_t kNodeUsableBytes = kPageSize - kNodeHeaderSize;

struct LeafEntry {
  EncodedKey key;
  RID rid;
};
struct InternalEntry {
  EncodedKey key;  // empty for the leftmost child
  page_id_t child = kInvalidPageId;
};

// Common read-only accessors over either node kind.
class NodeView {
 public:
  explicit NodeView(std::span<const std::byte> page) : page_(page) {}

  [[nodiscard]] uint16_t key_count() const noexcept { return LoadU16(page_.data() + 24); }
  [[nodiscard]] uint16_t free_ptr() const noexcept { return LoadU16(page_.data() + 26); }
  [[nodiscard]] page_id_t next_page() const noexcept { return LoadU32(page_.data() + 28); }
  [[nodiscard]] page_id_t prev_page() const noexcept { return LoadU32(page_.data() + 32); }
  [[nodiscard]] uint16_t level() const noexcept { return LoadU16(page_.data() + 40); }
  [[nodiscard]] bool is_leaf() const noexcept { return level() == 0; }

 protected:
  [[nodiscard]] size_t slot_size() const noexcept {
    return is_leaf() ? kLeafSlotSize : kInternalSlotSize;
  }
  [[nodiscard]] const std::byte* SlotAt(uint16_t i) const noexcept {
    return page_.data() + kNodeHeaderSize + static_cast<size_t>(i) * slot_size();
  }
  std::span<const std::byte> page_;
};

// ---------------------------------------------------------------------------
// Leaf
// ---------------------------------------------------------------------------
class LeafView : public NodeView {
 public:
  explicit LeafView(std::span<const std::byte> page) : NodeView(page) {}

  [[nodiscard]] std::span<const std::byte> KeyAt(uint16_t i) const;
  [[nodiscard]] RID RidAt(uint16_t i) const;

  // Index of the first entry whose key is >= `key`; key_count() if none.
  [[nodiscard]] uint16_t LowerBound(std::span<const std::byte> key) const;
  // Exact match, or key_count() if absent.
  [[nodiscard]] uint16_t Find(std::span<const std::byte> key) const;

  [[nodiscard]] size_t UsedBytes() const;
  [[nodiscard]] size_t FreeBytes() const;
  [[nodiscard]] bool IsUnderfull() const { return UsedBytes() * 2 < kNodeUsableBytes; }

  [[nodiscard]] std::vector<LeafEntry> ExtractAll() const;
};

class LeafPage : public LeafView {
 public:
  static void Initialize(std::span<std::byte> page, page_id_t page_id);

  explicit LeafPage(std::span<std::byte> page) : LeafView(page), mutable_page_(page) {}

  // kOutOfRange when the entry does not fit -- the caller must split.
  Status Insert(std::span<const std::byte> key, RID rid);
  Status RemoveAt(uint16_t index);

  // Rebuild from scratch. Splits, merges and borrows all go through this: it
  // costs one pass over the entries (rare operations) and makes the compaction
  // arithmetic impossible to get wrong.
  Status LoadAll(std::span<const LeafEntry> entries);

  void set_next_page(page_id_t p) noexcept { StoreU32(mutable_page_.data() + 28, p); }
  void set_prev_page(page_id_t p) noexcept { StoreU32(mutable_page_.data() + 32, p); }

 private:
  std::span<std::byte> mutable_page_;
};

// ---------------------------------------------------------------------------
// Internal
// ---------------------------------------------------------------------------
class InternalView : public NodeView {
 public:
  explicit InternalView(std::span<const std::byte> page) : NodeView(page) {}

  // Slot count is children; keys are slots 1..child_count-1.
  [[nodiscard]] uint16_t child_count() const noexcept { return key_count(); }
  [[nodiscard]] std::span<const std::byte> KeyAt(uint16_t i) const;  // i >= 1
  [[nodiscard]] page_id_t ChildAt(uint16_t i) const;

  // Index of the child subtree that must contain `key`.
  [[nodiscard]] uint16_t FindChildIndex(std::span<const std::byte> key) const;

  [[nodiscard]] size_t UsedBytes() const;
  [[nodiscard]] size_t FreeBytes() const;
  [[nodiscard]] bool IsUnderfull() const {
    return child_count() < 2 || UsedBytes() * 2 < kNodeUsableBytes;
  }

  [[nodiscard]] std::vector<InternalEntry> ExtractAll() const;
};

class InternalPage : public InternalView {
 public:
  static void Initialize(std::span<std::byte> page, page_id_t page_id, uint16_t level);

  explicit InternalPage(std::span<std::byte> page)
      : InternalView(page), mutable_page_(page) {}

  // Two children and the separator between them: the shape of a fresh root.
  Status InitRoot(page_id_t left, std::span<const std::byte> separator, page_id_t right);

  Status InsertChild(std::span<const std::byte> separator, page_id_t child);
  Status RemoveAt(uint16_t index);
  Status LoadAll(std::span<const InternalEntry> entries);

 private:
  std::span<std::byte> mutable_page_;
};

}  // namespace slate
