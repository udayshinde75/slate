# `src/storage/table/table_heap.cpp`

**Why it exists.** Inserting, reading, updating, deleting and scanning rows, each change with its log record. See [`table_heap.h`](table_heap.h.md).

**The pattern of every change**, under the page's write latch: change the page in memory → append the log record → write its LSN into the page. The log record comes *after* the change, which looks like a breach of "log first". That rule is about the *disk*: the buffer pool writes no page before the log has been flushed up to the page's LSN. And only after inserting is the slot number known that the record must contain.

**What if appending fails?** Then the page has changed without a record. Nothing repairs the page there and then. The log keeps its first error for good, so no commit succeeds afterwards, and after reopening the change is gone.

### `TableHeap::InsertTuple`

<!--facts-->**Where** [table_heap.cpp:78–164](../../../../../../src/storage/table/table_heap.cpp#L78) · **Called by** `Catalog::CreateView`, `Catalog::SetConstraints`, `Catalog::WriteColumnRows`, `Catalog::WriteIndexRow`, `Catalog::WriteTableRow`, `InsertRow`, `Run`, `TableHeap::UpdateTuple` · **Calls** `BufferPoolManager::FetchPageWrite`, `BufferPoolManager::NewPage`, `ConstSlottedPage::next_page`, `LockTableForWriteOnly`, `LogRecord::FormatPage`, `LogRecord::Insert`, `LogRecord::LinkPage`, `PageGuard::mutable_data`, `PageGuard::page_id` and 11 more · **Runs in the tests** 100,007<!--/facts-->

1. Longer than 16,383 bytes: refuse. The actual limit is lower, see below.
2. Start at the hinted page, or the first.
3. Try to insert. Fits: log, set the hint, done.
4. Does not fit: next page of the chain.
5. End of the chain: create a page, format it, insert the row, *then* link it. Three log records. The old page's latch is held all the time, so two threads cannot both append.

**Why the link comes last.** If the crash happens before, the page is merely lost. The other way round, the chain would lead to a page without a format.

**Three weaknesses.**

- **R-7: a leaked page per failed insert.** A row between 8,152 bytes (the most a page can hold) and 16,383 passes the first check, then fits nowhere, and at the end a new page is created for it, where it does not fit either. The page remains allocated and unlinked. 500 failed inserts used 508 pages (measured).
- **R-8: a slow first insert.** After opening there is no hint, so the first insert walks the entire chain, with *write* latches. That marks every page as changed, and each is written back. For a table of about 5,900 pages: 5,883 reads and 5,885 writes (measured) for one row.
- **R-32: freed space is not used again.** The hint only moves forward. The loop at line 95 provides for a second try from the first page, but the first try always ends by returning or by appending a page, so line 161 is never reached. Five rounds of "insert 5,000 rows, delete them all" grew the file from 80 pages after the first round to 298 (measured). Only reopening the database empties the hint, and then R-8 applies.

A *free-space map*, as in PostgreSQL, solves all three: for each page a byte with its free space, and an insert goes straight to a suitable one.

### `TableHeap::GetTuple`

<!--facts-->**Where** [table_heap.cpp:166–198](../../../../../../src/storage/table/table_heap.cpp#L166) · **Called by** `IndexScanExecutor::Next` · **Calls** `BufferPoolManager::FetchPageRead`, `ConstSlottedPage::Forward`, `ConstSlottedPage::Get`, `ConstSlottedPage::State`, `ConstSlottedPage::slot_count`, `RID::IsValid`, `ReadPageGuard::Drop`, `ReadPageGuard::data`, `RowLockInterface::LockRowForRead` and 5 more · **Runs in the tests** 201,472<!--/facts-->

Fetch the page, look at the slot, follow a forward address once. The first page is released before the second is latched, so no thread ever holds two. In the gap between, the row could move again; with table locks no writer is around then.

### `TableHeap::UpdateTuple`

<!--facts-->**Where** [table_heap.cpp:256–306](../../../../../../src/storage/table/table_heap.cpp#L256) · **Called by** `RowWriter::Update` · **Calls** `BufferPoolManager::FetchPageWrite`, `ConstSlottedPage::Forward`, `ConstSlottedPage::State`, `ConstSlottedPage::slot_count`, `LockForWrite`, `RID::IsValid`, `RID::ToString`, `Status::InvalidArgument`, `Status::NotFound` and 15 more · **Runs in the tests** 160,208<!--/facts-->

1. Try to overwrite in place.
2. Already moved: try at the current place.
3. Does not fit: insert the new version elsewhere, point the *original* slot there, remove the old copy.

**Why it never takes more than one hop:** in step 3 the original slot is changed, not the copy.

**Worked example.** Row A at (5,2) grows and moves to (9,0): slot (5,2) becomes a forward address, and the copy gets the mark. It grows again and goes to (12,3): slot (5,2) now points there, (9,0) becomes a tombstone. All indexes still say (5,2).

**Order of the log records** in a move: insert at the new place, change of the original slot, deletion of the old copy. Undoing goes backwards, so there is an intact row at every moment.

**Latches.** The block around step 1 ends before the insert, as the insert may choose the very same page, and a thread that latches a page twice waits for itself.

A row that has shrunk again stays where it is; it never moves back.

### `TableHeap::DeleteTuple`

<!--facts-->**Where** [table_heap.cpp:308–323](../../../../../../src/storage/table/table_heap.cpp#L308) · **Called by** `Catalog::DeleteRows`, `RowWriter::Delete` · **Calls** `BufferPoolManager::FetchPageRead`, `ConstSlottedPage::Forward`, `ConstSlottedPage::State`, `ConstSlottedPage::slot_count`, `LockForWrite`, `RID::IsValid`, `ReadPageGuard::data`, `Status::InvalidArgument`, `Status::NotFound` and 1 more · **Runs in the tests** 26,856<!--/facts-->

Read whether the row has moved; a tombstone at its address; and, if it moved, at the copy too.

### `TableHeap::LogAndStamp`

<!--facts-->**Where** [table_heap.cpp:47–59](../../../../../../src/storage/table/table_heap.cpp#L47) · **Called by** `TableHeap::ForwardSlot`, `TableHeap::InsertTuple`, `TableHeap::OverwriteSlot`, `TableHeap::VacateSlot` · **Calls** `LogManager::Append`, `PageHeader::Decode`, `PageHeader::Encode`, `SealPage` · **Runs in the tests** 289,281<!--/facts-->

Appends the record, moves the transaction's chain forward, writes the LSN into the page, and computes the checksum. The latter is wasted here, as `WritePage` computes it again.

### `TableIterator::FindRow`

<!--facts-->**Where** [table_heap.cpp:430–470](../../../../../../src/storage/table/table_heap.cpp#L430) · **Called by** `TableIterator::TableIterator`, `TableIterator::operator++` · **Calls** `ConstSlottedPage::Get`, `ConstSlottedPage::State`, `ConstSlottedPage::next_page`, `ConstSlottedPage::slot_count`, `TableIterator::CopyPage`, `TableIterator::Fail`, `TableIterator::ReadForwarded`, `Tuple::ref`, `TupleHeader::Decode` · **Runs in the tests** 2,326,149<!--/facts-->

From the current slot on: skip empty slots, tombstones and moved copies; for a forwarded slot, fetch the row; at the end of the page, copy the next one. A row is delivered where its original address is, exactly once.

### `TableIterator::ReadForwarded`

<!--facts-->**Where** [table_heap.cpp:397–428](../../../../../../src/storage/table/table_heap.cpp#L397) · **Called by** `TableIterator::FindRow` · **Calls** `BufferPoolManager::FetchPageRead`, `ConstSlottedPage::Forward`, `ConstSlottedPage::Get`, `ConstSlottedPage::State`, `ConstSlottedPage::slot_count`, `ReadPageGuard::data`, `ReadPageGuard::operator=`, `TableHeap::pool`, `Tuple::Copy` and 1 more · **Runs in the tests** 275,777<!--/facts-->

The copied page says "forwarded", but things may have changed since. So look at the *current* page, and hold its latch while reading the target: both moving and deleting first change the original slot, and for that they would need this latch.

**Case study, commit `8cd2c05`.** The row may have moved back to the page it came from. The function once latched the target page without comparing. Two shared latches on one page by one thread seem harmless, but between them a *writer* may queue up: it waits for the first latch to be released, and the second waits behind the writer. All stop for ever. Found by a test with several connections and a tiny buffer pool. Lesson: *never take a latch twice, not even a shared one.*

### `TableHeap::CountTuples`

<!--facts-->**Where** [table_heap.cpp:325–332](../../../../../../src/storage/table/table_heap.cpp#L325) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `TableHeap::Begin`, `TableHeap::End`, `TableIterator::operator!=`, `TableIterator::operator++`, `TableIterator::status` · **Runs in the tests** 20<!--/facts-->

Counts by scanning.

**A small mistake:** `status()` is checked inside the loop, where it is always OK. An error *ends* the loop, and the function returns the number so far as if it were the total. The check belongs after the loop. Used by tests and tools, and by the statistics test, not for query results.

| Function | Defined | What it does |
|---|---|---|
| `TableHeap::Create` | [table_heap.cpp:9–32](../../../../../../src/storage/table/table_heap.cpp#L9) | A first page, formatted and logged. |
| `TableHeap::Open` | [table_heap.cpp:34–36](../../../../../../src/storage/table/table_heap.cpp#L34) | Attaches to an existing chain. Does not touch the disk. |
| `LockForWrite` | [table_heap.cpp:65–69](../../../../../../src/storage/table/table_heap.cpp#L65) | IX on the table, X on the row; nothing without `locks`. |
| `LockTableForWriteOnly` | [table_heap.cpp:71–74](../../../../../../src/storage/table/table_heap.cpp#L71) | IX on the table. |
| `TableHeap::CaptureSlot` | [table_heap.cpp:201–213](../../../../../../src/storage/table/table_heap.cpp#L201) | The slot's old content, for the log. |
| `TableHeap::OverwriteSlot` | [table_heap.cpp:218–227](../../../../../../src/storage/table/table_heap.cpp#L218) | Step "overwrite", logged. |
| `TableHeap::ForwardSlot` | [table_heap.cpp:229–243](../../../../../../src/storage/table/table_heap.cpp#L229) | Step "becomes a forward address", logged. |
| `TableHeap::VacateSlot` | [table_heap.cpp:245–254](../../../../../../src/storage/table/table_heap.cpp#L245) | Step "becomes a tombstone", logged. |
| `TableHeap::CountPages` | [table_heap.cpp:334–343](../../../../../../src/storage/table/table_heap.cpp#L334) | Walks the chain. |
| `TableHeap::Begin` | [table_heap.cpp:348–358](../../../../../../src/storage/table/table_heap.cpp#L348) | A scan; a refused lock ends up in the iterator's status. |
| `TableIterator::TableIterator` | [table_heap.cpp:360–375](../../../../../../src/storage/table/table_heap.cpp#L360) | Copies the first page and looks for the first row. |
| `TableIterator::operator++` | [table_heap.cpp:377–383](../../../../../../src/storage/table/table_heap.cpp#L377) | The next row. |
| `TableIterator::Fail` | [table_heap.cpp:385–388](../../../../../../src/storage/table/table_heap.cpp#L385) | Notes the error and goes to the end. |
| `TableIterator::CopyPage` | [table_heap.cpp:390–395](../../../../../../src/storage/table/table_heap.cpp#L390) | Fetches a page and copies it. |

## Tests

See [`table_heap.h`](table_heap.h.md). None checks that freed space is used again, and none reads the page count after a refused insert.
