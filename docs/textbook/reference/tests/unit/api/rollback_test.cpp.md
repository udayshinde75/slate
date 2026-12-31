# `tests/unit/api/rollback_test.cpp`

**What it checks.** Undoing: rollback, failed statements, crashes, cut logs. [Source](../../../../../../tests/unit/api/rollback_test.cpp)

**How.** The largest collection of regression tests for recovery. Many carry a comment that tells which mistake they guard against. `NoCrashPointDamagesAnIndex` cuts the log at every point; `RandomTransactionsMatchAModel` compares with a `std::map`. The slowest suite (38 s with coverage).

**What it does not catch.** A page of which only half was written (R-5); long runs of inserting and deleting the same keys (R-1).

**Fixtures and helpers.** `RollbackTest`, `MovedRowTest`.

32 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [172](../../../../../../tests/unit/api/rollback_test.cpp#L172) | `RollbackTest` | `ADatabaseThatIsOpenCannotBeOpenedAgain` | One engine per file |
| [196](../../../../../../tests/unit/api/rollback_test.cpp#L196) | `RollbackTest` | `RestoresIndexEntriesForEveryKindOfChange` | ROLLBACK |
| [213](../../../../../../tests/unit/api/rollback_test.cpp#L213) | `RollbackTest` | `ARolledBackKeyCanBeUsedAgain` |  |
| [226](../../../../../../tests/unit/api/rollback_test.cpp#L226) | `RollbackTest` | `RemovesKeysWhoseInsertSplitALeaf` | Splits are not undone -- that is by design -- but the keys that caused them must be. Such a key reaches the log only inside a page image, so rollback cannot see it unless it is recorded separately. |
| [235](../../../../../../tests/unit/api/rollback_test.cpp#L235) | `RollbackTest` | `RestoresKeysWhoseRemovalMergedLeaves` |  |
| [248](../../../../../../tests/unit/api/rollback_test.cpp#L248) | `RollbackTest` | `AFailedStatementLeavesNoTrace` | A statement that fails partway |
| [258](../../../../../../tests/unit/api/rollback_test.cpp#L258) | `RollbackTest` | `AFailedStatementInATransactionUndoesOnlyItself` | Inside a transaction the earlier statements must survive the failure, and the failed one must not be half-applied when the caller commits anyway. |
| [282](../../../../../../tests/unit/api/rollback_test.cpp#L282) | `RollbackTest` | `TakesBackEveryKindOfDdl` | An index is not itself rolled back, so one built from this transaction's own uncommitted rows would keep them after the rollback. CREATE and DROP belong to the transaction like anything else. |
| [326](../../../../../../tests/unit/api/rollback_test.cpp#L326) | `RollbackTest` | `AFailedDdlStatementUndoesOnlyItself` |  |
| [339](../../../../../../tests/unit/api/rollback_test.cpp#L339) | `RollbackTest` | `ReusedPagesOfADroppedTableHoldOnlyTheNewRows` | Pages of a dropped table are used again, and the log still holds their old contents. Replaying it must not bring those back into their new owner. |
| [370](../../../../../../tests/unit/api/rollback_test.cpp#L370) | `RollbackTest` | `NoCrashPointDamagesAnIndex` | The log cut off at every point around index splits and merges, as a power cut would leave it. Whatever survives, index and table must agree. |
| [418](../../../../../../tests/unit/api/rollback_test.cpp#L418) | `RollbackTest` | `RandomTransactionsMatchAModel` | Random transactions, half of them abandoned, against a model that only keeps what was committed. |
| [482](../../../../../../tests/unit/api/rollback_test.cpp#L482) | `RollbackTest` | `AnIndexThatShrankCanGrowAgain` | Deletes that shrink an index No rollback in these, but undoing an INSERT is a delete, so everything above depends on them. |
| [494](../../../../../../tests/unit/api/rollback_test.cpp#L494) | `RollbackTest` | `AShrunkenIndexSurvivesACrash` |  |
| [509](../../../../../../tests/unit/api/rollback_test.cpp#L509) | `RollbackTest` | `ReusedPagesAreNotReusedTwiceAfterACrash` | Pages on the free list at the last clean shutdown, used since, must not be handed out again after a crash. |
| [545](../../../../../../tests/unit/api/rollback_test.cpp#L545) | `MovedRowTest` | `RollbackPutsThemBack` |  |
| [570](../../../../../../tests/unit/api/rollback_test.cpp#L570) | `MovedRowTest` | `ACompletedRollbackOfASecondMoveSurvivesACrash` | Undoing a second move restores a forward pointer, and redo has to know that is what the compensation record holds. |
| [584](../../../../../../tests/unit/api/rollback_test.cpp#L584) | `MovedRowTest` | `CommittedMovesSurviveACrashAndUncommittedOnesDoNot` |  |
| [608](../../../../../../tests/unit/api/rollback_test.cpp#L608) | `RollbackTest` | `RecoveryRollsBackIndexesOfAnUnfinishedTransaction` | Crashes |
| [627](../../../../../../tests/unit/api/rollback_test.cpp#L627) | `RollbackTest` | `TheFirstTransactionOfASessionIsNotSpecial` | The first transaction of a session took the id recovery reserves for the catalog, which it treats as always committed. |
| [639](../../../../../../tests/unit/api/rollback_test.cpp#L639) | `RollbackTest` | `TheFirstTransactionEverIsNotSpecial` | The same, in a database so new that no id has ever been used. |
| [652](../../../../../../tests/unit/api/rollback_test.cpp#L652) | `RollbackTest` | `RecoveryCanFreeAPageTheCrashAlreadyFreed` | Pages are freed on disk at once, ahead of the log. Losing the end of the log then leaves a page marked free that recovery finds in use, and may itself free. |
| [679](../../../../../../tests/unit/api/rollback_test.cpp#L679) | `RollbackTest` | `CommitsAfterATornLogEndSurviveASecondCrash` | A crash can leave half a record at the end of the log. What is committed after that must survive the NEXT crash, or every later session is writing to a log that recovery stops reading before it gets there. |
| [699](../../../../../../tests/unit/api/rollback_test.cpp#L699) | `RollbackTest` | `ADamagedLogIsRefusedEveryTime` | The refusal has to hold. Closing after a failed open used to record a clean shutdown, so trying again skipped recovery and opened with commits missing. |
| [728](../../../../../../tests/unit/api/rollback_test.cpp#L728) | `RollbackTest` | `CommitsSurviveAShutdownThatRanOutOfDisk` |  |
| [750](../../../../../../tests/unit/api/rollback_test.cpp#L750) | `RollbackTest` | `AnOldCommitDoesNotVouchForANewTransaction` | Ids used to restart with every session while the log kept its history. A commit whose TXN-END was lost to a crash then vouched for whichever later transaction drew the same id. |
| [777](../../../../../../tests/unit/api/rollback_test.cpp#L777) | `RollbackTest` | `TransactionIdsNeverRepeat` | Ids must also keep climbing across a CLEAN restart. |
| [787](../../../../../../tests/unit/api/rollback_test.cpp#L787) | `RollbackTest` | `ACompletedRollbackSurvivesACrash` | A rollback that finished just before the crash must stay finished: redo repeats its compensation records as well as the original changes. |
| [807](../../../../../../tests/unit/api/rollback_test.cpp#L807) | `RollbackTest` | `ALogDeletedAfterACleanCloseCostsNothing` | Pages remember the LSN that last changed them. If numbering started again after the log was lost, recovery would skip new changes as already done. |
| [824](../../../../../../tests/unit/api/rollback_test.cpp#L824) | `RollbackTest` | `ALogDeletedAfterACrashIsReportedNotIgnored` |  |
| [852](../../../../../../tests/unit/api/rollback_test.cpp#L852) | `RollbackTest` | `CrashesAroundLogTrimmingLoseNothing` | Commits keep going while the log is emptied under them; wherever the crash falls, every acknowledged one must be there. |
| [895](../../../../../../tests/unit/api/rollback_test.cpp#L895) | `RollbackTest` | `DeletedRowsFindRoomAgain` | A page that is full, a few of its rows deleted, their space taken by many small ones: undoing the small ones left their slots behind, and the deleted rows no longer fitted. The rollback failed, and so did recovery, on every open. |
