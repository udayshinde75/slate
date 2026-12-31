# 6. The storage engine

How rows get into a file and out again. **Files:** `src/storage/`. **Before this:** nothing. **After this:** [the buffer pool](07_buffer_pool.md).

## 6.1 The problem

A disk is not slow memory; it is a different kind of thing.

| | Memory | SSD | Hard disk |
|---|---|---|---|
| Unit | 1 byte (in truth 64 or 128) | 4 KiB | 512 bytes or 4 KiB |
| Time for one access | ~100 ns | ~100 µs | ~10 ms |
| A thousand accesses one after another | 0.1 ms | 100 ms | 10 s |
| After a power failure | gone | there, *if it was synced* | same |

From this follow the rules of every storage engine. **Read in blocks,** since a byte costs as much as 4 KiB. **Put together what is used together.** **Say explicitly when something must be durable,** since the operating system and the drive both keep writes back.

## 6.2 Pages

**Intuition.** A book has pages and not one endless scroll, so that you can open it in the middle. The page number is enough to find the place.

**In Slate** a page has 8 KiB, and page *n* begins at byte *n* × 8,192. There is no table of positions: the arithmetic is the table.

| Smaller pages | Larger pages |
|---|---|
| Less read in vain for a single row | Fewer accesses for a scan |
| Less to write after a small change | Wider trees, fewer levels |
| More likely written atomically | Less overhead for headers |

PostgreSQL has 8 KiB, InnoDB 16, SQLite 4. **Assessment:** 8 KiB is a middle choice without a surprise; its drawback is that most drives guarantee only 4 KiB to arrive whole (section 6.9).

Page numbers have 32 bits. 2³² × 8 KiB = 32 TiB is therefore the largest database.

### The common header

```text
0          4          8                 16     18     20        24
| checksum | page id  | page LSN        | type | flags| reserved |  content …
```

**Checksum.** CRC32C over all other bytes. It finds bits that have changed: every single one, every pair, every burst up to 32 bits, and others with a probability of 1 − 2⁻³².

**Page id.** What a checksum cannot find is a *correct page in the wrong place*. If the drive puts page 500 where 700 belongs, its checksum is right. Its number is not.

**LSN.** The last log record that changed this page. Two questions are answered with it: *May this page be written yet?* ([chapter 13](13_write_ahead_logging.md)) and *Does it already contain this change?* ([chapter 14](14_crash_recovery_and_aries.md)).

**Worked example: a flipped bit.** Page 7 is written with checksum `C`. A cosmic ray, or a worn cell, turns one bit in row 3. On reading, Slate computes the CRC again and gets something else: `Corruption: checksum mismatch on page 7`. Without a checksum you would get a wrong balance, and no error at all.

