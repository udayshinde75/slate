# `src/concurrency/txn_lock_adapter.cpp`

**Why it exists.** The locks of [`txn_lock_adapter.h`](txn_lock_adapter.h.md).

### `TxnLockAdapter::LockTableForScan`

<!--facts-->**Where** [txn_lock_adapter.cpp:12–29](../../../../../src/concurrency/txn_lock_adapter.cpp#L12) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `LockManager::LockTable`, `Transaction::isolation`, `Transaction::table_lock` · **Runs in the tests** 2<!--/facts-->

`S` on the table, or `SIX` if the transaction already writes in it, or nothing if it holds enough.

### `TxnLockAdapter::ReleaseRowAfterRead`

<!--facts-->**Where** [txn_lock_adapter.cpp:52–63](../../../../../src/concurrency/txn_lock_adapter.cpp#L52) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `LockManager::UnlockRow`, `Status::code`, `Transaction::set_state`, `Transaction::state`, `TxnLockAdapter::HoldsSharedLocks`, `TxnLockAdapter::TakesSharedLocks` · **Runs in the tests** 3<!--/facts-->

Only for *read committed*. Releasing would begin the shrinking phase; the state is set back on purpose. That is the moment where this level departs from two-phase locking.

**Confirmed defect (R-34), in unused code.** A transaction that has written a row cannot read it again. After `IX` and `X`, reading asks for `IS` and `S`, and the lock manager refuses: "cannot downgrade row from X to S". The missing check, "already hold this or something stronger", exists in `Connection::LockTable`. If it is added here, `ReleaseRowAfterRead` must also learn not to give back an `X` lock.

| Function | Defined | What it does |
|---|---|---|
| `TxnLockAdapter::LockTableForRead` | [txn_lock_adapter.cpp:5–10](../../../../../src/concurrency/txn_lock_adapter.cpp#L5) | `IS`. |
| `TxnLockAdapter::LockTableForWrite` | [txn_lock_adapter.cpp:31–33](../../../../../src/concurrency/txn_lock_adapter.cpp#L31) | `IX`. |
| `TxnLockAdapter::LockRowForRead` | [txn_lock_adapter.cpp:35–38](../../../../../src/concurrency/txn_lock_adapter.cpp#L35) | `S` on the row. |
| `TxnLockAdapter::LockRowForWrite` | [txn_lock_adapter.cpp:40–42](../../../../../src/concurrency/txn_lock_adapter.cpp#L40) | `X` on the row. |
| `TxnLockAdapter::TryLockRowForWrite` | [txn_lock_adapter.cpp:44–50](../../../../../src/concurrency/txn_lock_adapter.cpp#L44) | `X` without waiting; for calls under a latch. |

## Tests

`tests/unit/concurrency/isolation_test.cpp`.
