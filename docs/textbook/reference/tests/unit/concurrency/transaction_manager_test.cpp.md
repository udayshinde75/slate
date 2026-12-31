# `tests/unit/concurrency/transaction_manager_test.cpp`

**What it checks.** Beginning, committing, undoing. [Source](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp)

**How.** Includes the test that once read freed memory and passed; see `docs/history/REVIEW-transaction-lifetime.md`.

**Fixtures and helpers.** `TxnManagerTest`.

11 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [97](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L97) | `TxnManagerTest` | `TransactionIdsAreUniqueAndIncreasing` |  |
| [108](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L108) | `TxnManagerTest` | `CommitMakesWorkVisibleAndDurable` |  |
| [126](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L126) | `TxnManagerTest` | `RollbackUndoesEveryInsert` | Atomicity on a LIVE transaction, not via crash recovery. |
| [150](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L150) | `TxnManagerTest` | `RollbackRestoresDeletedRows` |  |
| [171](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L171) | `TxnManagerTest` | `RollbackRestoresUpdatedValues` |  |
| [191](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L191) | `TxnManagerTest` | `RollbackIsIdempotentAcrossRepeatedAttempts` |  |
| [212](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L212) | `TxnManagerTest` | `AnAbortedTransactionCannotCommit` |  |
| [223](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L223) | `TxnManagerTest` | `CommitAndAbortBothReleaseLocks` |  |
| [239](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L239) | `TxnManagerTest` | `ATransactionThatOnlyReadsLogsNothing` |  |
| [253](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L253) | `TxnManagerTest` | `RollingBackTheFirstStatementKeepsTheRestPossible` | The savepoint before a transaction's first change is "nothing logged yet", which must undo that change and leave the transaction usable. |
| [269](../../../../../../tests/unit/concurrency/transaction_manager_test.cpp#L269) | `TxnManagerTest` | `RunIfIdleSeesEveryOpenTransaction` |  |
