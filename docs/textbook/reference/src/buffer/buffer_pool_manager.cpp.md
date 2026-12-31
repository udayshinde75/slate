# `src/buffer/buffer_pool_manager.cpp`

**Why it exists.** The buffer pool of [`buffer_pool_manager.h`](buffer_pool_manager.h.md).

### `BufferPoolShard::FetchPage`

<!--facts-->**Where** [buffer_pool_manager.cpp:144–240](../../../../../src/buffer/buffer_pool_manager.cpp#L144) · **Called by** `BufferPoolManager::FetchPage`, `BufferPoolShard::AdoptNewPage` · **Calls** `BufferPoolShard::FlushFrameLocked`, `BufferPoolShard::PickVictim`, `DiskManager::ReadPage`, `Frame::StopUnpinnedReads`, `Replacer::RecordAccess`, `Replacer::Remove`, `Replacer::SetEvictable` · **Runs in the tests** 4,935,054<!--/facts-->

The heart of the pool. Under the shard's latch:

1. **Is the page here?** If its frame is loading, wait and start again. Otherwise pin it, tell the replacer, done: a hit.
2. **A frame is needed.** From the free list, or a victim. None: `kBufferPoolFull`.
3. **The victim is dirty.** Write it back, *without* the latch. Then look again: has someone brought in the wanted page meanwhile? Has the frame been fetched or changed again? If so, back to 1.
4. **Take the frame.** Stop unpinned reads, change the page table, mark as loading, pin.
5. **Read, without the latch.** Those who want the same page wait on the condition variable instead of reading it a second time.
6. Success: valid, wake all. Failure: give the frame back, wake all; the next in line tries for itself.

**Case study, commit `b9ea0f2`.** In step 3 the check after the write was once missing. Thread A wants page 7 and writes back its victim. Meanwhile thread B fetches page 7 into another frame. A comes back and loads page 7 *once more*. Now there are two copies, and changes to one are lost. Lesson: *after giving up a latch, everything known before is only an assumption.*

**Cost.** Hit: a hash lookup and some bookkeeping under a latch. Miss: one read, and one write if the victim was dirty.

### `BufferPoolShard::FlushFrameLocked`

<!--facts-->**Where** [buffer_pool_manager.cpp:86–119](../../../../../src/buffer/buffer_pool_manager.cpp#L86) · **Called by** `BufferPoolShard::FetchPage`, `BufferPoolShard::FlushAll`, `BufferPoolShard::FlushPage` · **Calls** `DiskManager::WritePage`, `LogFlushInterface::EnsureFlushed`, `PageHeader::Decode`, `Replacer::SetEvictable`, `Status::operator=` · **Runs in the tests** 18,175<!--/facts-->

Writes a frame back.

1. Nothing to do if clean or not valid.
2. Mark as loading, pin, mark as *clean*, release the latch.
3. **Log first:** `EnsureFlushed(page's LSN)`.
4. Write.
5. Latch again. On an error, dirty again. Unpin, wake all.

It is marked clean *before* the write. If someone changes the page during it, the mark is set again and the change is not forgotten. If it were cleared afterwards, that change would be lost at the next eviction.

**Potential risk (R-33).** The function does not take the frame's *content* latch. For eviction this is right: nobody holds the page. But `FlushPage` and `FlushAll` also write *pinned* pages, and a writer may be changing one at that moment; a mixture of old and new would then reach the disk, with a checksum that does not match, and `SealPage` would race with the writer. **Verified:** the engine calls `FlushAll` only while opening, closing, or when no transaction is open, so it does not happen today. A checkpoint that runs beside transactions would hit it at once.

### `BufferPoolShard::PickVictim`

<!--facts-->**Where** [buffer_pool_manager.cpp:121–142](../../../../../src/buffer/buffer_pool_manager.cpp#L121) · **Called by** `BufferPoolShard::FetchPage` · **Calls** `Replacer::Evict`, `Replacer::RecordAccess`, `Replacer::SetEvictable` · **Runs in the tests** 35,644<!--/facts-->

Asks the replacer for victims. One that was recently read without a pin (`spared` > 0) is passed over, its counter lowered. If all are such, the first is taken after all. Those passed over are reported to the replacer again only at the end, or it would name them in a circle. Being named has erased their LRU-K history, so they return as if used once.

### `BufferPoolShard::Evict`

<!--facts-->**Where** [buffer_pool_manager.cpp:281–306](../../../../../src/buffer/buffer_pool_manager.cpp#L281) · **Called by** `BufferPoolManager::DeletePage`, `BufferPoolManager::DeletePageAfter`, `BufferPoolManager::ReclaimDeletedPages` · **Calls** `Frame::StopUnpinnedReads`, `Replacer::Remove`, `Status::InvalidArgument` · **Runs in the tests** 1,517<!--/facts-->

Removes a page whose number is being freed. Waits for running input and output; refuses if the page is pinned. A dirty page is dropped without writing.

### `BufferPoolManager::Create`

<!--facts-->**Where** [buffer_pool_manager.cpp:344–387](../../../../../src/buffer/buffer_pool_manager.cpp#L344) · **Called by** `Engine::Open`, `Fixture::Fixture` · **Calls** `AlignedSlab::Allocate`, `AlignedSlab::bytes`, `AlignedSlab::operator=`, `Status::InvalidArgument` · **Runs in the tests** 929<!--/facts-->

Decides on the number of shards: one per 64 frames, but at least one per core and at most 16 per core, rounded down to a power of two so that "modulo" becomes a bit mask.

**Worked example.** 64 MiB on 8 cores: 8,192 frames / 64 = 128 shards; limits 8 and 128; result 128 shards of 64 frames. With 1 MiB: 128 frames / 64 = 2, raised to 8 shards of 16 frames.

### `BufferPoolManager::NewPage`

<!--facts-->**Where** [buffer_pool_manager.cpp:449–454](../../../../../src/buffer/buffer_pool_manager.cpp#L449) · **Called by** `StructureChange::Allocate`, `TableHeap::Create`, `TableHeap::InsertTuple` · **Calls** `BufferPoolManager::ReclaimDeletedPages`, `BufferPoolManager::ShardFor`, `BufferPoolShard::AdoptNewPage`, `DiskManager::AllocatePage` · **Runs in the tests** 8,631<!--/facts-->

First frees whatever can be freed, then allocates a page on disk and fetches it. The page that was just written is *read* again; the comment in the header, "without the round-trip", is out of date.

### `BufferPoolManager::DeletePageAfter`

<!--facts-->**Where** [buffer_pool_manager.cpp:469–477](../../../../../src/buffer/buffer_pool_manager.cpp#L469) · **Called by** `BufferPoolManager::ReclaimDeletedPages`, `Engine::FreeStorage`, `StructureChange::Install` · **Calls** `BufferPoolManager::ShardFor`, `BufferPoolShard::Evict`, `DiskManager::DeallocatePage` · **Runs in the tests** 1,475<!--/facts-->

Freeing a page writes to the disk immediately, past the log. If the log record that made the page superfluous were lost in a crash, the old state would come back, and with it references to a page that is already free. So the page waits until the record is durable.

### `BufferPoolManager::ReclaimDeletedPages`

<!--facts-->**Where** [buffer_pool_manager.cpp:479–502](../../../../../src/buffer/buffer_pool_manager.cpp#L479) · **Called by** `BufferPoolManager::NewPage`, `Engine::TrimLog` · **Calls** `BufferPoolManager::DeletePageAfter`, `BufferPoolManager::ShardFor`, `BufferPoolShard::Evict`, `DiskManager::DeallocatePage`, `LogFlushInterface::GetFlushedLsn` · **Runs in the tests** 9,051<!--/facts-->

Frees those that are ready. A page that is still being read goes back into the queue.

### `BufferPoolManager::AllowUnpinnedReads`

<!--facts-->**Where** [buffer_pool_manager.cpp:409–437](../../../../../src/buffer/buffer_pool_manager.cpp#L409) · **Called by** `BPlusTree::StepDown` · **Calls** `BufferPoolManager::UnpinnedBucket`, `ReadPageGuard::frame`, `ReadPageGuard::page_id` · **Runs in the tests** 19,153<!--/facts-->

Enters a frame in the table of hints and sets `readable_as`. The caller holds a read guard, so no writer is around. Four entries per bucket; if all are in use, the page is read the ordinary way.

### `BufferPoolManager::FetchPageWrite`

<!--facts-->**Where** [buffer_pool_manager.cpp:444–447](../../../../../src/buffer/buffer_pool_manager.cpp#L444) · **Called by** `BPlusTree::Insert`, `BPlusTree::Remove`, `RecoveryManager::Redo`, `RecoveryManager::Undo`, `StructureChange::Fetch`, `TableHeap::ForwardSlot`, `TableHeap::InsertTuple`, `TableHeap::UpdateTuple`, `TableHeap::VacateSlot` and 1 more · **Calls** `BufferPoolManager::FetchPage` · **Runs in the tests** 2,256,193<!--/facts-->

Pins, then latches exclusively. The pin comes first, so the page cannot disappear while waiting for the latch, and the shard's latch is not held during the wait.

| Function | Defined | What it does |
|---|---|---|
| `MixPageId` | [buffer_pool_manager.cpp:19–24](../../../../../src/buffer/buffer_pool_manager.cpp#L19) | Spreads page numbers (the end of splitmix64). `page % shards` would send every 128th page to the same shard. |
| `AlignedSlab::~AlignedSlab` | [buffer_pool_manager.cpp:31–33](../../../../../src/buffer/buffer_pool_manager.cpp#L31) | Frees the memory. |
| `AlignedSlab::AlignedSlab` | [buffer_pool_manager.cpp:35–36](../../../../../src/buffer/buffer_pool_manager.cpp#L35) | Move. |
| `AlignedSlab::operator=` | [buffer_pool_manager.cpp:38–45](../../../../../src/buffer/buffer_pool_manager.cpp#L38) | Move assignment. |
| `AlignedSlab::Allocate` | [buffer_pool_manager.cpp:47–59](../../../../../src/buffer/buffer_pool_manager.cpp#L47) | Aligned memory, or an error instead of an exception. |
| `BufferPoolShard::BufferPoolShard` | [buffer_pool_manager.cpp:64–82](../../../../../src/buffer/buffer_pool_manager.cpp#L64) | Divides its part of the memory among frames; all on the free list. |
| `BufferPoolShard::AdoptNewPage` | [buffer_pool_manager.cpp:242–245](../../../../../src/buffer/buffer_pool_manager.cpp#L242) | Just calls `FetchPage`. |
| `BufferPoolShard::UnpinPage` | [buffer_pool_manager.cpp:247–255](../../../../../src/buffer/buffer_pool_manager.cpp#L247) | Notes "dirty", lowers the pin count; at zero the frame can be evicted. An unpin too many is ignored silently, which hides a mistake. |
| `BufferPoolShard::FlushPage` | [buffer_pool_manager.cpp:257–267](../../../../../src/buffer/buffer_pool_manager.cpp#L257) | Writes one page if dirty. |
| `BufferPoolShard::FlushAll` | [buffer_pool_manager.cpp:269–279](../../../../../src/buffer/buffer_pool_manager.cpp#L269) | Writes all dirty pages, one after the other, in the order of the frames and not of the file. |
| `BufferPoolShard::stats` | [buffer_pool_manager.cpp:308–318](../../../../../src/buffer/buffer_pool_manager.cpp#L308) | Copies the counters. |
| `BufferPoolShard::pinned_count` | [buffer_pool_manager.cpp:320–327](../../../../../src/buffer/buffer_pool_manager.cpp#L320) | Counts pinned frames. Tests use it to find leaked pins. |
| `PageGuard::Drop` | [buffer_pool_manager.cpp:332–339](../../../../../src/buffer/buffer_pool_manager.cpp#L332) | Unpins. Defined here, as it needs the complete class. |
| `BufferPoolManager::~BufferPoolManager` | [buffer_pool_manager.cpp:389–393](../../../../../src/buffer/buffer_pool_manager.cpp#L389) | Flushes everything, ignoring errors. |
| `BufferPoolManager::ShardFor` | [buffer_pool_manager.cpp:395–397](../../../../../src/buffer/buffer_pool_manager.cpp#L395) | The page's shard. |
| `BufferPoolManager::FetchPage` | [buffer_pool_manager.cpp:399–402](../../../../../src/buffer/buffer_pool_manager.cpp#L399) | Pin only. |
| `BufferPoolManager::UnpinnedBucket` | [buffer_pool_manager.cpp:404–407](../../../../../src/buffer/buffer_pool_manager.cpp#L404) | Where a page's hints begin. |
| `BufferPoolManager::FetchPageRead` | [buffer_pool_manager.cpp:439–442](../../../../../src/buffer/buffer_pool_manager.cpp#L439) | Pin and shared latch. |
| `BufferPoolManager::UnpinFrame` | [buffer_pool_manager.cpp:456–458](../../../../../src/buffer/buffer_pool_manager.cpp#L456) | Passed on to the frame's shard. |
| `BufferPoolManager::FlushPage` | [buffer_pool_manager.cpp:460–462](../../../../../src/buffer/buffer_pool_manager.cpp#L460) | Passed on. |
| `BufferPoolManager::FlushAll` | [buffer_pool_manager.cpp:464–467](../../../../../src/buffer/buffer_pool_manager.cpp#L464) | Shard after shard. Not a snapshot: pages may become dirty behind it. |
| `BufferPoolManager::DeletePage` | [buffer_pool_manager.cpp:504–507](../../../../../src/buffer/buffer_pool_manager.cpp#L504) | Evicts and frees at once; without waiting for the log. |
| `BufferPoolManager::set_log` | [buffer_pool_manager.cpp:509–512](../../../../../src/buffer/buffer_pool_manager.cpp#L509) | Attaches the log everywhere. |
| `BufferPoolManager::stats` | [buffer_pool_manager.cpp:514–527](../../../../../src/buffer/buffer_pool_manager.cpp#L514) | The sum over all shards. |
| `BufferPoolManager::pinned_count` | [buffer_pool_manager.cpp:529–533](../../../../../src/buffer/buffer_pool_manager.cpp#L529) | The sum over all shards. |

## Tests

See [`buffer_pool_manager.h`](buffer_pool_manager.h.md). Missing: a flush beside a writer, which would show R-33.
