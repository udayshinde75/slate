# `tests/unit/concurrency/deadlock_test.cpp`

**What it checks.** Deadlock detection. [Source](../../../../../../tests/unit/concurrency/deadlock_test.cpp)

**How.** Circles of two and three; the same victim every time.

**What it does not catch.** A circle through a waiter in the queue rather than a holder (R-6).

**Fixtures and helpers.** `DeadlockTest`.

6 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [29](../../../../../../tests/unit/concurrency/deadlock_test.cpp#L29) | `DeadlockTest` | `NoCycleWhenNobodyWaits` |  |
| [36](../../../../../../tests/unit/concurrency/deadlock_test.cpp#L36) | `DeadlockTest` | `WaitingWithoutACycleIsNotADeadlock` |  |
| [56](../../../../../../tests/unit/concurrency/deadlock_test.cpp#L56) | `DeadlockTest` | `DetectsAndBreaksATwoTransactionCycle` | The classic two-transaction deadlock: each holds what the other wants. |
| [101](../../../../../../tests/unit/concurrency/deadlock_test.cpp#L101) | `DeadlockTest` | `DetectsAThreeTransactionCycle` | Three-way cycle: 1 -> 2 -> 3 -> 1. |
| [135](../../../../../../tests/unit/concurrency/deadlock_test.cpp#L135) | `DeadlockTest` | `VictimSelectionIsDeterministic` | Determinism matters: a flaky detector makes flaky tests, flaky tests get disabled, and disabled tests are where the bugs live. |
| [162](../../../../../../tests/unit/concurrency/deadlock_test.cpp#L162) | `DeadlockTest` | `BackgroundDetectorBreaksCyclesOnItsOwn` | The background thread must break cycles without anyone asking. |
