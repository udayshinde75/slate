# `src/storage/disk/file_handle_posix.cpp`

**Why it exists.** The system calls behind [`FileHandle`](file_handle.h.md), for Linux and macOS. Four places differ, chosen with `#if defined(__APPLE__)`: `Sync`, `Preallocate`, `SetReadAhead`, and that is all; [ADR-0007](../../../../../adr/0007-posix-both-platforms.md) gives the reasons for sharing one file. The comment at the top says three.

### `FileHandle::Open`

<!--facts-->**Where** [file_handle_posix.cpp:81–103](../../../../../../src/storage/disk/file_handle_posix.cpp#L81) · **Called by** `DiskManager::Open`, `LogManager::Open`, `LogManager::Reset`, `Reader::Open` · **Calls** `ErrnoStatus`, `HasFlag`, `Status::AlreadyExists`, `Status::NotFound` · **Runs in the tests** 1,764<!--/facts-->

Translates the flags into `open`'s. `O_CLOEXEC` keeps the descriptor out of programs started by this one; without it, a child process would keep the file and its lock. The rights are `0644`, so other users of the computer can read the database. For a database file, `0600` would be the more careful choice.

"No such file" and "exists already" have their own status codes; everything else is an I/O error with the system's text.

### `FileHandle::TryLock`

<!--facts-->**Where** [file_handle_posix.cpp:105–112](../../../../../../src/storage/disk/file_handle_posix.cpp#L105) · **Called by** `DiskManager::Open` · **Calls** `ErrnoStatus` · **Runs in the tests** 1,027<!--/facts-->

`flock` with `LOCK_EX | LOCK_NB`: exclusive, no waiting.

- The lock belongs to the *open file*, not to the process, so even a second `Open` in the same process is refused. The older `fcntl` locks belong to the process and disappear when *any* descriptor of the file is closed.
- The kernel releases it when the process ends, however it ends. No leftover lock file blocks the next start.
- It is advisory: a program that does not ask is not stopped.
- On network file systems it may not work across computers.

### `FileHandle::ReadAt`

<!--facts-->**Where** [file_handle_posix.cpp:114–131](../../../../../../src/storage/disk/file_handle_posix.cpp#L114) · **Called by** `DiskManager::ReadPageUnchecked`, `LogManager::FindEndOfRecords`, `LogManager::ReadFrom`, `LogManager::ValidateWalHeader`, `Reader::Read` · **Calls** `ErrnoStatus`, `Status::Corruption` · **Runs in the tests** 57,838<!--/facts-->

Reads exactly the wanted number of bytes, in a loop, because `pread` may return fewer. Interrupted by a signal (`EINTR`): try again. End of file: "corruption", since the caller only asks for what should exist.

### `FileHandle::WriteAt`

<!--facts-->**Where** [file_handle_posix.cpp:133–159](../../../../../../src/storage/disk/file_handle_posix.cpp#L133) · **Called by** `DiskManager::ExtendFileLocked`, `DiskManager::WriteHeaderLocked`, `DiskManager::WritePage`, `LogManager::FlushLocked`, `LogManager::WriteWalHeader` · **Calls** `ErrnoStatus`, `fault::OnWrite` · **Runs in the tests** 53,918<!--/facts-->

The same with `pwrite`. In addition, the place where tests make writes fail: `fault::OnWrite` can shorten a write or end the process ([`fault_injection.h`](fault_injection.h.md)). In normal builds it returns its argument.

A single `pwrite` of 8 KiB is *not* atomic when the power fails. Part of the page may be new, part old: a *torn page*. The checksum notices; what Slate does then is in [chapter 14](../../../../14_crash_recovery_and_aries.md) and finding R-5.

### `FileHandle::Sync`

<!--facts-->**Where** [file_handle_posix.cpp:161–190](../../../../../../src/storage/disk/file_handle_posix.cpp#L161) · **Called by** `DiskManager::DeallocatePage`, `DiskManager::Sync`, `DiskManager::WriteHeaderLocked`, `LogManager::FlushLocked`, `LogManager::TrimTornTail`, `LogManager::WriteWalHeader` · **Calls** `ErrnoStatus` · **Runs in the tests** 23,914<!--/facts-->

- **macOS:** `kBarrier` tries `F_BARRIERFSYNC`. Otherwise `F_FULLFSYNC`; where the file system does not know it, plain `fsync`, which is weaker. This happens *silently*: on such a file system, commits are less safe than promised and nobody is told.
- **Linux:** `fdatasync`. It leaves out metadata such as the time of change but includes the file size if that changed.

**A failure must not be repeated.** Linux reports a failed write-back once and may then regard the pages as clean, so a second `fsync` succeeds though the data is lost. PostgreSQL learned this in 2018 ("fsyncgate"). `FileHandle` only returns the error; that nobody retries is ensured further up, where [`LogManager`](../../recovery/log_manager.cpp.md) keeps the first error for good.

### `FileHandle::Preallocate`

<!--facts-->**Where** [file_handle_posix.cpp:192–218](../../../../../../src/storage/disk/file_handle_posix.cpp#L192) · **Called by** `DiskManager::ExtendFileLocked` · **Calls** `ErrnoStatus` · **Runs in the tests** 835<!--/facts-->

Reserves space, so that a full disk is noticed here and not during a later write.

- **Linux:** `posix_fallocate`.
- **macOS:** `F_PREALLOCATE`, then `ftruncate` for the length. Results of the first are ignored.

**Problem on macOS (R-20).** `F_PEOFPOSMODE` counts from the current end of the file, but `fst_length` is given the *total* size. Growing a 1 GiB database by 512 KiB asks for another gigabyte and more, and fails on a fairly full disk, unnoticed. In practice little is lost, since `ExtendFileLocked` writes the new pages at once.

### `FileHandle::SyncDirectory`

<!--facts-->**Where** [file_handle_posix.cpp:254–262](../../../../../../src/storage/disk/file_handle_posix.cpp#L254) · **Called by** `DiskManager::CreateNew`, `LogManager::Open`, `LogManager::Reset` · **Calls** `ErrnoStatus` · **Runs in the tests** 1,093<!--/facts-->

`fsync` on the directory that holds a file. A new file consists of its content and an entry in the directory; after a crash the content may be safe and the name gone. Used after creating the database and after renaming the log. On macOS this uses plain `fsync`, not `F_FULLFSYNC`, so exactly the last step of a durable rename is weaker than the rest.

| Function | Defined | What it does |
|---|---|---|
| `SyncModeName` | [file_handle_posix.cpp:54–61](../../../../../../src/storage/disk/file_handle_posix.cpp#L54) | A mode as text. Says `fdatasync` on macOS too, which is not what runs there. |
| `ErrnoStatus` | [file_handle_posix.cpp:45–50](../../../../../../src/storage/disk/file_handle_posix.cpp#L45) | An error number as a `Status`; a full disk has its own code. |
| `FileHandle::~FileHandle` | [file_handle_posix.cpp:63–65](../../../../../../src/storage/disk/file_handle_posix.cpp#L63) | Closes the file. |
| `FileHandle::FileHandle` | [file_handle_posix.cpp:67–68](../../../../../../src/storage/disk/file_handle_posix.cpp#L67) | Move: takes the descriptor and leaves −1, with `std::exchange`. |
| `FileHandle::operator=` | [file_handle_posix.cpp:70–77](../../../../../../src/storage/disk/file_handle_posix.cpp#L70) | Move assignment: closes its own file first; safe for `x = std::move(x)`. |
| `FileHandle::IsOpen` | [file_handle_posix.cpp:79](../../../../../../src/storage/disk/file_handle_posix.cpp#L79) | Is there a descriptor? |
| `FileHandle::Truncate` | [file_handle_posix.cpp:232–238](../../../../../../src/storage/disk/file_handle_posix.cpp#L232) | Sets the length. |
| `FileHandle::SetReadAhead` | [file_handle_posix.cpp:220–230](../../../../../../src/storage/disk/file_handle_posix.cpp#L220) | A hint about read-ahead. Never called by the engine (R-26). |
| `FileHandle::Size` | [file_handle_posix.cpp:240–245](../../../../../../src/storage/disk/file_handle_posix.cpp#L240) | The length, from `fstat`. |
| `FileHandle::Close` | [file_handle_posix.cpp:247–252](../../../../../../src/storage/disk/file_handle_posix.cpp#L247) | Closes; a second call does nothing. The descriptor counts as gone even on an error, because on Linux it is. |

## Tests

`file_handle_test.cpp`: short and long writes, reading past the end, exclusive creation, moving, every sync mode. Untested, because hard to provoke: `EINTR`, a full disk, a failed sync. A small library that replaces `fsync` through `LD_PRELOAD` could test the last.
