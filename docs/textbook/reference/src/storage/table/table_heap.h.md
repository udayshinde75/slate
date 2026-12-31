# `src/storage/table/table_heap.h`

**Why it exists.** A table as an unordered set of rows: a chain of slotted pages. **Used by** the executor, the catalog and the engine. **Implemented in** [`table_heap.cpp`](table_heap.cpp.md).

"Heap" here means "a heap of things", neither the data structure nor the memory area.

### `TxnContext`

<!--facts-->**Where** [table_heap.h:30–37](../../../../../../src/storage/table/table_heap.h#L30)<!--/facts-->

| Member | Purpose |
|---|---|
| `txn_id` | Who is changing |
| `prev_lsn` | The transaction's last log record. Each new one refers to it, which makes a chain for undoing |
| `locks` | For row locks; null in production |

Null instead of a context means "do not log". The catalog needs that when creating a new database.

### `TableHeap`

<!--facts-->**Where** [table_heap.h:84–188](../../../../../../src/storage/table/table_heap.h#L84)<!--/facts-->

| Member | Purpose |
|---|---|
| `insert_hint_` | The page of the last insert; the next insert starts there. Atomic, relaxed: a wrong value costs time, not correctness |
| `pool_`, `log_` | Borrowed |
| `first_page_id_` | The table's identity on disk; never changes |

**Invariants.** Every row is reachable from the first page. A `RID` stays valid until the row is deleted. A moved row is exactly *one* hop away. Every moved copy carries `kFlagForwardTarget`.

**Move.** Written by hand, since `std::atomic` cannot be moved. The source stays usable. No copying.

**Threads.** Every function latches the pages it needs. Several threads may insert at once. Whether two *transactions* may touch the same row is decided by the locks above.

**Cost.** Reading by address: O(1), one page, or two for a moved row. Scan: O(pages). Insert: usually O(1). Counting: O(pages).

**Alternatives.** *Clustered* tables (InnoDB, SQLite) store rows in the primary key's tree: a lookup by key saves a step, rows of one range are together, but other indexes must hold the key and look twice. *LSM trees* turn random writes into sequential ones, at the price of reading several places. A heap is the simplest and suits any index.

### `TableHeap::SlotImage`

<!--facts-->**Where** [table_heap.h:170–173](../../../../../../src/storage/table/table_heap.h#L170)<!--/facts-->

What a slot held before a change, for the log: bytes, and whether they are a row or a forward address.

### `TableIterator`

<!--facts-->**Where** [table_heap.h:50–82](../../../../../../src/storage/table/table_heap.h#L50)<!--/facts-->

**Purpose.** A forward scan over all rows.

| Member | Purpose |
|---|---|
| `heap_`, `rid_` | Where we are; an invalid `rid_` means "at the end" |
| `page_` | A *copy* of the current page |
| `forwarded_` | The current row, if it had to be fetched from elsewhere |
| `tuple_` | A view into one of those two |
| `status_` | Why it stopped |

**The copy is the central decision.** Holding the latch between rows would block writers for as long as the consumer takes, and lock up a query that reads and writes the same page. Fetching the page anew for each row costs a trip to the buffer pool per row. Copying 8 KiB once costs a few hundred nanoseconds. Commit `8cd2c05` belongs to the story, see [`ReadForwarded`](table_heap.cpp.md).

**Mind the trap:** an error also ends the loop. `it != End()` becomes false, and only `status()` tells the difference. `CountTuples` itself falls into it, see there.

Move-only, because of the `unique_ptr`.

| Function | Defined | What it does |
|---|---|---|
| `TableIterator::TableIterator` | [table_heap.h:52](../../../../../../src/storage/table/table_heap.h#L52) | The empty one is the end. |
| `TableIterator::AtEnd` | [table_heap.h:54](../../../../../../src/storage/table/table_heap.h#L54) | No row. |
| `TableIterator::rid` | [table_heap.h:55](../../../../../../src/storage/table/table_heap.h#L55) | The row's address: the original one, even if it has moved. |
| `TableIterator::tuple` | [table_heap.h:57](../../../../../../src/storage/table/table_heap.h#L57) | The row; valid until the next step. |
| `TableIterator::status` | [table_heap.h:58](../../../../../../src/storage/table/table_heap.h#L58) | OK, or why it stopped. |
| `TableIterator::operator==`, `TableIterator::operator!=` | [table_heap.h:61](../../../../../../src/storage/table/table_heap.h#L61), [table_heap.h:62](../../../../../../src/storage/table/table_heap.h#L62) | Compares addresses only. |
| `TableHeap::TableHeap` | [table_heap.h:98–102](../../../../../../src/storage/table/table_heap.h#L98), [table_heap.h:115](../../../../../../src/storage/table/table_heap.h#L115), [table_heap.h:157](../../../../../../src/storage/table/table_heap.h#L157) | Private from a page; public by moving. |
| `TableHeap::operator=` | [table_heap.h:104–113](../../../../../../src/storage/table/table_heap.h#L104), [table_heap.h:116](../../../../../../src/storage/table/table_heap.h#L116) | Move assignment. |
| `TableHeap::End` | [table_heap.h:142](../../../../../../src/storage/table/table_heap.h#L142) | The end iterator. |
| `TableHeap::first_page_id` | [table_heap.h:144](../../../../../../src/storage/table/table_heap.h#L144) | |
| `TableHeap::pool` | [table_heap.h:145](../../../../../../src/storage/table/table_heap.h#L145) | |
| `TableHeap::set_log` | [table_heap.h:148](../../../../../../src/storage/table/table_heap.h#L148) | Attaches the log. |
| `TableHeap::log` | [table_heap.h:149](../../../../../../src/storage/table/table_heap.h#L149) | |
| `TableHeap::CaptureSlot` | [table_heap.h:174](../../../../../../src/storage/table/table_heap.h#L174) | Declared here. |

## Tests

`tests/unit/storage/table_heap_test.cpp` (17 tests), three of them with threads.
