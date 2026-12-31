# `src/storage/disk/file_handle.h`

**Why it exists.** An open file as an object, with reading and writing at given positions and a clear statement of what "written" means. **Used by** the disk manager and the log manager. **Implemented in** [`file_handle_posix.cpp`](file_handle_posix.cpp.md). Without it, system calls and their special cases would be spread over the engine.

### `OpenFlags`

<!--facts-->**Where** [file_handle.h:17–25](../../../../../../src/storage/disk/file_handle.h#L17)<!--/facts-->

What to open a file for. A scoped enumeration whose values are single bits, so they can be combined. Scoped enumerations have no `|` of their own; the file defines one, together with `HasFlag`.

`kNoCache` and `kRandomAccess` are never acted upon: `FileHandle::Open` does not look at them (finding R-26). `DiskManagerOptions::no_cache` therefore does nothing, although its comment promises `F_NOCACHE`.

### `SyncMode`

<!--facts-->**Where** [file_handle.h:43–48](../../../../../../src/storage/disk/file_handle.h#L43)<!--/facts-->

How far `Sync` goes. This is the most important type in the file, as durability depends on it.

| Value | Linux | macOS | For |
|---|---|---|---|
| `kNone` | nothing | nothing | Tests and benchmarks |
| `kBarrier` | `fdatasync` | `F_BARRIERFSYNC` | Ordering only |
| `kFull` | `fdatasync` | `F_FULLFSYNC` | Commits |

Background: `write` only copies data to the operating system's cache. `fsync` on Linux asks the drive to empty its own cache too; on macOS it does not, which is why macOS has `F_FULLFSYNC`. [Chapter 13](../../../../13_write_ahead_logging.md) explains the whole path from `write` to the storage cells.

### `FileHandle`

<!--facts-->**Where** [file_handle.h:52–105](../../../../../../src/storage/disk/file_handle.h#L52)<!--/facts-->

**Purpose.** Owns one file descriptor. The textbook example of RAII: a resource whose lifetime is that of an object.

| Member | Purpose | Invariant |
|---|---|---|
| `fd_` | The descriptor; −1 if none | Belongs to exactly one handle |
| `handle_` | The same for Windows; no implementation exists | |
| `path_` | For error messages | |

**Ownership.** Moving hands the descriptor over and leaves −1; copying is forbidden, or two objects would close the same number, and the second might hit a file opened by someone else in the meantime.

**Threads.** `ReadAt` and `WriteAt` can run at once from many threads: `pread` and `pwrite` take the position as an argument, whereas `read` and `write` share one position per file. Opening, moving and closing need exclusive use.

**Errors.** The destructor closes and ignores errors; who wants to know calls `Close`. Using a closed handle is a programming error and aborts.

**Alternatives.** `std::fstream` has a shared position, its own buffer, and no way to sync. `mmap` leaves it to the operating system *when* a changed page is written, so the rule "log first" cannot be kept. [Chapter 7](../../../../07_buffer_pool.md) goes into it.

| Function | Defined | What it does |
|---|---|---|
| `operator\|` | [file_handle.h:27–29](../../../../../../src/storage/disk/file_handle.h#L27) | Combines flags. |
| `HasFlag` | [file_handle.h:30–32](../../../../../../src/storage/disk/file_handle.h#L30) | Is a flag in the set? |
| `FileHandle::FileHandle` | [file_handle.h:54](../../../../../../src/storage/disk/file_handle.h#L54), [file_handle.h:57](../../../../../../src/storage/disk/file_handle.h#L57) | Closed handle; no copying. The move constructor is in the other file. |
| `FileHandle::operator=` | [file_handle.h:58](../../../../../../src/storage/disk/file_handle.h#L58) | No copying. |
| `FileHandle::path` | [file_handle.h:96](../../../../../../src/storage/disk/file_handle.h#L96) | The path given to `Open`. |

## Tests

`tests/unit/storage/file_handle_test.cpp`.
