# `src/concurrency/txn_lock_adapter.h`

**Why it exists.** The heap can lock rows through [`lock_interface.h`](../storage/table/lock_interface.h.md) without knowing transactions. This class connects the two and translates isolation levels into locks.

**Not used in production.** SQL locks whole tables. Only `isolation_test.cpp` uses this path; it is a finished building block for row locking.

### `TxnLockAdapter`

<!--facts-->**Where** [txn_lock_adapter.h:25–50](../../../../../src/concurrency/txn_lock_adapter.h#L25)<!--/facts-->

| Level | Shared locks | Phenomena possible |
|---|---|---|
| Read uncommitted | none | dirty reads |
| Read committed | released after each row | values change between two reads |
| Repeatable read | until the end | new rows appear (phantoms) |
| Serializable | the same | the header speaks of range locks; there are none. Scans take `S` on the table, which prevents phantoms for them |

Exclusive locks are always held to the end. Members: lock manager, transaction, table; none owned.

| Function | Defined | What it does |
|---|---|---|
| `TxnLockAdapter::TxnLockAdapter` | [txn_lock_adapter.h:27–28](../../../../../src/concurrency/txn_lock_adapter.h#L27) | Remembers its three parts. |
| `TxnLockAdapter::TakesSharedLocks` | [txn_lock_adapter.h:39–41](../../../../../src/concurrency/txn_lock_adapter.h#L39) | All levels but the lowest. |
| `TxnLockAdapter::HoldsSharedLocks` | [txn_lock_adapter.h:42–45](../../../../../src/concurrency/txn_lock_adapter.h#L42) | The two upper levels. |
