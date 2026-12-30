#include "slotted_page.h"

#include "../../common/macros.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace slate {
namespace {

constexpr size_t kSlotCountOffset = 24;
constexpr size_t kFreePtrOffset = 26;
constexpr size_t kNextPageOffset = 28;
constexpr size_t kReservedOffset = 32;

}  // namespace

const char* SlotStateName(SlotState s) noexcept {
  switch (s) {
    case SlotState::kEmpty:     return "empty";
    case SlotState::kNormal:    return "normal";
    case SlotState::kTombstone: return "tombstone";
    case SlotState::kForwarded: return "forwarded";
  }
  return "unknown";
}

// ---------------------------------------------------------------------------
// ConstSlottedPage
// ---------------------------------------------------------------------------
SlotState ConstSlottedPage::State(slot_id_t slot) const {
  SLATE_CHECK(slot < slot_count(), "slot index out of range");
  const uint16_t packed = LoadU16(SlotAt(slot) + 2);
  return static_cast<SlotState>(packed >> kSlotStateShift);
}

uint16_t ConstSlottedPage::Length(slot_id_t slot) const {
  SLATE_CHECK(slot < slot_count(), "slot index out of range");
  return LoadU16(SlotAt(slot) + 2) & kSlotLengthMask;
}

Result<std::span<const std::byte>> ConstSlottedPage::Get(slot_id_t slot) const {
  if (slot >= slot_count()) return Status::OutOfRange("no slot " + std::to_string(slot));
  const SlotState state = State(slot);
  if (state == SlotState::kEmpty)     return Status::NotFound("slot is empty");
  if (state == SlotState::kTombstone) return Status::NotFound("slot is deleted");

  const uint16_t offset = LoadU16(SlotAt(slot));
  const uint16_t length = Length(slot);
  if (static_cast<size_t>(offset) + length > page_.size()) {
    return Status::Corruption("slot " + std::to_string(slot) + " points outside the page");
  }
  return page_.subspan(offset, length);
}

Result<RID> ConstSlottedPage::Forward(slot_id_t slot) const {
  if (slot >= slot_count()) return Status::OutOfRange("no slot " + std::to_string(slot));
  if (State(slot) != SlotState::kForwarded) {
    return Status::InvalidArgument("slot " + std::to_string(slot) + " is not forwarded");
  }
  const uint16_t offset = LoadU16(SlotAt(slot));
  if (static_cast<size_t>(offset) + RID::kEncodedSize > page_.size()) {
    return Status::Corruption("forwarded slot points outside the page");
  }
  return RID::Decode(page_.data() + offset);
}

uint16_t ConstSlottedPage::ContiguousFreeSpace() const noexcept {
  const size_t dir_end = kSlotArrayOffset + static_cast<size_t>(slot_count()) * kSlotSize;
  const uint16_t fp = free_ptr();
  return fp > dir_end ? static_cast<uint16_t>(fp - dir_end) : 0;
}

uint16_t ConstSlottedPage::FreeSpaceForNewTuple() const noexcept {
  const uint16_t contiguous = ContiguousFreeSpace();
  // An appended tuple also costs a slot; a reused empty slot does not. Report
  // the pessimistic figure so callers never over-commit.
  return contiguous > kSlotSize ? static_cast<uint16_t>(contiguous - kSlotSize) : 0;
}

uint16_t ConstSlottedPage::FragmentedBytes() const {
  size_t live = 0;
  const uint16_t n = slot_count();
  for (slot_id_t s = 0; s < n; ++s) {
    const SlotState st = State(s);
    if (st == SlotState::kNormal || st == SlotState::kForwarded) live += Length(s);
  }
  const size_t used_region = page_.size() - free_ptr();
  return static_cast<uint16_t>(used_region - live);
}

uint16_t ConstSlottedPage::LiveCount() const {
  uint16_t live = 0;
  const uint16_t n = slot_count();
  for (slot_id_t s = 0; s < n; ++s) {
    const SlotState st = State(s);
    if (st == SlotState::kNormal || st == SlotState::kForwarded) ++live;
  }
  return live;
}

