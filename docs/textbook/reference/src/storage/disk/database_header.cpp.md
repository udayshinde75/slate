# `src/storage/disk/database_header.cpp`

**Why it exists.** Turns a [`DatabaseHeader`](database_header.h.md) into bytes and back, field by field at fixed offsets.

| Offset | Bytes | Field | Offset | Bytes | Field |
|---|---|---|---|---|---|
| 0 | 24 | common page header | 84 | 4 | flags |
| 24 | 16 | magic (12 used) | 88 | 4 | catalog root |
| 40 | 4 | format version | 92 | 4 | free-space map (unused) |
| 44 | 4 | page size | 96 | 4 | first free page |
| 48 | 16 | uuid | 100 | 4 | page count |
| 64 | 8 | created | 104 | 8 | checkpoint LSN |
| 72 | 8 | generation | 112 | 8 | next transaction |
| 80 | 4 | checksum algorithm | 120 | — | zeros |

### `DatabaseHeader::EncodeToPage`

<!--facts-->**Where** [database_header.cpp:48–69](../../../../../../src/storage/disk/database_header.cpp#L48) · **Called by** `DiskManager::WriteHeaderLocked` · **Calls** `DatabaseHeader::SlotFor`, `InitializePage`, `SealPage`, `StoreU32`, `StoreU64` · **Runs in the tests** 3,958<!--/facts-->

Clears the page, writes the fields, computes the checksum *last*. `InitializePage` had already computed one for an empty page, which would now be wrong.

### `DatabaseHeader::DecodeFromPage`

<!--facts-->**Where** [database_header.cpp:71–113](../../../../../../src/storage/disk/database_header.cpp#L71) · **Called by** `DiskManager::LoadExisting`, `ReadBestHeader` · **Calls** `LoadU32`, `LoadU64`, `Status::Corruption` · **Runs in the tests** 795<!--/facts-->

Checks magic, version, page size and `page_count ≥ 2`, in this order, each with its own message. The caller must have verified the checksum. With a wrong magic number the comparison comes too late in practice: a foreign file already fails at the checksum, so the user reads "checksum mismatch" instead of "not a slate database".

| Function | Defined | What it does |
|---|---|---|
| `DatabaseHeader::GenerateUuid` | [database_header.cpp:34–46](../../../../../../src/storage/disk/database_header.cpp#L34) | 16 random bytes from `random_device`, mixed with the time. Not a UUID in the sense of RFC 9562, whose version bits are missing. |
