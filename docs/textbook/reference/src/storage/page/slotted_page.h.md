# `src/storage/page/slotted_page.h`

**Why it exists.** The format of a page that holds rows of different lengths. **Used by** the table heap and recovery. **Implemented in** [`slotted_page.cpp`](slotted_page.cpp.md).

**The problem.** Rows vary in length, grow, shrink and vanish. Everything else must be able to point at a row with a small, *lasting* address. If the address were the position in the page, no row could ever be moved to close a gap.

**The solution** is one more level. The page has a directory of *slots*, growing from the front; the rows' bytes are laid from the back. An address (RID) is page number and *slot* number. The slot says where the bytes are, and they can move freely.

```
0         24         36                                              8192
| common  | slotted  | slot 0 | slot 1 | …  → free ←  | row 1 | row 0 |
```

| Offset | Size | Field |
|---|---|---|
| 24 | 2 | number of slots |
| 26 | 2 | `free_ptr`: where the rows begin |
| 28 | 4 | next page of the table |
| 32 | 4 | reserved |
| 36 | 4 each | slots: 16 bits of position, 14 bits of length, 2 bits of state |

### `SlotState`

<!--facts-->**Where** [slotted_page.h:47–52](../../../../../../src/storage/page/slotted_page.h#L47)<!--/facts-->

| State | Meaning |
|---|---|
| `kEmpty` | Belongs to no row; may be given away. Only recovery creates such slots |
| `kNormal` | A row |
| `kTombstone` | A deleted row. The slot is never used again, or an index entry left over could lead to another row |
| `kForwarded` | The row has moved; here are the 6 bytes of its new address |

**The price of tombstones.** Every deleted row leaves 4 bytes behind for ever, as there is no `VACUUM`. A page can hold at most about 2,000 slots; a table with constant inserting and deleting fills up with directories of nothing (R-27).

### `ConstSlottedPage`

<!--facts-->**Where** [slotted_page.h:66–105](../../../../../../src/storage/page/slotted_page.h#L66)<!--/facts-->

**Purpose.** A read-only view: a `span` and functions. It owns nothing; whoever holds it must keep the page latched and in memory.

### `SlottedPage`

<!--facts-->**Where** [slotted_page.h:108–167](../../../../../../src/storage/page/slotted_page.h#L108)<!--/facts-->

**Purpose.** The same with changes. It inherits from the read-only view, since everything one can do with the latter also works here. There is no virtual function; inheritance only saves repeating the functions.

**Invariants**, all checked by `Validate`: the directory ends before `free_ptr`; every live row lies between `free_ptr` and the end of the page; no two overlap; a forward pointer is 6 bytes long.

**No checksum, no LSN.** Stamping the page is the caller's job.

**Alternatives.** Fixed-length rows need no directory, but no `VARCHAR` either. Columnar pages (PAX) read fewer cache lines for few columns, and make updates harder. PostgreSQL uses the same scheme, but answers a growing row by writing a new version elsewhere.

| Function | Defined | What it does |
|---|---|---|
| `ConstSlottedPage::ConstSlottedPage` | [slotted_page.h:71](../../../../../../src/storage/page/slotted_page.h#L71) | Wraps a span. |
| `ConstSlottedPage::slot_count` | [slotted_page.h:73](../../../../../../src/storage/page/slotted_page.h#L73) | Number of slots, whatever their state. |
| `ConstSlottedPage::free_ptr` | [slotted_page.h:74](../../../../../../src/storage/page/slotted_page.h#L74) | Start of the rows. |
| `ConstSlottedPage::next_page` | [slotted_page.h:75](../../../../../../src/storage/page/slotted_page.h#L75) | The table's next page. |
| `ConstSlottedPage::raw` | [slotted_page.h:98](../../../../../../src/storage/page/slotted_page.h#L98) | The bytes. |
| `ConstSlottedPage::SlotAt` | [slotted_page.h:101–103](../../../../../../src/storage/page/slotted_page.h#L101) | Address of a slot; not checked. |
| `SlottedPage::SlottedPage` | [slotted_page.h:113–114](../../../../../../src/storage/page/slotted_page.h#L113) | Wraps a writable span. |
| `SlottedPage::set_next_page` | [slotted_page.h:154](../../../../../../src/storage/page/slotted_page.h#L154) | Links the next page. |
| `SlottedPage::set_slot_count` | [slotted_page.h:160](../../../../../../src/storage/page/slotted_page.h#L160) | Writes the field. |
| `SlottedPage::set_free_ptr` | [slotted_page.h:161](../../../../../../src/storage/page/slotted_page.h#L161) | Writes the field. |
| `SlottedPage::MutableSlotAt` | [slotted_page.h:162–164](../../../../../../src/storage/page/slotted_page.h#L162) | Address of a slot, writable. |

## Tests

`slotted_page_test.cpp` (16 tests), above all a random comparison with a simple model, and pages of random bytes for `Validate`.
