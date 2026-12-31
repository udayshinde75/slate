# `CMakePresets.json`

**Why it exists.** Names for the usual builds, so that `cmake --preset debug` suffices, for people, CLion and CI alike.

| Preset | |
|---|---|
| `debug` | Checks and fault injection on |
| `relwithdebinfo` | For profiling, with benchmarks |
| `release` | Optimised across files (LTO), with benchmarks |
| `asan` | `debug` + address and undefined behaviour sanitizers |
| `tsan` | Thread sanitizer, with a [suppression](cmake/tsan.supp.md) |
| `ci` | `debug`, warnings are errors |

`relwithdebinfo` has no build or test preset. `tsan` runs without `SLATE_DEBUG_INVARIANTS`. `release` skips the tests that need fault injection.
