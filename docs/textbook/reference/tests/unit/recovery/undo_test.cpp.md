# `tests/unit/recovery/undo_test.cpp`

**What it checks.** Third phase. [Source](../../../../../../tests/unit/recovery/undo_test.cpp)

**How.** Several losers, interleaved; CLRs.

**Fixtures and helpers.** `UndoTest`.

7 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [101](../../../../../../tests/unit/recovery/undo_test.cpp#L101) | `UndoTest` | `RollsBackAnUncommittedTransaction` | Atomicity: a transaction that never committed must leave no trace. |
| [125](../../../../../../tests/unit/recovery/undo_test.cpp#L125) | `UndoTest` | `LeavesCommittedWorkAlone` | Committed work must survive undo untouched. |
| [160](../../../../../../tests/unit/recovery/undo_test.cpp#L160) | `UndoTest` | `UndoIsIdempotentViaClrs` | The reason CLRs exist: undo interrupted and restarted must not redo work. |
| [184](../../../../../../tests/unit/recovery/undo_test.cpp#L184) | `UndoTest` | `RollsBackDeletesByRestoringTheRow` |  |
| [213](../../../../../../tests/unit/recovery/undo_test.cpp#L213) | `UndoTest` | `NoLosersMeansNothingToUndo` |  |
| [222](../../../../../../tests/unit/recovery/undo_test.cpp#L222) | `UndoTest` | `RollsBackSeveralInterleavedTransactions` | Several losers interleaved: undo processes globally by descending LSN, so all chains unwind in one backward pass. |
| [249](../../../../../../tests/unit/recovery/undo_test.cpp#L249) | `UndoTest` | `EndsATransactionWhateverItsFirstRecordIs` | A transaction's first record is its first change, whatever kind that is. Undo must finish it all the same, or every later recovery would start over. |
