# `src/storage/disk/disk_manager.cpp`

**Why it exists.** Opening, page input and output, and page allocation; see [`disk_manager.h`](disk_manager.h.md).

### `DiskManager::Open`

<!--facts-->**Where** [disk_manager.cpp:34–71](../../../../../../src/storage/disk/disk_manager.cpp#L34) · **Called by** `Engine::Open`, `Fixture::Fixture` · **Calls** `DiskManager::CreateNew`, `DiskManager::LoadExisting`, `FileHandle::Open`, `FileHandle::TryLock`, `FileHandle::operator=`, `Status::AlreadyExists`, `Status::InvalidArgument`, `Status::NotFound`, `operator|` · **Runs in the tests** 1,029<!--/facts-->

1. Does the file exist? Compare with the options.
2. Open. A new file with `O_EXCL`: if another program creates it in between, this one fails instead of overwriting.
3. Lock it, before anything is read. A refused lock means another engine has it open.
4. `LoadExisting` or `CreateNew`.

An existing empty file counts as existing, and is refused as "too small". So `mktemp` followed by opening does not work (finding R-11). A crash between creating the file and writing the headers leaves the same state behind: a file that can be neither opened nor created again until someone deletes it.

### `DiskManager::~DiskManager`

<!--facts-->**Where** [disk_manager.cpp:26–32](../../../../../../src/storage/disk/disk_manager.cpp#L26) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `DiskManager::Close`, `FileHandle::IsOpen` · **Runs in the tests** 1,027<!--/facts-->

Calls `Close` unless that has happened, ignoring errors.

**Confirmed bug, critical (R-31): a failed open destroys data.** If `LoadExisting` returns an error, `Open` returns too, and the half-built object is destroyed. Its file is open and `closed_` is false, so the destructor calls `Close`, which writes a header: an empty one, of generation 1, which belongs in slot 1, i.e. bytes 8,192 to 16,383. The file was just refused as "not a database", and is damaged all the same.

Observed with `slate-cli` on scratch files:

| File given | Message | Afterwards |
|---|---|---|
| A 40,000-byte text file | "both header pages … are unreadable" | Bytes 8,193–16,384 overwritten |
| An 11-byte text file | "file is too small …" | 16,384 bytes long |
| A Slate database of a later format | "unsupported format version 9" | Its newest header replaced by an empty one |

A slip of the keyboard, `slate-cli report.pdf`, is enough. There is a second effect. A database whose header asks for more pages than the file has is refused as well, and its destructor then writes a header that says "clean". Were the file repaired afterwards, recovery would be skipped.

Only the path through `before_use` is protected, by setting `closed_ = true` (line 157); a test exists for exactly that path. **Repair:** start with `closed_ = true` and set it to false once the file has been opened successfully.

### `DiskManager::CreateNew`

<!--facts-->**Where** [disk_manager.cpp:76–100](../../../../../../src/storage/disk/disk_manager.cpp#L76) · **Called by** `DiskManager::Open` · **Calls** `DatabaseHeader::GenerateUuid`, `DiskManager::ExtendFileLocked`, `DiskManager::WriteHeaderLocked`, `FileHandle::SyncDirectory`, `NowUnixNanos` · **Runs in the tests** 626<!--/facts-->

Prepares a header with two pages in use, extends the file by a chunk of 64 pages, writes the header twice, once per slot, and syncs the directory so that the file's name survives a crash as well.

### `DiskManager::LoadExisting`

<!--facts-->**Where** [disk_manager.cpp:105–167](../../../../../../src/storage/disk/disk_manager.cpp#L105) · **Called by** `DiskManager::Open` · **Calls** `DatabaseHeader::DecodeFromPage`, `DatabaseHeader::clean_shutdown`, `DatabaseHeader::set_clean_shutdown`, `DiskManager::ReadPageUnchecked`, `DiskManager::WriteHeaderLocked`, `FileHandle::Size`, `Status::Corruption`, `VerifyPage` · **Runs in the tests** 400<!--/facts-->

1. At least two pages long?
2. Read both slots without the bounds check (there is no `page_count` yet), verify each, decode it, keep the one with the higher generation. An unreadable slot is no error as long as the other is fine.
3. The file must hold as many pages as the header claims.
4. `before_use`. On an error, mark the object as closed, so that nothing is written.
5. Write the header with the "clean" flag removed. From now on a crash is recognisable.

**Worked example.** Slot 0 has generation 4, slot 1 generation 5. The next write gets generation 6, so slot 0. If the power fails during it, slot 0 is torn, its checksum wrong, and generation 5 wins: the state before the write. If it completes, 6 wins. There is no third outcome.

### `DiskManager::ReadPage`

<!--facts-->**Where** [disk_manager.cpp:182–196](../../../../../../src/storage/disk/disk_manager.cpp#L182) · **Called by** `BufferPoolShard::FetchPage` · **Calls** `DiskManager::ReadPageUnchecked`, `Status::InvalidArgument`, `Status::OutOfRange`, `VerifyPage` · **Runs in the tests** 50,504<!--/facts-->

Checks the page number against `page_count` under the latch, reads without the latch, and verifies checksum, page number and type. So reads by several threads overlap. About 1 µs of the time goes to the checksum, which is why [`crc32c.cpp`](../../common/crc32c.cpp.md) uses the processor's instruction.

### `DiskManager::WritePage`

<!--facts-->**Where** [disk_manager.cpp:198–210](../../../../../../src/storage/disk/disk_manager.cpp#L198) · **Called by** `BufferPoolShard::FlushFrameLocked`, `DiskManager::AllocatePage`, `DiskManager::DeallocatePage` · **Calls** `FileHandle::WriteAt`, `SealPage`, `Status::InvalidArgument` · **Runs in the tests** 32,020<!--/facts-->

Seals the page (its number and the checksum) and writes it. The buffer is changed, so the caller must hold the page alone or pass a copy. Does not check the upper bound, unlike `ReadPage`. Not synced: durable only after `Sync`.

### `DiskManager::ExtendFileLocked`

<!--facts-->**Where** [disk_manager.cpp:215–243](../../../../../../src/storage/disk/disk_manager.cpp#L215) · **Called by** `DiskManager::AllocatePage`, `DiskManager::CreateNew`, `DiskManager::EnsurePageCount` · **Calls** `FileHandle::Preallocate`, `FileHandle::WriteAt`, `InitializePage` · **Runs in the tests** 834<!--/facts-->

Reserves the space, then writes all new pages in a single call as valid, empty pages. Writing them costs time, but no page of the file is then ever without a checksum, and tools can walk the whole file. Refuses more than 2³²−1 pages (32 TiB).

### `DiskManager::AllocatePage`

<!--facts-->**Where** [disk_manager.cpp:261–297](../../../../../../src/storage/disk/disk_manager.cpp#L261) · **Called by** `BufferPoolManager::NewPage` · **Calls** `DiskManager::ExtendFileLocked`, `DiskManager::ReadPageUnchecked`, `DiskManager::WritePage`, `InitializePage`, `LoadU32`, `PageHeader::Decode`, `PageTypeName`, `Status::Corruption`, `VerifyPage` · **Runs in the tests** 11,113<!--/facts-->

1. A free page: read it, verify that it is of type `kFree`, take its link as the new head, write it back empty.
2. Otherwise raise `page_count`, extending the file if necessary, and write the page.

The disk is accessed while holding the latch, so allocations by several threads queue up. Writing the page is strictly unnecessary for pages fresh from `ExtendFileLocked`; it is done to give them the right type.

**In a crash** the header in memory is lost, so allocations since the last checkpoint are forgotten. Redo raises the mark again (`EnsurePageCount`), and the engine discards the free list after a crash, as it may contain pages that are in use again. Those pages are then lost to the file for good, since there is no `VACUUM`. That is the safe way round: to leak a page is a nuisance, to give it away twice is a disaster.

### `DiskManager::DeallocatePage`

<!--facts-->**Where** [disk_manager.cpp:311–341](../../../../../../src/storage/disk/disk_manager.cpp#L311) · **Called by** `BufferPoolManager::DeletePage`, `BufferPoolManager::DeletePageAfter`, `BufferPoolManager::ReclaimDeletedPages` · **Calls** `DiskManager::ReadPageUnchecked`, `DiskManager::WritePage`, `FileHandle::Sync`, `InitializePage`, `PageHeader::Decode`, `Status::InvalidArgument`, `Status::OutOfRange`, `StoreU32`, `VerifyPage` · **Runs in the tests** 2,715<!--/facts-->

Refuses header pages, numbers out of range and pages that are already free. Then writes the page as `kFree` with a link to the old head, syncs, and only then makes it the head.

**Cost.** One sync per page. Dropping a table of 596 pages took 2.05 s on the test machine (finding R-10). Since the free list is discarded after a crash anyway, the order protects nothing that the header's own sync does not; a single sync for all pages would do.

| Function | Defined | What it does |
|---|---|---|
| `NowUnixNanos` | [disk_manager.cpp:17–22](../../../../../../src/storage/disk/disk_manager.cpp#L17) | The time. |
| `DiskManager::ReadPageUnchecked` | [disk_manager.cpp:172–180](../../../../../../src/storage/disk/disk_manager.cpp#L172) | Reads one page, checks only the buffer's size, counts. |
| `DiskManager::EnsurePageCount` | [disk_manager.cpp:299–309](../../../../../../src/storage/disk/disk_manager.cpp#L299) | For redo: raises `page_count` until a page is addressable. |
| `DiskManager::WriteHeaderLocked` | [disk_manager.cpp:346–361](../../../../../../src/storage/disk/disk_manager.cpp#L346) | Next generation, encode, write into its slot, sync. Needs the latch. |
| `DiskManager::Checkpoint` | [disk_manager.cpp:363–366](../../../../../../src/storage/disk/disk_manager.cpp#L363) | `WriteHeaderLocked` with the latch. |
| `DiskManager::Sync` | [disk_manager.cpp:368–372](../../../../../../src/storage/disk/disk_manager.cpp#L368) | Syncs the file, without the latch. |
| `DiskManager::Close` | [disk_manager.cpp:374–383](../../../../../../src/storage/disk/disk_manager.cpp#L374) | Writes the header, "clean" if allowed, and closes. A second call does nothing. The flag may be written although the data pages have not been synced separately; the header's own sync covers the whole file. |
| `DiskManager::page_count` | [disk_manager.cpp:388–391](../../../../../../src/storage/disk/disk_manager.cpp#L388) | The high-water mark, under the latch. |
| `DiskManager::stats` | [disk_manager.cpp:393–406](../../../../../../src/storage/disk/disk_manager.cpp#L393) | Copies the counters. |
| `DiskManager::CountFreeList` | [disk_manager.cpp:408–430](../../../../../../src/storage/disk/disk_manager.cpp#L408) | Walks the free list; finds circles by counting. For tests and diagnosis. |

## Tests

`disk_manager_test.cpp`: random allocation against a model, both header copies, bit errors, misdirected writes. **Missing:** comparing a file's bytes before and after a refused open, for a file that is not a database. That one test would have found R-31.
