# `src/storage/page/slotted_page.cpp`

**Why it exists.** All operations on a page of rows; see [`slotted_page.h`](slotted_page.h.md) for the format.

### `ConstSlottedPage::Get`

<!--facts-->**Where** [slotted_page.cpp:43–55](../../../../../../src/storage/page/slotted_page.cpp#L43) · **Called by** `TableHeap::CaptureSlot`, `TableHeap::GetTuple`, `TableIterator::FindRow`, `TableIterator::ReadForwarded` · **Calls** `ConstSlottedPage::Length`, `ConstSlottedPage::SlotAt`, `ConstSlottedPage::State`, `ConstSlottedPage::slot_count`, `LoadU16`, `Status::Corruption`, `Status::NotFound`, `Status::OutOfRange` · **Runs in the tests** 2,958,189<!--/facts-->

The bytes of a row, as a view into the page, with checks for range and state. A forwarded slot yields its 6 bytes; callers look at `State` first.

### `ConstSlottedPage::Validate`

<!--facts-->**Where** [slotted_page.cpp:103–150](../../../../../../src/storage/page/slotted_page.cpp#L103) · **Called by** `SlottedPage::Compact`, `SlottedPage::Delete`, `SlottedPage::Insert`, `SlottedPage::RedoDeleteAt`, `SlottedPage::RedoPlaceAt`, `SlottedPage::SetForward`, `SlottedPage::Update` · **Calls** `ConstSlottedPage::Length`, `ConstSlottedPage::SlotAt`, `ConstSlottedPage::State`, `ConstSlottedPage::free_ptr`, `ConstSlottedPage::slot_count`, `LoadU16`, `Status::Corruption` · **Runs in the tests** 502,304<!--/facts-->

Checks all invariants. Collects the extents of all live rows, sorts them, compares neighbours: O(n log n). In debug builds with `SLATE_DEBUG_INVARIANTS` it runs after every change.

### `SlottedPage::Insert`

<!--facts-->**Where** [slotted_page.cpp:174–218](../../../../../../src/storage/page/slotted_page.cpp#L174) · **Called by** `TableHeap::InsertTuple` · **Calls** `ConstSlottedPage::ContiguousFreeSpace`, `ConstSlottedPage::FragmentedBytes`, `ConstSlottedPage::State`, `ConstSlottedPage::Validate`, `ConstSlottedPage::free_ptr`, `ConstSlottedPage::slot_count`, `SlottedPage::Compact`, `SlottedPage::SetSlot`, `SlottedPage::set_free_ptr` and 2 more · **Runs in the tests** 110,291<!--/facts-->

1. Look for an `kEmpty` slot, O(slots). In normal operation there is none, so this search always runs through the whole directory for nothing.
2. Enough room in one piece? Otherwise, enough counting the gaps? Then `Compact`; if not, `kOutOfRange`, which tells the caller "try the next page".
3. A new slot if necessary; copy the bytes below `free_ptr`; fill in the slot.

**Worked example.** An empty page; rows of 100, 200 and 50 bytes.

| Step | Slots (position, length) | `free_ptr` | Free in one piece |
|---|---|---|---|
| empty | — | 8,192 | 8,156 |
| insert 100 | 0: (8092, 100) | 8,092 | 8,052 |
| insert 200 | 1: (7892, 200) | 7,892 | 7,848 |
| insert 50 | 2: (7842, 50) | 7,842 | 7,794 |
| delete 1 | 1: tombstone | 7,842 | 7,794, and 200 in a gap |
| compact | 2: (8042, 50) | 8,042 | 7,994 |

After compacting, slot 2 is still slot 2. That is the point of the whole construction.

### `SlottedPage::Update`

<!--facts-->**Where** [slotted_page.cpp:220–281](../../../../../../src/storage/page/slotted_page.cpp#L220) · **Called by** `TableHeap::OverwriteSlot` · **Calls** `ConstSlottedPage::ContiguousFreeSpace`, `ConstSlottedPage::FragmentedBytes`, `ConstSlottedPage::Length`, `ConstSlottedPage::SlotAt`, `ConstSlottedPage::State`, `ConstSlottedPage::Validate`, `ConstSlottedPage::free_ptr`, `ConstSlottedPage::slot_count`, `LoadU16` and 5 more · **Runs in the tests** 162,740<!--/facts-->

- **Not longer:** overwrite in place.
- **Longer:** a new extent is needed for the *entire* new length, since the neighbours are in the way. The old extent counts as gained room. If the page must be compacted, the old bytes are saved first, so that an unexpected failure leaves the row intact.
- **Does not fit:** `kOutOfRange`; the heap moves the row elsewhere.

### `SlottedPage::SetForward`

<!--facts-->**Where** [slotted_page.cpp:283–312](../../../../../../src/storage/page/slotted_page.cpp#L283) · **Called by** `TableHeap::ForwardSlot` · **Calls** `ConstSlottedPage::ContiguousFreeSpace`, `ConstSlottedPage::Length`, `ConstSlottedPage::SlotAt`, `ConstSlottedPage::State`, `ConstSlottedPage::Validate`, `ConstSlottedPage::free_ptr`, `ConstSlottedPage::slot_count`, `LoadU16`, `RID::Encode` and 5 more · **Runs in the tests** 990<!--/facts-->

Replaces the row by a 6-byte address, in the space it already has. A row has at least 24 bytes, so this cannot fail for lack of room. If it could, moving a row could end half done.

### `SlottedPage::Compact`

<!--facts-->**Where** [slotted_page.cpp:427–460](../../../../../../src/storage/page/slotted_page.cpp#L427) · **Called by** `SlottedPage::Insert`, `SlottedPage::ReachSlot`, `SlottedPage::RedoPlaceAt`, `SlottedPage::SetForward`, `SlottedPage::Update` · **Calls** `ConstSlottedPage::Length`, `ConstSlottedPage::SlotAt`, `ConstSlottedPage::State`, `ConstSlottedPage::Validate`, `ConstSlottedPage::slot_count`, `LoadU16`, `SlottedPage::SetSlot`, `SlottedPage::set_free_ptr` · **Runs in the tests** 9,922<!--/facts-->

Sorts the live rows by position from the back and pushes each against the previous one. With `memmove`, since source and target may overlap. Slot numbers stay. Not logged: it changes nothing one can see. Recovery must therefore not expect gaps to be in the same places as before the crash.

### `SlottedPage::ReachSlot`

<!--facts-->**Where** [slotted_page.cpp:335–351](../../../../../../src/storage/page/slotted_page.cpp#L335) · **Called by** `SlottedPage::RedoDeleteAt`, `SlottedPage::RedoPlaceAt` · **Calls** `ConstSlottedPage::ContiguousFreeSpace`, `ConstSlottedPage::FragmentedBytes`, `ConstSlottedPage::slot_count`, `SlottedPage::Compact`, `SlottedPage::SetSlot`, `Status::OutOfRange`, `StoreU16` · **Runs in the tests** 175,649<!--/facts-->

For recovery: makes sure that a slot exists, creating empty ones before it. New entries need space, and it may lie in gaps, so compact first if necessary.

**Case study, commit `f2fb2a2`.** The function once looked only at the free space in one piece. While running, the page had been compacted; compaction is not logged; so the page being repeated had the same free bytes in several pieces, and recovery failed with "no room". The database could not be opened. Lesson: *what is not logged must not be assumed when repeating.*

### `SlottedPage::DropDeadTail`

<!--facts-->**Where** [slotted_page.cpp:359–367](../../../../../../src/storage/page/slotted_page.cpp#L359) · **Called by** `SlottedPage::RedoPlaceAt` · **Calls** `ConstSlottedPage::State`, `ConstSlottedPage::slot_count`, `SlottedPage::set_slot_count` · **Runs in the tests** 426<!--/facts-->

Removes dead slots from the end of the directory, down to a given number.

**Case study, commit `915b0f7`.** A transaction deletes a large row and inserts many small ones in its place. `ROLLBACK` first removes the small ones, whose slots stay as tombstones at 4 bytes each, and then the large row no longer fits. It had fitted before, so a rollback must never fail for that. Slots at the end that were added later can go, since nothing refers to them any more.

### `SlottedPage::RedoPlaceAt`

<!--facts-->**Where** [slotted_page.cpp:369–408](../../../../../../src/storage/page/slotted_page.cpp#L369) · **Called by** `PlaceSlotImage`, `SlottedPage::RedoForwardAt` · **Calls** `ConstSlottedPage::ContiguousFreeSpace`, `ConstSlottedPage::FragmentedBytes`, `ConstSlottedPage::Length`, `ConstSlottedPage::SlotAt`, `ConstSlottedPage::State`, `ConstSlottedPage::Validate`, `ConstSlottedPage::free_ptr`, `LoadU16`, `SlottedPage::Compact` and 5 more · **Runs in the tests** 111,463<!--/facts-->

Puts a row in *exactly* this slot. `Insert` chooses for itself, which would be wrong here: the log and the indexes already contain the address.

1. Make sure the slot exists.
2. If it holds a row at least as long, overwrite it. Recovery may be interrupted and repeated, and must not use up space each time.
3. Otherwise make room: drop dead slots at the end, compact, count the slot's own old extent.
4. Place the row.

Applied twice, it yields the same content. Also used by a live rollback, not only by recovery, whatever the comment in the header says.

| Function | Defined | What it does |
|---|---|---|
| `SlotStateName` | [slotted_page.cpp:19–27](../../../../../../src/storage/page/slotted_page.cpp#L19) | A state as text. |
| `ConstSlottedPage::State` | [slotted_page.cpp:32–36](../../../../../../src/storage/page/slotted_page.cpp#L32) | The slot's state. Aborts for a slot out of range. |
| `ConstSlottedPage::Length` | [slotted_page.cpp:38–41](../../../../../../src/storage/page/slotted_page.cpp#L38) | The row's length. Aborts likewise. |
| `ConstSlottedPage::Forward` | [slotted_page.cpp:57–67](../../../../../../src/storage/page/slotted_page.cpp#L57) | The address in a forwarded slot. |
| `ConstSlottedPage::FreeSpaceForNewTuple` | [slotted_page.cpp:75–80](../../../../../../src/storage/page/slotted_page.cpp#L75) | Free bytes in one piece, minus a new slot. |
| `ConstSlottedPage::ContiguousFreeSpace` | [slotted_page.cpp:69–73](../../../../../../src/storage/page/slotted_page.cpp#L69) | Free bytes between directory and rows. |
| `ConstSlottedPage::FragmentedBytes` | [slotted_page.cpp:82–91](../../../../../../src/storage/page/slotted_page.cpp#L82) | Bytes in gaps. Goes through all slots. |
| `ConstSlottedPage::LiveCount` | [slotted_page.cpp:93–101](../../../../../../src/storage/page/slotted_page.cpp#L93) | Rows and forwarded slots. |
| `SlottedPage::Initialize` | [slotted_page.cpp:155–164](../../../../../../src/storage/page/slotted_page.cpp#L155) | An empty heap page, sealed. |
| `SlottedPage::Delete` | [slotted_page.cpp:314–325](../../../../../../src/storage/page/slotted_page.cpp#L314) | Makes the slot a tombstone. The bytes stay until compaction, so deleted data can still be read in the file. |
| `SlottedPage::RedoForwardAt` | [slotted_page.cpp:410–418](../../../../../../src/storage/page/slotted_page.cpp#L410) | `RedoPlaceAt` with a forward address. |
| `SlottedPage::RedoDeleteAt` | [slotted_page.cpp:420–425](../../../../../../src/storage/page/slotted_page.cpp#L420) | A tombstone in a slot that may not exist yet. |
| `SlottedPage::SetSlot` | [slotted_page.cpp:166–172](../../../../../../src/storage/page/slotted_page.cpp#L166) | Writes one directory entry. |

**A trifle.** `kSlotCountOffsetLocal` at line 328 repeats `kSlotCountOffset` from line 12.

## Tests

See [`slotted_page.h`](slotted_page.h.md). Three tests repeat the two case studies.
