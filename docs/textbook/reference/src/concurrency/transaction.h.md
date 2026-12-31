# `src/concurrency/transaction.h`

**Why it exists.** What the engine knows about a running transaction, and the vocabulary of locking. **Used by** lock manager, transaction manager, API and executor.

### `IsolationLevel`

<!--facts-->**Where** [transaction.h:20–25](../../../../../src/concurrency/transaction.h#L20)<!--/facts-->

The four of the SQL standard. SQL in Slate always uses `kSerializable`; there is no `SET TRANSACTION`. The comment at `kSerializable` speaks of range locks to come ("phase 8b"): SQL gets there more simply, by locking whole tables.

### `TxnState`

<!--facts-->**Where** [transaction.h:27](../../../../../src/concurrency/transaction.h#L27)<!--/facts-->

`kGrowing` → `kShrinking` → `kCommitted`, or → `kAborted`. The first two are the phases of two-phase locking: once a lock has been released, none may be taken.

### `AbortReason`

<!--facts-->**Where** [transaction.h:29–35](../../../../../src/concurrency/transaction.h#L29)<!--/facts-->

Why: asked for, deadlock, lock after release, upgrade conflict, timeout.

### `LockMode`

<!--facts-->**Where** [transaction.h:41–47](../../../../../src/concurrency/transaction.h#L41)<!--/facts-->

`IS`, `IX`, `S`, `SIX`, `X`. The *intention* modes on a table say "I lock individual rows below". Production uses only `S` and `X` on tables.

### `Transaction`

<!--facts-->**Where** [transaction.h:60–157](../../../../../src/concurrency/transaction.h#L60)<!--/facts-->

| Member | Purpose |
|---|---|
| `latch_` | Protects state, reason and the two lists |
| `context_` | Number and last LSN: what the log needs, without the rest |
| `isolation_` | |
| `state_`, `abort_reason_` | The deadlock detector writes them from its own thread |
| `begin_lsn_` | Where its first record can lie; rollback reads the log from here |
| `table_locks_`, `row_locks_` | What it holds, for the release at the end |

**Threads.** One thread uses a transaction. The only foreign access is `Abort` by the detector. Therefore state, reason and lock lists are read and written under the mutex `latch_`; `context_` and `begin_lsn_` belong to the one thread and need none.

**Ownership.** The transaction manager owns it. Pointers become invalid with `Commit` or `Abort`. Neither copied nor moved.

### `Transaction::TableLock`

<!--facts-->**Where** [transaction.h:104–107](../../../../../src/concurrency/transaction.h#L104)<!--/facts-->

Mode, and the reader slot if the lock lies in one instead of the queue.

| Function | Defined | What it does |
|---|---|---|
| `Transaction::Transaction` | [transaction.h:62–63](../../../../../src/concurrency/transaction.h#L62) | Number and level. |
| `Transaction::id`, `Transaction::isolation`, `Transaction::state`, `Transaction::abort_reason`, `Transaction::context`, `Transaction::begin_lsn` | [transaction.h:65](../../../../../src/concurrency/transaction.h#L65), [transaction.h:66](../../../../../src/concurrency/transaction.h#L66), [transaction.h:68–71](../../../../../src/concurrency/transaction.h#L68), [transaction.h:78–81](../../../../../src/concurrency/transaction.h#L78), [transaction.h:91](../../../../../src/concurrency/transaction.h#L91), [transaction.h:95](../../../../../src/concurrency/transaction.h#L95) | Queries. |
| `Transaction::set_state`, `Transaction::set_begin_lsn` | [transaction.h:72–75](../../../../../src/concurrency/transaction.h#L72), [transaction.h:96](../../../../../src/concurrency/transaction.h#L96) | For the managers. |
| `Transaction::IsAborted` | [transaction.h:76](../../../../../src/concurrency/transaction.h#L76) | State is `kAborted`. |
| `Transaction::Abort` | [transaction.h:82–86](../../../../../src/concurrency/transaction.h#L82) | Marks only; the rollback is done by the manager. |
| `Transaction::has_changes` | [transaction.h:98](../../../../../src/concurrency/transaction.h#L98) | Whether anything was logged. |
| `Transaction::RecordTableLock`, `Transaction::ForgetTableLock`, `Transaction::table_lock`, `Transaction::table_locks` | [transaction.h:108–112](../../../../../src/concurrency/transaction.h#L108), [transaction.h:123–126](../../../../../src/concurrency/transaction.h#L123), [transaction.h:113–117](../../../../../src/concurrency/transaction.h#L113), [transaction.h:135–140](../../../../../src/concurrency/transaction.h#L135) | Table locks held. |
| `Transaction::TakeTableLocks` | [transaction.h:119–122](../../../../../src/concurrency/transaction.h#L119) | Hands them all over and empties the list. |
| `Transaction::RecordRowLock`, `Transaction::ForgetRowLock`, `Transaction::row_locks` | [transaction.h:127–130](../../../../../src/concurrency/transaction.h#L127), [transaction.h:131–134](../../../../../src/concurrency/transaction.h#L131), [transaction.h:141–144](../../../../../src/concurrency/transaction.h#L141) | Row locks held. `row_locks()` returns a *copy*, so the adapter's `TryLockRowForWrite` copies the whole map for one look. |

## Tests

`tests/unit/concurrency/*`.
