# `.github/workflows/ci.yml`

**Why it exists.** Builds and tests each push and pull request on GitHub.

| Job | |
|---|---|
| `linux` | Ubuntu, GCC, presets `debug`, `release`, `asan`, `ci` |
| `tsan` | Thread sanitizer, only tests whose name fits `Concurren`, `Lock`, `Deadlock`, `Isolation`, `Txn` |

**Missing:** macOS, though it is supported and has code of its own; Clang; the check scripts; benchmarks; a measurement of coverage. Tests about concurrency with other names, such as `UnpinnedReadTest`, some of `BufferPoolTest`, and `SharedTableLocks` are chosen by accident or not at all: `SharedTableLocks` contains "Lock", `UnpinnedReadTest` fits only for the test with `Concurrent` in its name.
