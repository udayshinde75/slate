# `tests/unit/recovery/redo_test.cpp`

**What it checks.** Second phase. [Source](../../../../../../tests/unit/recovery/redo_test.cpp)

**How.** Each filter for itself; twice gives the same.

**Fixtures and helpers.** `RedoTest`.

8 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [107](../../../../../../tests/unit/recovery/redo_test.cpp#L107) | `RedoTest` | `ReplaysChangesOntoAPageThatLostThem` |  |
| [133](../../../../../../tests/unit/recovery/redo_test.cpp#L133) | `RedoTest` | `RedoIsIdempotent` | The property that makes crashing DURING recovery survivable: redo applied twice must equal redo applied once. The page LSN is what delivers it. |
| [163](../../../../../../tests/unit/recovery/redo_test.cpp#L163) | `RedoTest` | `SkipsPagesThatWereAlreadyClean` | A page whose changes all reached disk before the crash is not in the dirty page table, and redo must not touch it at all. |
| [177](../../../../../../tests/unit/recovery/redo_test.cpp#L177) | `RedoTest` | `SkipsChangesOlderThanRecLsn` | recLSN is the earliest change still missing. Anything before it is on disk. |
| [191](../../../../../../tests/unit/recovery/redo_test.cpp#L191) | `RedoTest` | `RedoingADeleteTombstonesTheSlot` |  |
| [210](../../../../../../tests/unit/recovery/redo_test.cpp#L210) | `RedoTest` | `RepeatsHistoryForUncommittedTransactions` | Redo repeats history for LOSERS too. Undo can only reverse a change it can see, so the page must first be restored to its exact state at the crash. |
| [224](../../../../../../tests/unit/recovery/redo_test.cpp#L224) | `RedoTest` | `NothingDirtyMeansNothingToDo` |  |
| [235](../../../../../../tests/unit/recovery/redo_test.cpp#L235) | `RedoTest` | `ExtendsTheHighWaterMarkToReachLoggedPages` | Redo repeats history for ALLOCATION as well as content: a page the log names but which the crash removed from the high-water mark is made addressable again rather than skipped. |
