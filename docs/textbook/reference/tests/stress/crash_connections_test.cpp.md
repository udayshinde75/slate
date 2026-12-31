# `tests/stress/crash_connections_test.cpp`

**What it checks.** 13 connections, a cache that is too small, random kills, on the same database again and again. [Source](../../../../../tests/stress/crash_connections_test.cpp)

**How.** The most powerful test of the project; it found the mistakes corrected in `f2fb2a2`, `915b0f7` and `8cd2c05`. Four writers with their own rows, two that move money between accounts, five readers, two that create and drop. Memory shared between processes (`mmap`) survives the kill and says what was committed. If a commit was under way, both states are allowed. Runs longer with `SLATE_CRASH_SECONDS`.

**What it does not catch.** A power failure: what was written but not synced survives a kill.

**Fixtures and helpers.** `Cell`, `Writer`, `Mover`, `Definer`, `Shared`, `Session`, `Plan`, `ConcurrentCrashTest`.

1 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [680](../../../../../tests/stress/crash_connections_test.cpp#L680) | `ConcurrentCrashTest` | `WhatWasCommittedIsThereAndNothingElse` |  |
