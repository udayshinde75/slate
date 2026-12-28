# ADR-0001: Target macOS on Apple Silicon only

## Status
**SUPERSEDED by [ADR-0005](0005-linux-only.md) (2026-08-01).** Retained for the record: the principle
was right, the execution was not -- the macOS implementation this ADR argued for was never compiled.

Originally accepted 2026-07-29, superseding the cross-platform goal in the original design brief.

## Context
The initial plan targeted Windows, Linux and macOS. Phase 0 produced a Win32 `FileHandle`
implementation that was written but **never compiled**, because no Windows machine was in the loop.

A database engine's core guarantee is durability, and durability is platform-specific in ways that
do not degrade gracefully:

- `fsync()` on macOS returns before the drive flushes its volatile write cache. Only
  `fcntl(F_FULLFSYNC)` is durable.
- Linux's `fsync` error reporting clears the dirty bit on failure, so a retry can "succeed" while
  the data is gone.
- Windows `FlushFileBuffers` has different ordering semantics again.

Untested platform code in a storage engine is worse than absent platform code: it looks like a
supported configuration, and it will silently lose committed transactions rather than fail loudly.

## Decision
Support **macOS 13+ on arm64 only**. Intel Macs are out of scope.

`src/storage/disk/file_handle_darwin.cpp` is the product implementation and uses macOS primitives
directly with no `#ifdef` ladder: `F_FULLFSYNC`, `F_BARRIERFSYNC`, `F_NOCACHE`, `F_RDAHEAD`,
`F_PREALLOCATE`.

A second implementation, `file_handle_hosttest.cpp`, is compiled **only** under
`-DSLATE_HOST_TESTING=ON` and only on non-Apple hosts. It exists so the ~95% of the engine that is
portable C++ (buffer pool, B+ tree, parser, optimizer, executor) can be compiled and tested on a
Linux CI container. It is not a supported platform and makes no durability promise. This is not a
portability compromise: the design already requires `InMemoryDiskManager` and
`FaultInjectingDiskManager` test doubles for phase 7 crash testing, so a non-Darwin file backend is
a test double the architecture needs regardless.

`CMakeLists.txt` hard-errors on a non-Apple host unless the flag is passed, so the unsupported
configuration cannot be entered by accident.

## Consequences
**Gained**
- macOS primitives used directly and correctly, rather than through a lowest-common-denominator seam.
- Platform constants become facts instead of guesses: 128-byte cache line, 16 KiB VM page.
- ~190 lines of unverifiable Win32 code deleted.
- Every supported configuration is covered by CI on `macos-14` (Apple Silicon) runners.

**Lost**
- "Cross-platform" is no longer a claim this project can make. That was a resume bullet; it is now
  traded for a durability story that is actually true, which is the better trade for a database.
- Anyone wanting Linux or Windows must write a `FileHandle` implementation. The interface is
  unchanged and is the single seam, so this is a contained task (~200 lines), not a port.

## Alternatives considered
- **Keep all three, test only macOS.** Rejected: this is the status quo that produced uncompiled
  Win32 code, and it advertises support that does not exist.
- **Keep Linux, drop Windows.** Reasonable, and the cheapest option since the POSIX paths largely
  coincide. Rejected because supporting Linux properly means `O_DIRECT` alignment rules and the
  fsync-error-reporting problem, both of which need real testing to get right.
- **Abstract durability behind a `Durability` strategy interface.** Rejected as premature: there is
  one platform, so the interface would have one implementation and would only obscure the syscalls
  that matter most.

## Revisit if
A second platform becomes a genuine requirement, or CI gains a Windows/Linux runner that can run
the phase 7 crash matrix rather than just compile the code.