Status ConstSlottedPage::Validate() const {
  if (page_.size() != kPageSize) return Status::Corruption("slotted page has the wrong size");

  const uint16_t n = slot_count();
  const size_t dir_end = kSlotArrayOffset + static_cast<size_t>(n) * kSlotSize;
  const uint16_t fp = free_ptr();

  if (dir_end > page_.size()) {
    return Status::Corruption("slot directory of " + std::to_string(n) +
                              " slots overruns the page");
  }
  if (fp > page_.size()) return Status::Corruption("free_ptr past the end of the page");
  if (fp < dir_end) {
    return Status::Corruption("free_ptr " + std::to_string(fp) +
                              " overlaps the slot directory ending at " + std::to_string(dir_end));
  }

  // Collect live extents and prove they neither escape the payload region nor
  // overlap one another.
  std::vector<std::pair<uint16_t, uint16_t>> extents;
  extents.reserve(n);
  for (slot_id_t s = 0; s < n; ++s) {
    const SlotState st = State(s);
    if (st == SlotState::kEmpty || st == SlotState::kTombstone) continue;
    const uint16_t off = LoadU16(SlotAt(s));
    const uint16_t len = Length(s);
    if (off < fp) {
      return Status::Corruption("slot " + std::to_string(s) + " payload at " +
                                std::to_string(off) + " precedes free_ptr " + std::to_string(fp));
    }
    if (static_cast<size_t>(off) + len > page_.size()) {
      return Status::Corruption("slot " + std::to_string(s) + " payload overruns the page");
    }
    if (st == SlotState::kForwarded && len != RID::kEncodedSize) {
      return Status::Corruption("forwarded slot " + std::to_string(s) + " has length " +
                                std::to_string(len));
    }
    extents.emplace_back(off, len);
  }
  std::sort(extents.begin(), extents.end());
  for (size_t i = 1; i < extents.size(); ++i) {
    if (extents[i - 1].first + extents[i - 1].second > extents[i].first) {
      return Status::Corruption("slot payloads overlap at offset " +
                                std::to_string(extents[i].first));
    }
  }
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// SlottedPage
// ---------------------------------------------------------------------------
void SlottedPage::Initialize(std::span<std::byte> page, page_id_t page_id, page_id_t next_page) {
  InitializePage(page, page_id, PageType::kHeap);
  StoreU16(page.data() + kSlotCountOffset, 0);
  StoreU16(page.data() + kFreePtrOffset, static_cast<uint16_t>(page.size()));
  StoreU32(page.data() + kNextPageOffset, next_page);
  StoreU32(page.data() + kReservedOffset, 0);
  // InitializePage sealed an empty body; the slotted fields were written after
  // that, so the checksum must be recomputed or the page fails verification.
  SealPage(page, page_id);
}

void SlottedPage::SetSlot(slot_id_t slot, uint16_t offset, uint16_t length,
                          SlotState state) noexcept {
  SLATE_ASSERT(length <= kSlotLengthMask, "payload length exceeds the slot's 14-bit field");
  std::byte* p = MutableSlotAt(slot);
  StoreU16(p, offset);
  StoreU16(p + 2, static_cast<uint16_t>(length | (static_cast<uint16_t>(state) << kSlotStateShift)));
}

Result<slot_id_t> SlottedPage::Insert(std::span<const std::byte> payload) {
  const auto len = static_cast<uint16_t>(payload.size());
  if (payload.size() > kSlotLengthMask) {
    return Status::OutOfRange("payload of " + std::to_string(payload.size()) +
                              " bytes exceeds the slot length field");
  }

  // Prefer an empty slot: it costs no new directory entry, and reusing it
  // cannot violate RID stability because an empty slot belongs to no row.
  slot_id_t target = 0;
  bool reuse = false;
  const uint16_t n = slot_count();
  for (slot_id_t s = 0; s < n; ++s) {
    if (State(s) == SlotState::kEmpty) {
      target = s;
      reuse = true;
      break;
    }
  }

  const uint16_t needed = reuse ? len : static_cast<uint16_t>(len + kSlotSize);
  if (ContiguousFreeSpace() < needed) {
    if (static_cast<size_t>(ContiguousFreeSpace()) + FragmentedBytes() < needed) {
      return Status::OutOfRange("page has " + std::to_string(ContiguousFreeSpace()) +
                                " contiguous + " + std::to_string(FragmentedBytes()) +
                                " fragmented bytes free, needs " + std::to_string(needed));
    }
    Compact();
    if (ContiguousFreeSpace() < needed) {
      return Status::OutOfRange("payload does not fit even after compaction");
    }
  }

  if (!reuse) {
    target = static_cast<slot_id_t>(n);
    set_slot_count(static_cast<uint16_t>(n + 1));
  }
  const uint16_t offset = static_cast<uint16_t>(free_ptr() - len);
  std::memcpy(mutable_page_.data() + offset, payload.data(), payload.size());
  set_free_ptr(offset);
  SetSlot(target, offset, len, SlotState::kNormal);

  SLATE_DEBUG_INVARIANT(Validate().ok(), "slotted page corrupted by Insert");
  return target;
}

Status SlottedPage::Update(slot_id_t slot, std::span<const std::byte> payload) {
  if (slot >= slot_count()) return Status::OutOfRange("no slot " + std::to_string(slot));
  const SlotState state = State(slot);
  if (state == SlotState::kEmpty || state == SlotState::kTombstone) {
    return Status::NotFound("slot " + std::to_string(slot) + " holds no live row");
  }
  if (payload.size() > kSlotLengthMask) return Status::OutOfRange("payload too large for a slot");

  const auto len = static_cast<uint16_t>(payload.size());
  const uint16_t old_len = Length(slot);
  const uint16_t old_off = LoadU16(SlotAt(slot));

  // Shrinking or same size: overwrite in place, keeping the payload's tail
  // anchored so nothing else has to move.
  if (len <= old_len) {
    std::memcpy(mutable_page_.data() + old_off, payload.data(), payload.size());
    SetSlot(slot, old_off, len, SlotState::kNormal);
    SLATE_DEBUG_INVARIANT(Validate().ok(), "slotted page corrupted by in-place Update");
    return Status::Ok();
  }

  // Growing.
  //
  // Payloads grow backward from the end of the page and their neighbours are
  // fixed, so a row can never be extended where it lies: a grown row always
  // gets a FRESH extent of `len` bytes and abandons the old one. The space
  // required is therefore the full new length, not the difference -- getting
  // that wrong writes past the free region and corrupts the page.
  const size_t reclaimable =
      static_cast<size_t>(ContiguousFreeSpace()) + FragmentedBytes() + old_len;
  if (reclaimable < len) {
    return Status::OutOfRange("page cannot hold slot " + std::to_string(slot) + " grown to " +
                              std::to_string(len) + " bytes (only " +
                              std::to_string(reclaimable) + " reclaimable)");
  }

  if (ContiguousFreeSpace() < len) {
    // Compaction is needed, and reclaiming the old extent requires marking it
    // dead first. Save the payload so that an unexpected failure leaves the row
    // intact rather than destroyed: silently losing a row is far worse than
    // rejecting an update.
    std::vector<std::byte> saved(mutable_page_.begin() + old_off,
                                 mutable_page_.begin() + old_off + old_len);
    SetSlot(slot, 0, 0, SlotState::kTombstone);
    Compact();
    if (ContiguousFreeSpace() < len) {
      const uint16_t restore_at = static_cast<uint16_t>(free_ptr() - old_len);
      std::memcpy(mutable_page_.data() + restore_at, saved.data(), saved.size());
      set_free_ptr(restore_at);
      SetSlot(slot, restore_at, old_len, SlotState::kNormal);
      return Status::OutOfRange("payload does not fit even after compaction");
    }
  }

  const uint16_t offset = static_cast<uint16_t>(free_ptr() - len);
  std::memcpy(mutable_page_.data() + offset, payload.data(), payload.size());
  set_free_ptr(offset);
  SetSlot(slot, offset, len, SlotState::kNormal);

  SLATE_DEBUG_INVARIANT(Validate().ok(), "slotted page corrupted by growing Update");
  return Status::Ok();
}

Status SlottedPage::SetForward(slot_id_t slot, RID target) {
  if (slot >= slot_count()) return Status::OutOfRange("no slot " + std::to_string(slot));
  const SlotState state = State(slot);
  if (state == SlotState::kEmpty || state == SlotState::kTombstone) {
    return Status::NotFound("cannot forward slot " + std::to_string(slot));
  }
  // A RID is 6 bytes and every live payload is at least a tuple header, so the
  // forward pointer always fits in the space already occupied. This is what
  // guarantees forwarding can never itself fail for lack of room.
  std::byte encoded[RID::kEncodedSize];
  target.Encode(encoded);

  const uint16_t old_len = Length(slot);
  const uint16_t old_off = LoadU16(SlotAt(slot));
  if (old_len >= RID::kEncodedSize) {
    std::memcpy(mutable_page_.data() + old_off, encoded, RID::kEncodedSize);
    SetSlot(slot, old_off, RID::kEncodedSize, SlotState::kForwarded);
  } else {
    if (ContiguousFreeSpace() < RID::kEncodedSize) Compact();
    if (ContiguousFreeSpace() < RID::kEncodedSize) {
      return Status::OutOfRange("no room for a forward pointer");
    }
    const uint16_t offset = static_cast<uint16_t>(free_ptr() - RID::kEncodedSize);
    std::memcpy(mutable_page_.data() + offset, encoded, RID::kEncodedSize);
    set_free_ptr(offset);
    SetSlot(slot, offset, RID::kEncodedSize, SlotState::kForwarded);
  }
  SLATE_DEBUG_INVARIANT(Validate().ok(), "slotted page corrupted by SetForward");
  return Status::Ok();
}

Status SlottedPage::Delete(slot_id_t slot) {
  if (slot >= slot_count()) return Status::OutOfRange("no slot " + std::to_string(slot));
  const SlotState state = State(slot);
  if (state == SlotState::kEmpty)     return Status::NotFound("slot is already empty");
  if (state == SlotState::kTombstone) return Status::NotFound("slot is already deleted");

  // Tombstone rather than empty: the slot number must not be handed to another
  // row while an index may still point at it.
  SetSlot(slot, 0, 0, SlotState::kTombstone);
  SLATE_DEBUG_INVARIANT(Validate().ok(), "slotted page corrupted by Delete");
  return Status::Ok();
}

namespace {
constexpr size_t kSlotCountOffsetLocal = 24;
}  // namespace

// Grows the directory until it has `slot`. The new entries come out of the free
// region, which may first have to be gathered, as Insert() does: compaction is not
// logged, so a page being recovered can have its free space in pieces where the
// original had it in one.
Status SlottedPage::ReachSlot(slot_id_t slot) {
  const uint16_t existing = slot_count();
  if (slot < existing) return Status::Ok();
  const size_t needed = (static_cast<size_t>(slot) + 1 - existing) * kSlotSize;
  if (ContiguousFreeSpace() < needed) {
    if (static_cast<size_t>(ContiguousFreeSpace()) + FragmentedBytes() < needed) {
      return Status::OutOfRange("cannot extend the slot directory to reach slot " +
                                std::to_string(slot));
    }
    Compact();
  }
  for (slot_id_t s = existing; s <= slot; ++s) {
    StoreU16(mutable_page_.data() + kSlotCountOffsetLocal, static_cast<uint16_t>(s + 1));
    SetSlot(s, 0, 0, SlotState::kEmpty);
  }
  return Status::Ok();
}

// Forgets the slots at the end of the directory that hold nothing, down to `keep`.
//
// Undoing an insert leaves its slot behind. A transaction that deletes a row and
// then inserts many small ones into its space would so take away the room the row
// needs to come back. Those slots were not there when it last fitted, and nothing
// refers to them: whatever did was undone before.
void SlottedPage::DropDeadTail(uint16_t keep) {
  uint16_t count = slot_count();
  while (count > keep) {
    const SlotState last = State(static_cast<slot_id_t>(count - 1));
    if (last != SlotState::kEmpty && last != SlotState::kTombstone) break;
    --count;
  }
  set_slot_count(count);
}

Status SlottedPage::RedoPlaceAt(slot_id_t slot, std::span<const std::byte> payload) {
  if (payload.size() > kSlotLengthMask) return Status::OutOfRange("payload too large for a slot");
  const auto len = static_cast<uint16_t>(payload.size());

  SLATE_RETURN_IF_ERROR(ReachSlot(slot));

  // Reuse the existing extent when it is large enough. Redo replays the same
  // record repeatedly across restarts, so the common path must not consume
  // fresh space every time or a page could run out during recovery.
  const SlotState state = State(slot);
  if (state == SlotState::kNormal && Length(slot) >= len) {
    const uint16_t offset = LoadU16(SlotAt(slot));
    std::memcpy(mutable_page_.data() + offset, payload.data(), payload.size());
    SetSlot(slot, offset, len, SlotState::kNormal);
    SLATE_DEBUG_INVARIANT(Validate().ok(), "slotted page corrupted by RedoPlaceAt (reuse)");
    return Status::Ok();
  }

  if (ContiguousFreeSpace() < len) DropDeadTail(static_cast<uint16_t>(slot + 1));
  if (ContiguousFreeSpace() < len) {
    // The slot's old extent counts as free, as it does in Update(): otherwise a
    // row that grew on a nearly full page would fit when it was written and not
    // when it is replayed. Checked first, so a refusal leaves the page as it was.
    const bool live = state == SlotState::kNormal || state == SlotState::kForwarded;
    const size_t reclaimable = static_cast<size_t>(ContiguousFreeSpace()) + FragmentedBytes() +
                               (live ? Length(slot) : 0u);
    if (reclaimable < len) {
      return Status::OutOfRange("no room to redo a payload of " + std::to_string(len) + " bytes");
    }
    SetSlot(slot, 0, 0, SlotState::kTombstone);
    Compact();
  }
  const uint16_t offset = static_cast<uint16_t>(free_ptr() - len);
  std::memcpy(mutable_page_.data() + offset, payload.data(), payload.size());
  set_free_ptr(offset);
  SetSlot(slot, offset, len, SlotState::kNormal);

  SLATE_DEBUG_INVARIANT(Validate().ok(), "slotted page corrupted by RedoPlaceAt");
  return Status::Ok();
}

Status SlottedPage::RedoForwardAt(slot_id_t slot, std::span<const std::byte> encoded_rid) {
  if (encoded_rid.size() != RID::kEncodedSize) {
    return Status::Corruption("a forward pointer of " + std::to_string(encoded_rid.size()) +
                              " bytes is not a RID");
  }
  SLATE_RETURN_IF_ERROR(RedoPlaceAt(slot, encoded_rid));
  SetSlot(slot, LoadU16(SlotAt(slot)), RID::kEncodedSize, SlotState::kForwarded);
  return Status::Ok();
}

Status SlottedPage::RedoDeleteAt(slot_id_t slot) {
  SLATE_RETURN_IF_ERROR(ReachSlot(slot));
  SetSlot(slot, 0, 0, SlotState::kTombstone);
  SLATE_DEBUG_INVARIANT(Validate().ok(), "slotted page corrupted by RedoDeleteAt");
  return Status::Ok();
}

void SlottedPage::Compact() {
  const uint16_t n = slot_count();

  // Gather live extents, sorted by current offset descending, and slide each
  // one toward the end of the page. Slot indices are never touched: that is
  // exactly what preserves RIDs across compaction.
  struct Live {
    slot_id_t slot;
    uint16_t offset;
    uint16_t length;
    SlotState state;
  };
  std::vector<Live> live;
  live.reserve(n);
  for (slot_id_t s = 0; s < n; ++s) {
    const SlotState st = State(s);
    if (st == SlotState::kEmpty || st == SlotState::kTombstone) continue;
    live.push_back({s, LoadU16(SlotAt(s)), Length(s), st});
  }
  std::sort(live.begin(), live.end(),
            [](const Live& a, const Live& b) { return a.offset > b.offset; });

  uint16_t cursor = static_cast<uint16_t>(mutable_page_.size());
  for (const Live& l : live) {
    cursor = static_cast<uint16_t>(cursor - l.length);
    if (cursor != l.offset) {
      std::memmove(mutable_page_.data() + cursor, mutable_page_.data() + l.offset, l.length);
    }
    SetSlot(l.slot, cursor, l.length, l.state);
  }
  set_free_ptr(cursor);

  SLATE_DEBUG_INVARIANT(Validate().ok(), "slotted page corrupted by Compact");
}

}  // namespace slate
