# `CMakeLists.txt`

**Why it exists.** The top of the build.

1. Reads the version from [`config.h`](include/slate/config.h.md), so it is written once only.
2. C++20, without compiler extensions.
3. Without a build type, `RelWithDebInfo`.
4. Options, see below.
5. Adds the subdirectories.

| Option | Default | |
|---|---|---|
| `SLATE_BUILD_TESTS`, `SLATE_BUILD_TOOLS` | on, if Slate is the main project | Someone who includes Slate does not want its tests |
| `SLATE_BUILD_BENCHMARKS` | off | |
| `SLATE_ENABLE_ASAN`, `_UBSAN`, `_TSAN` | off | See [sanitizers](cmake/SlateSanitizers.cmake.md) |
| `SLATE_CI` | off | Warnings are errors |
| `SLATE_FAULT_INJECTION` | off | Artificial write errors for tests |
| `SLATE_DEBUG_INVARIANTS` | off | Expensive checks |
| `SLATE_PAGE_SIZE` | 8192 | Part of the file format; other sizes are never tested |

There is no `install()`: Slate is used by `add_subdirectory` or `FetchContent`.
