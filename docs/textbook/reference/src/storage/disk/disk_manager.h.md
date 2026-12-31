# `src/storage/disk/disk_manager.h`

**Why it exists.** Translates page numbers into positions in the file, checks every page it reads, and keeps account of which pages are free. **Used by** the buffer pool and the engine. **Implemented in** [`disk_manager.cpp`](disk_manager.cpp.md). It knows nothing about the contents of a page, which is why heap, index and catalog can all sit on it.

### `DiskManagerOptions`

<!--facts-->**Where** [disk_manager.h:27–36](../../../../../../src/storage/disk/disk_manager.h#L27)<!--/facts-->

| Member | Default | Meaning |
|---|---|---|
| `before_use` | empty | Called with the header of an existing file, locked but not yet changed. The engine opens the log here: if that fails, the database stays as it was |
| `create_if_missing`, `error_if_exists` | true, false | |
| `sync_mode` | `kFull` | |
| `no_cache` | false | Has no effect |
| `extend_chunk_pages` | 64 | Pages added when the file grows |

### `DiskStats`

<!--facts-->**Where** [disk_manager.h:38–44](../../../../../../src/storage/disk/disk_manager.h#L38)<!--/facts-->

Plain counters, a copy at one moment. The counters are read one after the other, so they need not fit together exactly.

### `DiskManager`

<!--facts-->**Where** [disk_manager.h:46–148](../../../../../../src/storage/disk/disk_manager.h#L46)<!--/facts-->

**Purpose.** One open database file.

| Member | Purpose | Protected by |
|---|---|---|
| `file_` | The file | Safe for reading and writing at once |
| `header_` | The current header, in memory | `alloc_latch_`, but see below |
| `options_`, `path_` | | Fixed after opening |
| `alloc_latch_` | One mutex for allocation and header | |
| `capacity_pages_` | Pages the file has room for; at least `page_count` | `alloc_latch_` |
| `opened_cleanly_` | Did the last process close properly? | Fixed after opening |
| `closed_` | `Close` has run | — |
| `clean_on_close_` | May `Close` say "clean"? | — |
| counters | Diagnostics | Atomic, relaxed |

**Invariants.**
1. Every page below `capacity_pages_` has a valid checksum, even if it was never used.
2. The free list has no circle and holds only pages of type `kFree`.
3. While the file is in use, the newest header says "not clean". So every death of the process is seen at the next start.

**Construction** only through `Open`, which returns a finished object or an error. The constructor is private because a half-opened manager must not exist.

**Destructor.** Calls `Close` if that has not happened. That also happens after a *failed* `Open`, with severe consequences: see [`DiskManager::~DiskManager`](disk_manager.cpp.md).

**A gap in the protection.** `mutable_header` gives out a reference that is used without the latch. The engine does so only while opening and at a checkpoint with no transaction open, so no race was found, but the class cannot enforce it.

| Function | Defined | What it does |
|---|---|---|
| `DiskManager::~DiskManager` | [disk_manager.h:48](../../../../../../src/storage/disk/disk_manager.h#L48) | Declared here. |
| `DiskManager::DiskManager` | [disk_manager.h:49](../../../../../../src/storage/disk/disk_manager.h#L49), [disk_manager.h:123](../../../../../../src/storage/disk/disk_manager.h#L123) | Private; no copying. |
| `DiskManager::operator=` | [disk_manager.h:50](../../../../../../src/storage/disk/disk_manager.h#L50) | No copying. |
| `DiskManager::header` | [disk_manager.h:102](../../../../../../src/storage/disk/disk_manager.h#L102) | The header in memory. |
| `DiskManager::mutable_header` | [disk_manager.h:105](../../../../../../src/storage/disk/disk_manager.h#L105) | The same, to change. Becomes durable with `Checkpoint`. |
| `DiskManager::set_clean_on_close` | [disk_manager.h:111](../../../../../../src/storage/disk/disk_manager.h#L111) | The engine turns it off until everything promised by the log is in the file. |
| `DiskManager::opened_cleanly` | [disk_manager.h:115](../../../../../../src/storage/disk/disk_manager.h#L115) | See above. Used by tests; the engine always runs recovery, which finds an empty log after a clean end. |

## Tests

`tests/unit/storage/disk_manager_test.cpp` (21 tests).
