# `tests/unit/concurrency/lock_manager_test.cpp`

**What it checks.** Locks. [Source](../../../../../../tests/unit/concurrency/lock_manager_test.cpp)

**How.** The whole compatibility table, order of the queue, upgrades, timeouts, reader slots under load.

**What it does not catch.** A failed `TryLock` upgrade (R-13).

**Fixtures and helpers.** `LockManagerTest`.

24 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [24](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L24) | `LockModes` | `CompatibilityMatrixIsExactlyAsSpecified` | The compatibility matrix, exhaustively. Intention modes are what let table-level and row-level locking coexist, so every one of the 25 cells is load-bearing. |
| [42](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L42) | `LockModes` | `ExclusiveConflictsWithEverythingIncludingItself` |  |
| [49](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L49) | `LockModes` | `UpgradePathsOnlyGoStronger` |  |
| [76](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L76) | `LockManagerTest` | `GrantsCompatibleLocksImmediately` |  |
| [85](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L85) | `LockManagerTest` | `ConflictingLockBlocksThenSucceedsOnRelease` |  |
| [105](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L105) | `LockManagerTest` | `QueuedWriterIsNotStarvedByLaterReaders` | FIFO ordering is what stops a steady stream of readers starving a writer. |
| [137](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L137) | `LockManagerTest` | `ReacquiringTheSameModeIsANoOp` |  |
| [144](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L144) | `LockManagerTest` | `UpgradesSharedToExclusive` |  |
| [151](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L151) | `LockManagerTest` | `RefusesDowngrade` |  |
| [162](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L162) | `LockManagerTest` | `SecondConcurrentUpgradeIsRejected` | Two transactions both holding S and both wanting X deadlock with no cycle through distinct resources for a detector to find, so the second upgrade is rejected outright. |
| [186](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L186) | `LockManagerTest` | `LockingAfterReleasingAbortsTheTransaction` | Two-phase locking: acquiring after releasing breaks serializability. |
| [199](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L199) | `LockManagerTest` | `RowLockRequiresAnIntentionLockOnTheTable` | Multi-granularity: a row lock is meaningless without an intention lock above. |
| [209](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L209) | `LockManagerTest` | `ExclusiveRowLockNeedsIxNotIs` |  |
| [221](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L221) | `LockManagerTest` | `TimeoutAbortsRatherThanHanging` |  |
| [235](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L235) | `LockManagerTest` | `ReleaseAllFreesEverythingAtOnce` |  |
| [253](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L253) | `LockManagerTest` | `ExclusiveRowAccessIsSerialisedUnderContention` | Many transactions contending for the same row: exactly one holds X at a time. |
| [294](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L294) | `LockManagerTest` | `TryLockSucceedsWhenUncontended` | Non-blocking acquisition. The insert path holds a page write latch when it locks the new row. |
| [302](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L302) | `LockManagerTest` | `TryLockFailsImmediatelyRatherThanWaiting` |  |
| [323](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L323) | `LockManagerTest` | `TryLockLeavesNoResidueInTheQueue` |  |
| [357](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L357) | `SharedTableLocks` | `AWriterWaitsForEveryReaderHoweverManyThereAre` | More readers than there are slots, let alone slots one thread tries. |
| [381](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L381) | `SharedTableLocks` | `AReaderDoesNotOvertakeAWaitingWriter` |  |
| [412](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L412) | `SharedTableLocks` | `CanBeAskedForTwiceAndUpgraded` |  |
| [432](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L432) | `SharedTableLocks` | `ADeadlockThroughThemIsFound` | Each reads what the other wants to write. The detector has to see the readers although neither of them queued for its shared lock. |
| [456](../../../../../../tests/unit/concurrency/lock_manager_test.cpp#L456) | `SharedTableLocks` | `ReadersAndWritersNeverMeetUnderLoad` | The slots and the queue hand the same table back and forth all the time here. `value` is deliberately not atomic: the locks are all that protects it, so a reader let in beside a writer is a data race as well as a torn pair. |
