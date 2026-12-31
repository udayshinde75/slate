# `include/slate/config.h`

**Why it exists.** One place for the numbers and names that every other file must agree on: the version, the page size, the width of each identifier, and the value that means "none". It includes nothing from Slate and almost every file includes it, directly or through `status.h`. Without it nothing compiles; with two copies of it, two parts of the engine could disagree about how wide a page id is on disk.

It contains no functions. Everything is `inline constexpr`, so each constant has one definition across the program and costs nothing at run time.

## Contents

| Name | Value | Why |
|---|---|---|
| `kVersionMajor`, `kVersionMinor`, `kVersionPatch` | 1, 2, 1 | The only place the version is written. `CMakeLists.txt` reads these lines with a regular expression, so their spelling matters: renaming one stops the configure step with a clear error. |
| `SLATE_PAGE_SIZE` | 8192 unless CMake says otherwise | A macro, because the value comes from the build. `slate_common` passes it on `PUBLIC`ly, so all of the program agrees. |
| `kPageSize` | `SLATE_PAGE_SIZE` | Typed form of the macro. Two `static_assert`s require a power of two between 512 and 65,536. |
| `kVmPageSize` | 4096 | Alignment of the buffer pool's memory. Apple Silicon uses 16 KiB virtual-memory pages, so on that machine the constant is smaller than the real page; the alignment is still valid, only less strict than the comment suggests. |
| `kCacheLineSize` | 64 | Padding against false sharing. Apple Silicon has 128-byte lines; `frame.h` writes 128 directly for that reason, while other users of this constant get 64. |
| `kMaxDatabaseBytes` | (2³² − 1) × page size | About 32 TiB at 8 KiB. Follows from 32-bit page ids. Nothing reads it; `DiskManager::ExtendFileLocked` enforces the limit by comparing page counts. |
| `kFileExtendChunkPages` | 64 | The file grows by 512 KiB at a time. |

Two checks deserve attention:

- `static_assert(std::endian::native == std::endian::little)` makes a big-endian build impossible instead of silently incompatible. The helpers in [`page_layout.h`](../../src/storage/page/page_layout.h.md) copy bytes in native order, so they are only "little-endian" because of this line.
- `static_assert(kVmPageSize >= kPageSize || kPageSize % kVmPageSize == 0)` keeps database pages from straddling VM pages unevenly.

### Identifier types

| Alias | Type | Invalid value | Note |
|---|---|---|---|
| `page_id_t` | `uint32_t` | `0xFFFFFFFF` | Also ends the free list and the heap's page chain |
| `slot_id_t` | `uint16_t` | none here | Enough for a 64 KiB page |
| `frame_id_t` | `uint32_t` | `0xFFFFFFFF` | Index into a shard's frames |
| `txn_id_t` | `uint64_t` | 0 | Never reused, not even across sessions |
| `lsn_t` | `uint64_t` | 0 | The log's 64-byte header guarantees that no record starts at 0 |
| `table_oid_t`, `index_oid_t` | `uint32_t` | `0xFFFFFFFF` for tables | One counter serves both |
| `column_id_t` | `uint16_t` | none here | Position of a column in its table |

These are aliases, not distinct types, so the compiler accepts a `frame_id_t` where a `page_id_t` is wanted. That is the main weakness of the file. A strong type (`enum class page_id_t : uint32_t {}` or a small wrapper) would turn that mistake into a compile error at no run-time cost, at the price of explicit conversions wherever ids are encoded.

## Design notes

- **Verified:** the comment above the page size says that "two database pages tile a 4 KiB filesystem block". It is the other way round: one 8 KiB page covers two 4 KiB blocks. That matters, because a page write is therefore *not* atomic on a disk with 4 KiB sectors. Torn pages are found by the checksum and repaired, where they can be, from page images in the log; see [chapter 14](../../../14_crash_recovery_and_aries.md).
- **Tests:** used everywhere; `slate_cli_version` in `tests/CMakeLists.txt` compares the version printed by the shell with the one CMake read.
