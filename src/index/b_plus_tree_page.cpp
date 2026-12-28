#include "b_plus_tree_page.h"

#include "../common/macros.h"

#include <cstring>

namespace slate {
namespace {

constexpr size_t kKeyCountOff = 24;
constexpr size_t kFreePtrOff = 26;
constexpr size_t kNextOff = 28;
constexpr size_t kPrevOff = 32;
constexpr size_t kRightLinkOff = 36;
constexpr size_t kLevelOff = 40;
constexpr size_t kFlagsOff = 42;
constexpr size_t kHighKeyLenOff = 44;

void InitCommon(std::span<std::byte> page, page_id_t page_id, PageType type, uint16_t level) {
  InitializePage(page, page_id, type);
  StoreU16(page.data() + kKeyCountOff, 0);
  StoreU16(page.data() + kFreePtrOff, static_cast<uint16_t>(page.size()));
  StoreU32(page.data() + kNextOff, kInvalidPageId);
  StoreU32(page.data() + kPrevOff, kInvalidPageId);
  StoreU32(page.data() + kRightLinkOff, kInvalidPageId);
  StoreU16(page.data() + kLevelOff, level);
  StoreU16(page.data() + kFlagsOff, 0);
  StoreU32(page.data() + kHighKeyLenOff, 0);
  SealPage(page, page_id);  // header fields were written after InitializePage sealed
}

}  // namespace

// ---------------------------------------------------------------------------
// LeafView
// ---------------------------------------------------------------------------
std::span<const std::byte> LeafView::KeyAt(uint16_t i) const {
  SLATE_CHECK(i < key_count(), "leaf key index out of range");
  const std::byte* slot = SlotAt(i);
  return page_.subspan(LoadU16(slot), LoadU16(slot + 2));
}

RID LeafView::RidAt(uint16_t i) const {
  SLATE_CHECK(i < key_count(), "leaf rid index out of range");
  return RID::Decode(SlotAt(i) + 4);
}

uint16_t LeafView::LowerBound(std::span<const std::byte> key) const {
  uint16_t lo = 0;
  uint16_t hi = key_count();
  while (lo < hi) {
    const uint16_t mid = static_cast<uint16_t>(lo + (hi - lo) / 2);
    if (CompareKeys(KeyAt(mid), key) < 0) {
      lo = static_cast<uint16_t>(mid + 1);
    } else {
      hi = mid;
    }
  }
  return lo;
}

uint16_t LeafView::Find(std::span<const std::byte> key) const {
  const uint16_t i = LowerBound(key);
  if (i < key_count() && CompareKeys(KeyAt(i), key) == 0) return i;
  return key_count();
}

size_t LeafView::UsedBytes() const {
  return static_cast<size_t>(key_count()) * kLeafSlotSize + (page_.size() - free_ptr());
}
size_t LeafView::FreeBytes() const {
  const size_t dir_end = kNodeHeaderSize + static_cast<size_t>(key_count()) * kLeafSlotSize;
  return free_ptr() > dir_end ? free_ptr() - dir_end : 0;
}

std::vector<LeafEntry> LeafView::ExtractAll() const {
  std::vector<LeafEntry> out;
  const uint16_t n = key_count();
  out.reserve(n);
  for (uint16_t i = 0; i < n; ++i) {
    const auto key = KeyAt(i);
    out.push_back(LeafEntry{EncodedKey(key.begin(), key.end()), RidAt(i)});
  }
  return out;
}

// ---------------------------------------------------------------------------
// LeafPage
// ---------------------------------------------------------------------------
void LeafPage::Initialize(std::span<std::byte> page, page_id_t page_id) {
  InitCommon(page, page_id, PageType::kBTreeLeaf, /*level=*/0);
}

Status LeafPage::Insert(std::span<const std::byte> key, RID rid) {
  const size_t needed = key.size() + kLeafSlotSize;
  if (FreeBytes() < needed) {
    return Status::OutOfRange("leaf is full: needs " + std::to_string(needed) + ", has " +
                              std::to_string(FreeBytes()));
  }
  const uint16_t at = LowerBound(key);
  const uint16_t n = key_count();

  // Shift the slot directory right by one to open a gap at `at`. Key bytes stay
  // where they are; only the directory is ordered.
  std::byte* dir = mutable_page_.data() + kNodeHeaderSize;
  if (at < n) {
    std::memmove(dir + static_cast<size_t>(at + 1) * kLeafSlotSize,
                 dir + static_cast<size_t>(at) * kLeafSlotSize,
                 static_cast<size_t>(n - at) * kLeafSlotSize);
  }
  const auto offset = static_cast<uint16_t>(free_ptr() - key.size());
  std::memcpy(mutable_page_.data() + offset, key.data(), key.size());
  StoreU16(mutable_page_.data() + kFreePtrOff, offset);

  std::byte* slot = dir + static_cast<size_t>(at) * kLeafSlotSize;
  StoreU16(slot, offset);
  StoreU16(slot + 2, static_cast<uint16_t>(key.size()));
  rid.Encode(slot + 4);
  StoreU16(mutable_page_.data() + kKeyCountOff, static_cast<uint16_t>(n + 1));
  return Status::Ok();
}

Status LeafPage::RemoveAt(uint16_t index) {
  const uint16_t n = key_count();
  if (index >= n) return Status::OutOfRange("leaf remove index out of range");
  std::byte* dir = mutable_page_.data() + kNodeHeaderSize;
  if (index + 1 < n) {
    std::memmove(dir + static_cast<size_t>(index) * kLeafSlotSize,
                 dir + static_cast<size_t>(index + 1) * kLeafSlotSize,
                 static_cast<size_t>(n - index - 1) * kLeafSlotSize);
  }
  StoreU16(mutable_page_.data() + kKeyCountOff, static_cast<uint16_t>(n - 1));
  // The removed key's bytes are now garbage in the data region; LoadAll
  // reclaims them the next time the node is rebuilt.
  return Status::Ok();
}

Status LeafPage::LoadAll(std::span<const LeafEntry> entries) {
  size_t needed = 0;
  for (const LeafEntry& e : entries) needed += e.key.size() + kLeafSlotSize;
  if (needed > kNodeUsableBytes) {
    return Status::OutOfRange("entries do not fit in one leaf");
  }
  StoreU16(mutable_page_.data() + kKeyCountOff, 0);
  StoreU16(mutable_page_.data() + kFreePtrOff, static_cast<uint16_t>(mutable_page_.size()));
  for (const LeafEntry& e : entries) {
    SLATE_RETURN_IF_ERROR(Insert(e.key, e.rid));
  }
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// InternalView
// ---------------------------------------------------------------------------
std::span<const std::byte> InternalView::KeyAt(uint16_t i) const {
  SLATE_CHECK(i >= 1 && i < child_count(), "internal key index out of range");
  const std::byte* slot = SlotAt(i);
  return page_.subspan(LoadU16(slot), LoadU16(slot + 2));
}

page_id_t InternalView::ChildAt(uint16_t i) const {
  SLATE_CHECK(i < child_count(), "internal child index out of range");
  return LoadU32(SlotAt(i) + 4);
}

uint16_t InternalView::FindChildIndex(std::span<const std::byte> key) const {
  // Largest i >= 1 with key[i] <= target, else child 0.
  uint16_t lo = 1;
  uint16_t hi = child_count();
  while (lo < hi) {
    const uint16_t mid = static_cast<uint16_t>(lo + (hi - lo) / 2);
    if (CompareKeys(KeyAt(mid), key) <= 0) {
      lo = static_cast<uint16_t>(mid + 1);
    } else {
      hi = mid;
    }
  }
  return static_cast<uint16_t>(lo - 1);
}

size_t InternalView::UsedBytes() const {
  return static_cast<size_t>(child_count()) * kInternalSlotSize + (page_.size() - free_ptr());
}
size_t InternalView::FreeBytes() const {
  const size_t dir_end =
      kNodeHeaderSize + static_cast<size_t>(child_count()) * kInternalSlotSize;
  return free_ptr() > dir_end ? free_ptr() - dir_end : 0;
}

std::vector<InternalEntry> InternalView::ExtractAll() const {
  std::vector<InternalEntry> out;
  const uint16_t n = child_count();
  out.reserve(n);
  for (uint16_t i = 0; i < n; ++i) {
    InternalEntry e;
    e.child = ChildAt(i);
    if (i >= 1) {
      const auto key = KeyAt(i);
      e.key.assign(key.begin(), key.end());
    }
    out.push_back(std::move(e));
  }
  return out;
}

// ---------------------------------------------------------------------------
// InternalPage
// ---------------------------------------------------------------------------
void InternalPage::Initialize(std::span<std::byte> page, page_id_t page_id, uint16_t level) {
  SLATE_CHECK(level > 0, "an internal node must have level >= 1");
  InitCommon(page, page_id, PageType::kBTreeInternal, level);
}

Status InternalPage::InitRoot(page_id_t left, std::span<const std::byte> separator,
                             page_id_t right) {
  std::vector<InternalEntry> entries;
  entries.push_back(InternalEntry{EncodedKey{}, left});
  entries.push_back(InternalEntry{EncodedKey(separator.begin(), separator.end()), right});
  return LoadAll(entries);
}

Status InternalPage::InsertChild(std::span<const std::byte> separator, page_id_t child) {
  const size_t needed = separator.size() + kInternalSlotSize;
  if (FreeBytes() < needed) {
    return Status::OutOfRange("internal node is full");
  }
  // The new child goes immediately right of the subtree the separator splits.
  const uint16_t at = static_cast<uint16_t>(FindChildIndex(separator) + 1);
  const uint16_t n = child_count();

  std::byte* dir = mutable_page_.data() + kNodeHeaderSize;
  if (at < n) {
    std::memmove(dir + static_cast<size_t>(at + 1) * kInternalSlotSize,
                 dir + static_cast<size_t>(at) * kInternalSlotSize,
                 static_cast<size_t>(n - at) * kInternalSlotSize);
  }
  const auto offset = static_cast<uint16_t>(free_ptr() - separator.size());
  std::memcpy(mutable_page_.data() + offset, separator.data(), separator.size());
  StoreU16(mutable_page_.data() + kFreePtrOff, offset);

  std::byte* slot = dir + static_cast<size_t>(at) * kInternalSlotSize;
  StoreU16(slot, offset);
  StoreU16(slot + 2, static_cast<uint16_t>(separator.size()));
  StoreU32(slot + 4, child);
  StoreU16(mutable_page_.data() + kKeyCountOff, static_cast<uint16_t>(n + 1));
  return Status::Ok();
}

Status InternalPage::RemoveAt(uint16_t index) {
  const uint16_t n = child_count();
  if (index >= n) return Status::OutOfRange("internal remove index out of range");
  std::byte* dir = mutable_page_.data() + kNodeHeaderSize;
  if (index + 1 < n) {
    std::memmove(dir + static_cast<size_t>(index) * kInternalSlotSize,
                 dir + static_cast<size_t>(index + 1) * kInternalSlotSize,
                 static_cast<size_t>(n - index - 1) * kInternalSlotSize);
  }
  StoreU16(mutable_page_.data() + kKeyCountOff, static_cast<uint16_t>(n - 1));
  return Status::Ok();
}

Status InternalPage::LoadAll(std::span<const InternalEntry> entries) {
  size_t needed = 0;
  for (const InternalEntry& e : entries) needed += e.key.size() + kInternalSlotSize;
  if (needed > kNodeUsableBytes) {
    return Status::OutOfRange("entries do not fit in one internal node");
  }
  StoreU16(mutable_page_.data() + kKeyCountOff, 0);
  StoreU16(mutable_page_.data() + kFreePtrOff, static_cast<uint16_t>(mutable_page_.size()));

  // Written directly rather than through InsertChild, because the leftmost
  // entry has no separator and so has no defined insertion position.
  std::byte* dir = mutable_page_.data() + kNodeHeaderSize;
  uint16_t free = static_cast<uint16_t>(mutable_page_.size());
  for (size_t i = 0; i < entries.size(); ++i) {
    const InternalEntry& e = entries[i];
    uint16_t offset = free;
    if (!e.key.empty()) {
      offset = static_cast<uint16_t>(free - e.key.size());
      std::memcpy(mutable_page_.data() + offset, e.key.data(), e.key.size());
      free = offset;
    }
    std::byte* slot = dir + i * kInternalSlotSize;
    StoreU16(slot, offset);
    StoreU16(slot + 2, static_cast<uint16_t>(e.key.size()));
    StoreU32(slot + 4, e.child);
  }
  StoreU16(mutable_page_.data() + kFreePtrOff, free);
  StoreU16(mutable_page_.data() + kKeyCountOff, static_cast<uint16_t>(entries.size()));
  return Status::Ok();
}

}  // namespace slate
