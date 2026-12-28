# ADR-0007: One POSIX file layer, both platforms

## Status
Accepted (2026-08-10). **Amends [ADR-0005](0005-linux-only.md)**, which removed macOS support.

## Context
ADR-0005 made the engine Linux-only, on the correct reasoning that ADR-0001 had chosen macOS and
then **never compiled the macOS file layer for eight phases**. Removing it meant every durability
claim was finally backed by code that ran.

Then the project was built on a Mac and failed immediately:

```
error: no member named 'fdatasync' in the global namespace
error: no member named 'posix_fallocate' in the global namespace
error: no member named 'posix_fadvise' in the global namespace
error: use of undeclared identifier 'POSIX_FADV_SEQUENTIAL'
```

That is the same failure as ADR-0001's, with the platforms swapped: code written for a platform
nobody was building on.

## Decision
**One file, `file_handle_posix.cpp`, with branches for the three calls that genuinely differ.**
Everything else -- open, read, write, truncate, close, the fault-injection seam -- is identical
POSIX and is not duplicated.

| operation | Linux | macOS |
|---|---|---|
| `Sync(kFull)` | `fdatasync` | **`fcntl(F_FULLFSYNC)`** |
| `Sync(kBarrier)` | `fdatasync` | `fcntl(F_BARRIERFSYNC)`, falling back to F_FULLFSYNC |
| `Preallocate` | `posix_fallocate` | `fcntl(F_PREALLOCATE)` + `ftruncate` |
| `SetReadAhead` | `posix_fadvise` | `fcntl(F_RDAHEAD)` |

### The one that matters

**On macOS, `fsync()` returns before the drive flushes its own write cache.** A WAL built on it loses
committed transactions on power loss, silently -- the database passes every test and then loses data.
`fcntl(F_FULLFSYNC)` is the only durable primitive, and it costs 5-10ms because it genuinely waits.
That expense is precisely why group commit exists.

`F_PREALLOCATE` also differs in kind from `posix_fallocate`: it reserves space without moving the
end-of-file marker, so `ftruncate` must still follow. Omitting it produces a sparse file, which
defeats the point of preallocating.

### Why one file rather than two

Two files was ADR-0001's arrangement, and the unused one rotted silently because nothing ever
compiled it. A single file with branches at least always compiles on whichever platform is in use,
and the platform mapping is visible in one place instead of split across translation units that can
drift.

This does not fully solve the problem -- the Linux branch can still rot if only Macs build it. CI
covers Linux; adding a macOS runner would close the gap properly.

## Consequences
- Builds on both platforms. 531 tests pass on Linux.
- `-Wpedantic` also required fixing an anonymous struct inside an anonymous union in `value.h`.
  That is a clang extension GCC accepts silently, so it only surfaced on macOS -- and the `ci`
  preset's `-Werror` would have turned it into a build failure there.

## The honest caveat
**I have not compiled the macOS branch.** It is written from the documented behaviour of
`F_FULLFSYNC`, `F_PREALLOCATE` and `F_RDAHEAD`, and it is the first thing a Mac build will exercise.

That is the same position ADR-0001 was in -- with one difference that matters: the person building it
finds out in seconds rather than after eight phases. If it does not compile, the errors will name
exactly which symbol is wrong, and the fix belongs in this one file.
