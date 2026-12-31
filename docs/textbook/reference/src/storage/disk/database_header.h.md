# `src/storage/disk/database_header.h`

**Why it exists.** The database's own data sheet: format version, page size, where the catalog starts, which pages are free, how far the log had got. **Used by** the disk manager and the engine. **Implemented in** [`database_header.cpp`](database_header.cpp.md).

**The idea: two copies.** The header changes at every checkpoint, and a write can be torn by a crash. So there are two, in pages 0 and 1, each with a counter, `generation`. A write always goes to the older copy. Whatever happens during it, the other one is whole. On opening, the valid copy with the higher generation wins. File systems know the scheme as *ping-pong* or *double* superblocks; it is the simplest form of an atomic update.

**Constants.** `kMagic` marks the file as Slate's. `kFormatVersion` is 3; `kOldestReadableVersion` is 2. The size of a page is written into the file and compared, so that a build with other pages refuses it.

### `ChecksumAlgo`

<!--facts-->**Where** [database_header.h:32](../../../../../../src/storage/disk/database_header.h#L32)<!--/facts-->

Which checksum the pages carry. Only CRC32C exists. The value is stored and read, but never compared.

### `DatabaseFlags`

<!--facts-->**Where** [database_header.h:34–36](../../../../../../src/storage/disk/database_header.h#L34)<!--/facts-->

One flag: `kFlagCleanShutdown`.

### `DatabaseHeader`

<!--facts-->**Where** [database_header.h:38–77](../../../../../../src/storage/disk/database_header.h#L38)<!--/facts-->

| Member | Purpose |
|---|---|
| `uuid` | Random identity. Written, but compared with nothing: the log does not record which database it belongs to |
| `generation` | Increases with each write |
| `creation_unix_nanos` | Time of creation |
| `format_version`, `page_size`, `checksum_algo`, `flags` | See above |
| `catalog_root_page_id` | First page of the catalog's table of tables |
| `fsm_root_page_id` | Reserved for a map of free space; never used |
| `first_free_page_id` | Head of the list of free pages |
| `page_count` | Number of pages in use, "high-water mark". Always at least 2 |
| `last_checkpoint_lsn` | Where the log stood at the last checkpoint |
| `next_txn_id` | First free transaction number |

**A missing link.** If the log of another database is put next to a file, `last_checkpoint_lsn` catches it only by luck. Storing the `uuid` in the log's header would exclude it.

**A plain struct** with public members: any combination within the rules is meaningful, and the rules are checked when reading.

| Function | Defined | What it does |
|---|---|---|
| `DatabaseHeader::clean_shutdown` | [database_header.h:56–58](../../../../../../src/storage/disk/database_header.h#L56) | Reads the flag. |
| `DatabaseHeader::set_clean_shutdown` | [database_header.h:59–61](../../../../../../src/storage/disk/database_header.h#L59) | Sets or clears it. |
| `DatabaseHeader::SlotFor` | [database_header.h:64–66](../../../../../../src/storage/disk/database_header.h#L64) | Even generations go to page 0, odd ones to page 1. |

## Tests

`disk_manager_test.cpp`: either copy destroyed, both destroyed, a torn write, alternation. `tests/unit/api/constraints_test.cpp` opens a file of version 2 from `tests/data`.
