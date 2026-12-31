# `src/storage/table/lock_interface.h`

**Why it exists.** The heap was meant to lock rows, but the lock manager's module already depends on the heap's. An interface owned by the heap reverses the arrow: the heap says what it needs, and [`TxnLockAdapter`](../../concurrency/txn_lock_adapter.h.md) delivers it. This is the *dependency inversion principle*; `LogFlushInterface` solves the same problem for the buffer pool.

**Verified: SQL does not use it.** `Connection` leaves `TxnContext::locks` null and locks whole tables itself. The row locks run only in tests. They are a finished component waiting for a use.

### `RowLockInterface`

<!--facts-->**Where** [lock_interface.h:18–54](../../../../../../src/storage/table/lock_interface.h#L18)<!--/facts-->

Pure virtual, with a virtual destructor. The comment at the top says four functions; there are seven.

| Function | Defined | What it does |
|---|---|---|
| `RowLockInterface::~RowLockInterface` | [lock_interface.h:20](../../../../../../src/storage/table/lock_interface.h#L20) | Virtual. |
| `RowLockInterface::LockTableForRead` | [lock_interface.h:23](../../../../../../src/storage/table/lock_interface.h#L23) | Before reading single rows: IS. |
| `RowLockInterface::LockTableForScan` | [lock_interface.h:32](../../../../../../src/storage/table/lock_interface.h#L32) | Before reading everything: S. Unlike IS it conflicts with writers, and so also keeps out rows that do not exist yet (*phantoms*). |
| `RowLockInterface::LockTableForWrite` | [lock_interface.h:33](../../../../../../src/storage/table/lock_interface.h#L33) | Before writing rows: IX. |
| `RowLockInterface::LockRowForRead` | [lock_interface.h:35](../../../../../../src/storage/table/lock_interface.h#L35) | S on a row. |
| `RowLockInterface::LockRowForWrite` | [lock_interface.h:36](../../../../../../src/storage/table/lock_interface.h#L36) | X on a row. |
| `RowLockInterface::TryLockRowForWrite` | [lock_interface.h:48](../../../../../../src/storage/table/lock_interface.h#L48) | The same without waiting, for use while holding a page latch. Waiting for a lock under a latch can block for ever, as the deadlock detector knows nothing about latches. |
| `RowLockInterface::ReleaseRowAfterRead` | [lock_interface.h:53](../../../../../../src/storage/table/lock_interface.h#L53) | "Finished reading"; READ COMMITTED then lets go. |

## Tests

`tests/unit/concurrency/isolation_test.cpp`.
