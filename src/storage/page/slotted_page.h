// Slotted page: the heap page format.
//
//        0                                                          page_size
//        +----------+--------+--------+--------+-------+------+------+------+
//        | PageHdr  | Slot 0 | Slot 1 | Slot 2 | FREE  | Tup2 | Tup1 | Tup0 |
//        | + slotted|        |        |        | SPACE |      |      |      |
//        | header   |        |        |        |       |      |      |      |
//        +----------+--------+--------+--------+-------+------+------+------+
//                   \ slot directory grows -->  <-- payloads grow backward /
//
// Payloads grow backward from the end so that both regions expand toward each
// other and a single number -- free space between them -- decides whether an
// insert fits. Nothing ever has to be relocated to make room for the other.
//
// ===========================================================================
// THE RID STABILITY INVARIANT
//
//   Once a RID is handed out it refers to that logical row until the row is
//   deleted, EVEN IF THE ROW MOVES.
//
// Every secondary index stores RIDs. If a row could move and invalidate its
// RID, finding and fixing the affected index entries would require reading
// every index. Two mechanisms preserve the invariant:
//
//   * Compact() slides payloads within the page but never renumbers slots, so
//     the slot index -- which is the RID -- is untouched.
//   * When an update no longer fits, the slot becomes kForwarded and its
//     payload is the RID of the new location. Readers follow ONE hop.
//
// Forward chains are never longer than one hop: updating an already-forwarded
// row rewrites the target or re-points the original slot. A chain of length n
// would turn every read into n page fetches.
// ===========================================================================
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../tuple/tuple.h"
#include "page_layout.h"

#include <cstdint>
#include <span>

namespace slate {

enum class SlotState : uint8_t {
  kEmpty = 0,      // never used, or reclaimed by vacuum
  kNormal = 1,     // live payload
  kTombstone = 2,  // deleted; the slot is retained so its RID is never reused
  kForwarded = 3,  // payload is the 6-byte RID of the row's new location
};

const char* SlotStateName(SlotState state) noexcept;

// Slot: offset (u16) + length-and-flags (u16), where the top two bits of the
// second field carry the state. Four bytes rather than six because the slot
// directory is paid for on every tuple.
inline constexpr size_t kSlotSize = 4;
inline constexpr uint16_t kSlotLengthMask = 0x3FFF;
inline constexpr int kSlotStateShift = 14;
static_assert(kPageSize <= (kSlotLengthMask + 1),
              "a 14-bit slot length cannot address this page size; widen the slot");

// Read-only view.
class ConstSlottedPage {
 public:
  static constexpr size_t kHeaderSize = 36;  // PageHeader(24) + slotted fields(12)
  static constexpr size_t kSlotArrayOffset = kHeaderSize;

  explicit ConstSlottedPage(std::span<const std::byte> page) : page_(page) {}

  [[nodiscard]] uint16_t slot_count() const noexcept { return LoadU16(page_.data() + 24); }
  [[nodiscard]] uint16_t free_ptr() const noexcept { return LoadU16(page_.data() + 26); }
  [[nodiscard]] page_id_t next_page() const noexcept { return LoadU32(page_.data() + 28); }

  [[nodiscard]] SlotState State(slot_id_t slot) const;
  [[nodiscard]] uint16_t Length(slot_id_t slot) const;

  // kNotFound for empty or tombstoned slots; use Forward() when the state is
  // kForwarded.
  [[nodiscard]] Result<std::span<const std::byte>> Get(slot_id_t slot) const;
  [[nodiscard]] Result<RID> Forward(slot_id_t slot) const;

  // Bytes available for a payload if a new slot must also be allocated.
  [[nodiscard]] uint16_t FreeSpaceForNewTuple() const noexcept;
  // Bytes available for a payload reusing an existing slot.
  [[nodiscard]] uint16_t ContiguousFreeSpace() const noexcept;
  // Free bytes that only Compact() can recover.
  [[nodiscard]] uint16_t FragmentedBytes() const;
  [[nodiscard]] uint16_t LiveCount() const;

  // Full structural check: slot offsets in range, payloads non-overlapping,
  // free_ptr consistent. Run after every mutation under
  // SLATE_DEBUG_INVARIANTS, and on any page read from untrusted bytes.
  [[nodiscard]] Status Validate() const;

  [[nodiscard]] std::span<const std::byte> raw() const noexcept { return page_; }

 protected:
  [[nodiscard]] const std::byte* SlotAt(slot_id_t slot) const noexcept {
    return page_.data() + kSlotArrayOffset + static_cast<size_t>(slot) * kSlotSize;
  }
  std::span<const std::byte> page_;
};

// Mutable view.
class SlottedPage : public ConstSlottedPage {
 public:
  static void Initialize(std::span<std::byte> page, page_id_t page_id,
                         page_id_t next_page = kInvalidPageId);

  explicit SlottedPage(std::span<std::byte> page)
      : ConstSlottedPage(page), mutable_page_(page) {}

  // Reuses an empty slot when one exists, otherwise appends. Returns
  // kOutOfRange when the payload does not fit even after compaction.
  Result<slot_id_t> Insert(std::span<const std::byte> payload);

  // In place when the new payload fits, compacting first if that would help.
  // kOutOfRange means the caller must forward the row to another page.
  Status Update(slot_id_t slot, std::span<const std::byte> payload);

  Status SetForward(slot_id_t slot, RID target);

  // Tombstones the slot: the payload is reclaimed but the slot number is
  // retained so its RID is never handed to a different row.
  Status Delete(slot_id_t slot);

  // Slides live payloads together to reclaim fragmented space. Slot indices --
  // and therefore RIDs -- are preserved.
  void Compact();

  // RECOVERY ONLY. Places `payload` at an EXACT slot, extending the slot
  // directory with empty slots if necessary.
  //
  // Insert() chooses its own slot, which is wrong for redo: the RID was
  // assigned before the crash and is already recorded in the log (and possibly
  // in an index). Redo must reproduce the original placement exactly, not an
  // equivalent one.
  //
  // Idempotent by construction: applying it twice yields the same page, which
  // is what lets recovery be interrupted and restarted.
  Status RedoPlaceAt(slot_id_t slot, std::span<const std::byte> payload);

  // RECOVERY ONLY. The same for a forward pointer, given as an encoded RID.
  Status RedoForwardAt(slot_id_t slot, std::span<const std::byte> encoded_rid);

  // RECOVERY ONLY. Tombstones a slot that may not exist yet, extending the
  // directory as needed. Redoing a delete must not fail merely because the
  // page was rebuilt from an earlier image.
  Status RedoDeleteAt(slot_id_t slot);

  void set_next_page(page_id_t next) noexcept { StoreU32(mutable_page_.data() + 28, next); }

 private:
  Status ReachSlot(slot_id_t slot);
  void DropDeadTail(uint16_t keep);
  void SetSlot(slot_id_t slot, uint16_t offset, uint16_t length, SlotState state) noexcept;
  void set_slot_count(uint16_t n) noexcept { StoreU16(mutable_page_.data() + 24, n); }
  void set_free_ptr(uint16_t p) noexcept { StoreU16(mutable_page_.data() + 26, p); }
  [[nodiscard]] std::byte* MutableSlotAt(slot_id_t slot) noexcept {
    return mutable_page_.data() + kSlotArrayOffset + static_cast<size_t>(slot) * kSlotSize;
  }

  std::span<std::byte> mutable_page_;
};

}  // namespace slate
