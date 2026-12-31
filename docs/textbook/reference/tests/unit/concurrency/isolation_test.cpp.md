# `tests/unit/concurrency/isolation_test.cpp`

**What it checks.** Isolation levels on the level of the heap. [Source](../../../../../../tests/unit/concurrency/isolation_test.cpp)

**How.** Tests `TxnLockAdapter`, which SQL does not use. Levels are checked by what they let you see.

**What it does not catch.** Reading a row the same transaction has written (R-34).

**Fixtures and helpers.** `IsolationTest`.

11 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [93](../../../../../../tests/unit/concurrency/isolation_test.cpp#L93) | `IsolationTest` | `InsertingTakesTableAndRowLocks` |  |
| [107](../../../../../../tests/unit/concurrency/isolation_test.cpp#L107) | `IsolationTest` | `ConcurrentWritersToTheSameRowAreSerialised` | The point of the whole phase: two writers cannot touch the same row at once. |
| [138](../../../../../../tests/unit/concurrency/isolation_test.cpp#L138) | `IsolationTest` | `ReadersAndWritersConflictOnTheSameRow` |  |
| [158](../../../../../../tests/unit/concurrency/isolation_test.cpp#L158) | `IsolationTest` | `ReadUncommittedTakesNoSharedLocks` | READ UNCOMMITTED takes no shared locks, so it reads straight through an uncommitted writer. That is the level's defining (mis)feature, not a bug. |
| [179](../../../../../../tests/unit/concurrency/isolation_test.cpp#L179) | `IsolationTest` | `ReadCommittedReleasesSharedLocksImmediately` | READ COMMITTED releases its shared lock as soon as the read returns, which is precisely what makes reads non-repeatable. |
| [199](../../../../../../tests/unit/concurrency/isolation_test.cpp#L199) | `IsolationTest` | `RepeatableReadHoldsSharedLocksToCommit` | REPEATABLE READ holds its shared lock, so the value cannot change underneath. |
| [218](../../../../../../tests/unit/concurrency/isolation_test.cpp#L218) | `IsolationTest` | `LocksAreReleasedOnCommitSoOthersProceed` |  |
| [236](../../../../../../tests/unit/concurrency/isolation_test.cpp#L236) | `IsolationTest` | `ConcurrentUpdatesNeverInterleave` | Many transactions racing on one row: each update must land intact, and the final value must be one of them rather than a mixture. |
| [279](../../../../../../tests/unit/concurrency/isolation_test.cpp#L279) | `IsolationTest` | `ScanConflictsWithAnUncommittedWriter` | Scans must lock too. Before this, TableIterator took no locks at all: a full scan read every row with no table lock and no row lock, which is a dirty read at EVERY isolation level including SERIALIZABLE. |
| [296](../../../../../../tests/unit/concurrency/isolation_test.cpp#L296) | `IsolationTest` | `ScanProceedsOnceTheWriterCommits` |  |
| [315](../../../../../../tests/unit/concurrency/isolation_test.cpp#L315) | `IsolationTest` | `ScanWithoutATransactionStillWorks` | An unlocked scan -- what the catalog bootstrap uses -- must still work. |