**Where the check happens:** [`DiskManager::ReadPage`](../../src/storage/disk/disk_manager.cpp#L182) on every read from disk; [`DiskManager::WritePage`](../../src/storage/disk/disk_manager.cpp#L198) seals the page when writing. A hit in the buffer pool costs no check.

### Why no `struct` is laid over the bytes

```cpp
auto* h = reinterpret_cast<PageHeader*>(buffer);   // looks simple, has three faults
```

[Chapter 3](03_cpp_foundations.md) explains them: alignment, padding, and undefined behaviour. Slate copies each number with `memcpy`, which compiles to one instruction.

## 6.3 The file

```text
page 0          page 1          page 2 …
| header copy A | header copy B | catalog, tables, indexes, free pages, mixed |
```

**Two headers.** The header says how many pages there are, where the free list begins, and where the catalog starts. It is overwritten at every checkpoint, and a write can be interrupted. If there were one copy, a crash at that moment would lose everything. So each write goes to the *older* copy.

| Step | Copy A | Copy B | On opening |
|---|---|---|---|
| Before | generation 4 | generation 5 | B |
| During writing 6 into A | torn, checksum wrong | generation 5 | B |
| After | generation 6 | generation 5 | A |

There is no fourth line. The idea is old, simple, and worth remembering: *never overwrite the only good copy*. [`DiskManager::LoadExisting`](../../src/storage/disk/disk_manager.cpp#L105) chooses, [`DiskManager::WriteHeaderLocked`](../../src/storage/disk/disk_manager.cpp#L346) writes.

**Free pages** form a chain: each contains the number of the next. To allocate, take the first; if there is none, extend the file ([`DiskManager::AllocatePage`](../../src/storage/disk/disk_manager.cpp#L261)). The file grows by 64 pages at a time, since asking the file system for space costs more than the space.

**What a crash does to it.** Allocation is not logged. After a crash Slate forgets the free list, since a page might be on it *and* in use. Pages are lost for good that way. The choice between losing space and giving a page to two owners is no choice.

## 6.4 Slotted pages

**The problem.** Rows have different lengths. They grow, shrink and disappear. Yet every index stores addresses of rows. If the address were the byte position, then no row could ever move, and gaps could never be closed.

**Intuition.** A cloakroom. You do not get told "third hook from the left", you get number 17. The attendant may move your coat; number 17 remains yours.

```text
0        24         36                                               8192
| common | slotted  | slot 0 | slot 1 | slot 2 | → free ← | row 2 | row 1 | row 0 |
| header | header   |  4 bytes each              growing towards each other
```

A slot has 32 bits: position (16), length (14), state (2). An address, a **RID**, is *(page, slot)*. The directory grows from the front, the rows from the back, and what lies between is free, however the two share it.

**Worked trace.** An empty page; every number was checked with the program.

| Step | Directory | `free_ptr` | Free in one piece |
|---|---|---|---|
| empty | | 8,192 | 8,156 |
| insert 100 bytes | 0: (8092, 100) | 8,092 | 8,052 |
| insert 200 | 1: (7892, 200) | 7,892 | 7,848 |
| insert 50 | 2: (7842, 50) | 7,842 | 7,794 |
| delete slot 1 | 1: *tombstone* | 7,842 | 7,794, plus 200 in a gap |
| compact | 2: (8042, 50) | 8,042 | 7,994 |

After compacting, the third row has moved by 200 bytes, and is still slot 2. No index noticed.

**Complexity.** Reading a row O(1). Inserting O(slots), since Slate searches for an empty slot, although in normal operation there never is one. Compacting O(n log n) for sorting by position.

**Four states** ([`SlotState`](../../src/storage/page/slotted_page.h#L47)): *normal*; *tombstone*, deleted; *forwarded*, moved to another page; *empty*, made by recovery only.

**Why are the slots of deleted rows not used again?** Suppose slot 1 were given to a new row at once. An index entry of the *old* row might still exist, or come back by a rollback, and would now lead to a stranger. Slate avoids the question by never reusing one. The price: 4 bytes for each deleted row, for ever (R-27). A database with `VACUUM` first removes the index entries and then frees the slot.

## 6.5 A row that grows

A row of 100 bytes gets a longer text and needs 300. The page is full. Three ways out:

| | What happens | Price |
|---|---|---|
| Move it and correct all indexes | The RID changes | Every update touches every index |
| Move it, leave its new address behind | The RID stays | One more page when reading |
| Leave it, put only the long value elsewhere | The RID stays | A second format (*overflow pages*, TOAST in PostgreSQL) |

Slate takes the second. The old slot becomes *forwarded* and holds 6 bytes, the new address. The copy is marked, so that a scan does not deliver the row twice.

**Never more than one hop:** if the row moves again, the *original* slot is corrected, not the copy.

| Event | Slot (5,2) | (9,0) | (12,3) |
|---|---|---|---|
| inserted | row | | |
| grows | → (9,0) | copy | |
| grows again | → (12,3) | tombstone | copy |

A chain of hops would make reading slower with every update. [`TableHeap::UpdateTuple`](../../src/storage/table/table_heap.cpp#L256) has the details, also why the log records are written in just this order.

## 6.6 Rows as bytes

```text
| header 24 | null bits | fixed-width columns | offsets (n+1) × 2 | variable data |
```

**The point of the order.** All columns of fixed width come first, whatever the order in `CREATE TABLE`. So the position of `age` is a *constant*, worked out once per table, and reading it is one addition and one load, even if ten texts stand before it in the table.

`(id INTEGER, name VARCHAR, age INTEGER, city VARCHAR)` with `(7, 'Ada', NULL, 'Rom')`:

| Bytes | Content |
|---|---|
| 0–23 | header |
| 24 | null bits: the third is set |
| 25–28 | `id` = 7 |
| 29–32 | `age`, zeros |
| 33–38 | offsets 39, 42, 45 |
| 39–44 | `AdaRom` |

There is one offset more than there are texts. So *every* length is `offset[i+1] − offset[i]`, without a special case for the last. A small trick, worth having ready.

**24 bytes of header for 21 bytes of content** is much. They were reserved for MVCC and are unused, except for one flag. In a table of a hundred million rows they are 2.4 GB.

**Row or column?** Slate keeps a row together. An analytical database keeps a *column* together.

| | Row store | Column store |
|---|---|---|
| Read one row completely | one page | one page per column |
| Sum one column of 50 | reads all 50 | reads one |
| Compression | poor | very good: neighbours are alike |
| Insert | one place | one place per column |

For single orders and customers, rows are right. The project's design document names this trade-off and the choice.

## 6.7 A table

A table is a chain of pages; each knows the next. Rows are in no order: a *heap*.

**Inserting.** Slate remembers the page where the last row went and tries there. Full: next page. End of the chain: a new page, which is first formatted, then filled, and *then* linked. If the crash comes in between, a page is lost, which is harmless. In the other order the chain would lead to a page without a format.

**This simplicity has three costs,** all measured:

| | Effect |
|---|---|
| R-8 | After opening, the hint is gone. The first insert walks the whole table and marks every page as changed |
| R-32 | The hint only moves forward: space freed by `DELETE` is not used again in the same session |
| R-7 | A row that fits in no page still costs a page |

The common remedy is a **free space map**: for each page one byte saying about how much is free. 8 KiB of map cover 64 MiB of table.

**Scanning.** The iterator *copies* a page and then works on the copy, without holding anything.

| Copy the page | Hold a latch on it |
|---|---|
| 8 KiB copied, about 0.2 µs | Nothing copied |
| Writers are never kept waiting | Writers wait as long as the consumer takes |
| No danger if the consumer itself wants pages | Danger of deadlock |

Since a page holds a hundred rows, the copy costs 2 ns per row. I consider that well chosen.

## 6.8 Two case studies

### The row that no longer fitted

*Commit `f2fb2a2`.* A page had 300 free bytes, in three gaps. A row of 250 came; the page was compacted, and the row fitted. Compacting is not logged, because it changes nothing one can see. Then the crash. Recovery took the *old* page from the disk, with its three gaps, and repeated "put 250 bytes into slot 9". No room. The database could not be opened.

**The lesson.** A log record says what happened. Whatever it silently relied on must be established again when repeating. The remedy: redo compacts when necessary.

### The rollback that failed

*Commit `915b0f7`.* A transaction deletes one large row, then inserts many small ones into the space. `ROLLBACK` removes the small ones; their slots remain, 4 bytes each. Now the large row no longer fits, although it did before. A rollback that can fail is a contradiction in itself.

**The lesson.** Undo needs *resources*, and they must still be there. The remedy: slots at the end which the transaction itself added can go, since nobody else knows them ([`SlottedPage::DropDeadTail`](../../src/storage/page/slotted_page.cpp#L359)).

## 6.9 Torn pages

A page is 8 KiB. If the power fails while it is written, the first 4 KiB may be new and the rest old. That is a *torn page*.

Slate *detects* it, by the checksum. It does not *repair* it, and since recovery must read the page to look at its LSN, the database cannot be opened (R-5). [Chapter 14](14_crash_recovery_and_aries.md) shows the experiment and the ways out.

## 6.10 The operating system's part

`write` copies bytes into the kernel's memory and returns. They are not on the disk. `fsync` asks for that, and even then the drive may keep them in its own memory.

| Call | Meaning | Slate uses it |
|---|---|---|
| `pwrite` | to the kernel | for every page |
| `fdatasync` (Linux) | to the drive, durable | log, header |
| `fsync` (macOS) | to the drive, **not** necessarily durable | only if the next is missing |
| `F_FULLFSYNC` (macOS) | durable | log, header |
| `fsync` on the *directory* | the file's name is durable | after creating and renaming |

The line on macOS surprises most people. Apple's documentation says it plainly: `fsync` does not make the drive empty its own cache.

**After a failed `fsync` do not try again.** Linux may mark the pages as clean although they were not written; the second call then reports success. PostgreSQL discovered this in 2018. Slate keeps the first error and stops.

**`flock`** makes sure that only one process has the database open. The kernel releases it when the process dies, so no stale lock file remains.

## 6.11 Common mistakes

1. *"`write` returned, so it is saved."* It is in the kernel's memory.
2. *"A checksum protects the data."* It detects. To repair, you need another copy.
3. *"The RID is where the row is."* It is where the row's slot is.
4. *"Deleting makes the file smaller."* It makes a gap.
5. *"The header can be updated in place, it is small."* It is the one thing you cannot lose.

## 6.12 Exercises

1. How many rows of 45 bytes fit in a page? (8,192 − 36) / (45 + 4) = 166.
2. `Validate` in [`slotted_page.cpp`](reference/src/storage/page/slotted_page.cpp.md) compares only neighbours after sorting. Why is that enough?
3. Design a free space map. How large is it for a table of 1 TiB? When may it be wrong, and why does that not matter? *(128 MiB with one byte per page. It is a hint: a wrong entry costs one page access.)*
4. Write a slotted page with `Insert`, `Delete`, `Get` and `Compact`, in under 100 lines. Test it against a `std::map<int, std::string>` with random operations.
5. What would have to change for pages of 16 KiB? *(Positions have 16 bits, enough up to 64 KiB; lengths have 14 bits, up to 16,383: just enough.)*
