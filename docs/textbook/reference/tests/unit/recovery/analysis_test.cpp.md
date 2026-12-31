# `tests/unit/recovery/analysis_test.cpp`

**What it checks.** First phase of recovery. [Source](../../../../../../tests/unit/recovery/analysis_test.cpp)

**How.** Writes log records by hand and checks the tables.

**Fixtures and helpers.** `AnalysisTest`.

12 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [68](../../../../../../tests/unit/recovery/analysis_test.cpp#L68) | `AnalysisTest` | `EmptyLogYieldsNothingToDo` |  |
| [79](../../../../../../tests/unit/recovery/analysis_test.cpp#L79) | `AnalysisTest` | `CommittedTransactionIsNotALoser` | A transaction that committed is a winner: redo must reinstate it, undo must leave it alone. |
| [92](../../../../../../tests/unit/recovery/analysis_test.cpp#L92) | `AnalysisTest` | `UncommittedTransactionIsALoser` | No COMMIT record means the transaction was in flight when the power went. |
| [105](../../../../../../tests/unit/recovery/analysis_test.cpp#L105) | `AnalysisTest` | `AbortedTransactionIsStillALoser` | An ABORT that was logged but whose undo may not have finished is still a loser: the crash could have landed mid-rollback. |
| [116](../../../../../../tests/unit/recovery/analysis_test.cpp#L116) | `AnalysisTest` | `TxnEndRemovesTheTransactionEntirely` | TXN-END means the transaction is fully resolved; recovery owes it nothing. |
| [127](../../../../../../tests/unit/recovery/analysis_test.cpp#L127) | `AnalysisTest` | `LastLsnTracksTheHeadOfEachChain` |  |
| [142](../../../../../../tests/unit/recovery/analysis_test.cpp#L142) | `AnalysisTest` | `RecLsnIsTheFirstChangeToEachPage` | recLSN must be the FIRST record that dirtied a page. Moving it later would make redo skip changes that never reached disk. |
| [154](../../../../../../tests/unit/recovery/analysis_test.cpp#L154) | `AnalysisTest` | `RedoStartsAtTheEarliestDirtyPage` |  |
| [169](../../../../../../tests/unit/recovery/analysis_test.cpp#L169) | `AnalysisTest` | `NonPageRecordsDoNotDirtyAnything` | Records with no page -- BEGIN, COMMIT -- must never enter the dirty page table, or redo would start earlier than necessary and waste the whole point of tracking recLSN. |
| [179](../../../../../../tests/unit/recovery/analysis_test.cpp#L179) | `AnalysisTest` | `InterleavedHistoryIsClassifiedCorrectly` | The realistic case: several transactions interleaved, some committed, some not, one fully ended. |
| [211](../../../../../../tests/unit/recovery/analysis_test.cpp#L211) | `AnalysisTest` | `AnalysisIsIdempotent` | Analysis must be idempotent: running it twice on the same log yields the same answer. Recovery gets re-run whenever a crash interrupts recovery. |
| [228](../../../../../../tests/unit/recovery/analysis_test.cpp#L228) | `AnalysisTest` | `ToleratesATornLogTail` | Analysis reads a log that a crash left with a torn tail. It must stop at the tear rather than refusing to run. |
