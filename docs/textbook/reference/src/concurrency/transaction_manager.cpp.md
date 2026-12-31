# `src/concurrency/transaction_manager.cpp`

**Why it exists.** The life of a transaction. [Chapter 12](../../../12_transactions_and_locking.md) draws it.

### `TransactionManager::Begin`

<!--facts-->**Where** [transaction_manager.cpp:12–27](../../../../../src/concurrency/transaction_manager.cpp#L12) · **Called by** `Connection::BeginLocked`, `Connection::ExecuteLocked` · **Calls** `LogManager::next_lsn`, `Transaction::context`, `Transaction::set_begin_lsn`, `TransactionManager::ShardOf` · **Runs in the tests** 11,162<!--/facts-->

A new number, an entry in the table, `begin_lsn` = the current end of the log. Writes nothing: a transaction that only reads leaves no trace in the log.

### `TransactionManager::Commit`

<!--facts-->**Where** [transaction_manager.cpp:29–62](../../../../../src/concurrency/transaction_manager.cpp#L29) · **Called by** `Connection::CommitTransaction` · **Calls** `AbortReasonName`, `LockManager::ReleaseAll`, `LogManager::Append`, `LogManager::Flush`, `LogRecord::Commit`, `LogRecord::TxnEnd`, `Transaction::IsAborted`, `Transaction::abort_reason`, `Transaction::context` and 4 more · **Runs in the tests** 10,764<!--/facts-->

1. Marked as aborted by the detector: `kTxnAborted`; the caller must roll back.
2. Nothing changed: only release the locks.
3. Append COMMIT, **flush the log up to it**. From here on the transaction is durable.
4. Release the locks.
5. Append TXN-END, not flushed, and forget the transaction.

**Crash between 3 and 4:** committed; the locks were only in memory. **Crash before 3 ends:** not committed, and nobody was told otherwise.

**Why locks after the flush?** If they were released before, another transaction could read the change, and be told "committed" by a system that crashes and loses it. Many systems release early and let the reader's commit wait for this one; that is faster and more complicated.

**If the flush fails,** nobody knows whether the record arrived. The error goes up and the engine stops.

### `TransactionManager::Abort`

<!--facts-->**Where** [transaction_manager.cpp:64–109](../../../../../src/concurrency/transaction_manager.cpp#L64) · **Called by** `Connection::AbortTransaction` · **Calls** `LockManager::ReleaseAll`, `LogManager::Append`, `LogRecord::Abort`, `LogRecord::TxnEnd`, `Transaction::Abort`, `Transaction::IsAborted`, `Transaction::context`, `Transaction::has_changes`, `Transaction::id` and 3 more · **Runs in the tests** 389<!--/facts-->

1. Undo everything, newest first (`RollbackChain` with no lower end).
2. Append ABORT, *after* the undoing.
3. Release the locks, TXN-END, forget.

**The order in 1 and 2 matters.** A crash during step 1 finds a transaction that still counts as running, with compensation records (CLRs) for what was already undone. Recovery continues where it stopped. The comment in recovery about finished transactions relies on this.

### `TransactionManager::RollbackTo`

<!--facts-->**Where** [transaction_manager.cpp:193–197](../../../../../src/concurrency/transaction_manager.cpp#L193) · **Called by** `Connection::UndoTo` · **Calls** `TransactionManager::RollbackChain` · **Runs in the tests** 408<!--/facts-->

Undoes back to a certain LSN. SQL uses it when a statement fails in the middle: its half-done work goes, the transaction stays. A *savepoint* without a name.

### `TransactionManager::RollbackChain`

<!--facts-->**Where** [transaction_manager.cpp:115–182](../../../../../src/concurrency/transaction_manager.cpp#L115) · **Called by** `TransactionManager::Abort`, `TransactionManager::RollbackTo` · **Calls** `BufferPoolManager::FetchPageWrite`, `IsUndoable`, `LogManager::Append`, `LogManager::FlushAll`, `LogManager::ReadFrom`, `LogRecord::Clr`, `PageHeader::Decode`, `PageHeader::Encode`, `SealPage` and 7 more · **Runs in the tests** 613<!--/facts-->

1. Flush the log, since it is read from the file.
2. Read all records from `begin_lsn` on and keep those of this transaction.
3. Follow its chain backwards: `prev_lsn`, or `undo_next_lsn` at a CLR.
4. For each: undo on the page (heap) or through the tree (index), write a CLR.

**Cost.** Reads the log from the beginning of the transaction, *including everything others wrote meanwhile*. A long transaction beside busy ones pays for them. A list of its own records in memory, or reading single records by LSN, would avoid it. The flush makes rolling back a failed statement cost a sync.

### `TransactionManager::RunIfIdle`

<!--facts-->**Where** [transaction_manager.cpp:184–191](../../../../../src/concurrency/transaction_manager.cpp#L184) · **Called by** `Connection::CommitTransaction` · **Runs in the tests** 1,487<!--/facts-->

Runs a function only if no transaction is open, holding all 16 latches, so that none can begin. That is when the engine empties the log. Under constant load this moment never comes, and the log grows; a real checkpoint would be needed.

| Function | Defined | What it does |
|---|---|---|
| `TransactionManager::Get` | [transaction_manager.cpp:199–204](../../../../../src/concurrency/transaction_manager.cpp#L199) | An open transaction by number, or null. |
| `TransactionManager::active_count` | [transaction_manager.cpp:206–213](../../../../../src/concurrency/transaction_manager.cpp#L206) | Number of open ones. |
| `TransactionManager::stats` | [transaction_manager.cpp:215–222](../../../../../src/concurrency/transaction_manager.cpp#L215) | The counters. |

## Tests

`TxnManagerTest.*` (11); `tests/unit/api/rollback_test.cpp` through SQL.
