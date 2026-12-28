# ADR-0005: Target Linux; retire the macOS-only decision

## Status
**AMENDED by [ADR-0007](0007-posix-both-platforms.md) (2026-08-10):** macOS support was restored
after the project was built on a Mac. The reasoning below -- support what you actually compile --
still holds; ADR-0007 satisfies it with one file that compiles on whichever platform is in use.

Accepted (2026-08-01). **Supersedes [ADR-0001](0001-macos-only.md).**

## Context
ADR-0001 chose macOS on Apple Silicon, on the reasoning that supporting one platform whose
durability semantics are actually tested beats supporting three that are not. That reasoning was
sound. Its execution was not: **`file_handle_darwin.cpp` was never once compiled.** Every durability
claim in this project rested on `fcntl(F_FULLFSYNC)`, and that code path never executed.

Meanwhile the "portable subset" built for CI — `SLATE_HOST_TESTING`, `file_handle_hosttest.cpp` —
ran on Linux and was exercised by every one of the 323 tests, including the crash matrix, the
write-fault injector, and the ARIES recovery suite. The supported platform was the untested one and
the unsupported platform was the tested one.

The development target has now moved to a Linux VM.

## Decision
**Target Linux.** `file_handle_linux.cpp` is the sole platform implementation and it is the one every
test runs against.

Removed outright:
- `file_handle_darwin.cpp`, `scripts/verify-mac.sh`, `cmake/toolchain-arm64-hosttest.cmake`
- the `SLATE_HOST_TESTING` option, its compile definition, and the `hosttest` / `arm64-hosttest`
  presets
- the `if(APPLE)` platform gate, the `kIsDarwin` constant, the 128-byte Apple Silicon cache line and
  16 KiB VM page constants, and the MSVC warning branch

`SLATE_HOST_TESTING` disappears entirely rather than being renamed. It existed only to describe "the
subset that builds where we do not ship". When the place we build is the place we ship, the concept
has no referent.

## Consequences
**Gained**
- **Every durability claim is now backed by a code path that has run.** `fdatasync` executes in all
  323 tests; SSE4.2 CRC32 is the dispatched implementation, confirmed at runtime.
- One `FileHandle`, one preset family, no dead branches.
- Fault injection becomes a first-class Linux feature rather than a CI-only affordance, and is on by
  default in the debug, asan and ci presets.

**Lost**
- macOS support. Restoring it means one new translation unit implementing `FileHandle`, and the note
  at the top of `file_handle_linux.cpp` records the trap that awaits whoever does: on macOS `fsync()`
  returns before the drive flushes its own write cache, so `F_FULLFSYNC` is required. That failure
  silently loses committed transactions rather than failing loudly, which is exactly why it should
  not be attempted without a Mac to test on.

**Kept deliberately**
- The aarch64 CRC32 path. It costs nothing when absent and is precisely what an ARM Linux port would
  need.

## The lesson worth keeping
ADR-0001's principle — support what you test — was right, and this project violated it for eight
phases while believing it was following it. The tell was available the whole time: the supported
platform's `FileHandle` had never appeared in a compiler error. **A file that never breaks the build
is a file nobody is building.**
