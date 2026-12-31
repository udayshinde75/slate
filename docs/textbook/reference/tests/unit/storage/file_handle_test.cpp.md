# `tests/unit/storage/file_handle_test.cpp`

**What it checks.** Reading and writing files. [Source](../../../../../../tests/unit/storage/file_handle_test.cpp)

**How.** Among others 8 MiB in one call, reading beyond the end.

**What it does not catch.** How much space `Preallocate` really reserves (R-20).

**Fixtures and helpers.** `FileHandleTest`.

13 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [43](../../../../../../tests/unit/storage/file_handle_test.cpp#L43) | `FileHandleTest` | `DefaultConstructedIsClosed` |  |
| [48](../../../../../../tests/unit/storage/file_handle_test.cpp#L48) | `FileHandleTest` | `OpenMissingFileWithoutCreateIsNotFound` |  |
| [54](../../../../../../tests/unit/storage/file_handle_test.cpp#L54) | `FileHandleTest` | `ExclusiveCreateFailsOnSecondAttempt` |  |
| [64](../../../../../../tests/unit/storage/file_handle_test.cpp#L64) | `FileHandleTest` | `WriteThenReadRoundTrips` |  |
| [81](../../../../../../tests/unit/storage/file_handle_test.cpp#L81) | `FileHandleTest` | `PositionalIoIsIndependentOfOrder` |  |
| [110](../../../../../../tests/unit/storage/file_handle_test.cpp#L110) | `FileHandleTest` | `ReadPastEndOfFileIsCorruption` | Reading past the end must be reported as corruption, not silently accepted as a short read. A short read that returns success is exactly how a torn file turns into wrong query results. |
| [126](../../../../../../tests/unit/storage/file_handle_test.cpp#L126) | `FileHandleTest` | `DataSurvivesCloseAndReopen` |  |
| [146](../../../../../../tests/unit/storage/file_handle_test.cpp#L146) | `FileHandleTest` | `AllSyncModesSucceed` |  |
| [159](../../../../../../tests/unit/storage/file_handle_test.cpp#L159) | `FileHandleTest` | `PreallocateReservesSpace` |  |
| [178](../../../../../../tests/unit/storage/file_handle_test.cpp#L178) | `FileHandleTest` | `TruncateShrinksAndGrows` |  |
| [193](../../../../../../tests/unit/storage/file_handle_test.cpp#L193) | `FileHandleTest` | `MoveTransfersOwnership` |  |
| [213](../../../../../../tests/unit/storage/file_handle_test.cpp#L213) | `FileHandleTest` | `SyncDirectorySucceeds` |  |
| [221](../../../../../../tests/unit/storage/file_handle_test.cpp#L221) | `FileHandleTest` | `LargeWriteBeyondSingleSyscall` |  |
