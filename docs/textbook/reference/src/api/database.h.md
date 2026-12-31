# `src/api/database.h`

**Why it exists.** What a program sees of Slate: open a database, connect, run SQL. Everything else stays behind it. **Used by** the command line, the example, benchmarks and tests. **Implemented in** [`database.cpp`](database.cpp.md).

```cpp
#include "api/database.h"

slate::Result<int> CountRows() {
  SLATE_ASSIGN_OR_RETURN(auto db, slate::Database::Open("shop.db"));
  SLATE_ASSIGN_OR_RETURN(auto connection, db->Connect());
  SLATE_ASSIGN_OR_RETURN(auto result, connection->Execute("SELECT * FROM orders"));
  return static_cast<int>(result.rows.size());
}
```

### `Sessions`

<!--facts-->**Where** [database.h:34–38](../../../../../src/api/database.h#L34)<!--/facts-->

The set of open connections and a flag "closed". It is owned by database *and* connections (`shared_ptr`), so the order in which a program destroys them does not matter.

### `DatabaseOptions`

<!--facts-->**Where** [database.h:40–48](../../../../../src/api/database.h#L40)<!--/facts-->

| Member | Default | |
|---|---|---|
| `buffer_pool_bytes` | 128 MiB | |
| `synchronous` | true | `false`: no syncing; a power failure can lose or destroy data |
| `lock_timeout` | 30 s | |
| `log_limit_bytes` | 64 MiB | From here on the log is emptied, as soon as no transaction is open |

### `Database`

<!--facts-->**Where** [database.h:50–81](../../../../../src/api/database.h#L50)<!--/facts-->

| Member | |
|---|---|
| `engine_`, `locks_`, `transactions_` | Owned; destroyed in a fixed order |
| `sessions_` | Shared |
| `log_limit_bytes_` | |

**Threads.** `Connect` may be called from anywhere. Each connection should belong to one thread; a mutex in it makes the others wait.

**Not copyable or movable;** connections point to it.

### `Connection`

<!--facts-->**Where** [database.h:83–147](../../../../../src/api/database.h#L83)<!--/facts-->

**Purpose.** A session. It knows whether a transaction is open.

| Member | |
|---|---|
| `database_`, `engine_`, `locks_`, `transactions_` | Not owned; dead once `closed_` is set |
| `latch_` | One statement at a time |
| `txn_` | The open transaction, else null |
| `ddl_` | Storage made and discarded by it |

**Invariant.** `txn_` is set exactly while the user's own transaction is open. A statement without one gets a transaction that never appears here.

**Isolation.** Always serializable: whole tables are locked until the end. The price: a writer blocks all readers of a table.

### `Connection::Savepoint`

<!--facts-->**Where** [database.h:130–135](../../../../../src/api/database.h#L130)<!--/facts-->

Where a statement began: last LSN and how many DDL changes there were.

| Function | Defined | What it does |
|---|---|---|
| `Database::Database` | [database.h:55](../../../../../src/api/database.h#L55), [database.h:73](../../../../../src/api/database.h#L73) | Private; no copying. |
| `Database::operator=` | [database.h:56](../../../../../src/api/database.h#L56) | No copying. |
| `Database::engine` | [database.h:69](../../../../../src/api/database.h#L69) | For tests and tools: a door past the API. |
| `Database::next_txn_id` | [database.h:70](../../../../../src/api/database.h#L70) | For tests. |
| `Connection::Connection` | [database.h:86](../../../../../src/api/database.h#L86), [database.h:105–111](../../../../../src/api/database.h#L105) | Private; made by `Connect`. |
| `Connection::operator=` | [database.h:87](../../../../../src/api/database.h#L87) | No copying. |
| `Connection::in_transaction` | [database.h:101](../../../../../src/api/database.h#L101) | Whether a transaction of the user's is open. Reads without the latch. |

## Tests

`tests/unit/api/*`.
