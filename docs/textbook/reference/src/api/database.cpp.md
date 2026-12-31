# `src/api/database.cpp`

**Why it exists.** Here everything comes together: text goes in, locks are taken, the plan is made and run, the transaction ends.

### `Connection::ExecuteLocked`

<!--facts-->**Where** [database.cpp:256–310](../../../../../src/api/database.cpp#L256) · **Called by** `Connection::Execute` · **Calls** `Connection::AbortTransaction`, `Connection::BeginLocked`, `Connection::CommitLocked`, `Connection::CommitTransaction`, `Connection::RollbackLocked`, `Connection::RunStatement`, `Connection::UndoTo`, `Engine::failure`, `Parser::Parse` and 6 more · **Runs in the tests** 13,124<!--/facts-->

1. Has the engine stopped after an error? Then nothing more.
2. **Parse.**
3. `BEGIN`, `COMMIT`, `ROLLBACK` are dealt with here, since they concern the session.
4. Without an open transaction, begin one for this statement (*autocommit*).
5. Note a savepoint.
6. `RunStatement`.
7. **Success:** commit in autocommit, return the result.
8. **Failure:** in autocommit, or if the transaction was chosen as a deadlock victim or its lock timed out, roll back everything. Otherwise undo only this statement; the transaction goes on.

**Why undo only the statement?** `INSERT` of 100 rows fails at the 60th. The user may not find 59 rows, but may well want to keep what came before.

**Why everything at a deadlock?** The others are waiting for *all* the locks. Undoing one statement releases none.

**Potential risk (R-38).** The design document asks that the API let no exception escape ([01, section 8](../../../../design/01-architecture.md)). Slate reports errors as values, but the standard library throws `std::bad_alloc`. Nothing here catches it. In autocommit the transaction would then stay open and keep its locks, until the database is closed.

### `Connection::RunStatement`

<!--facts-->**Where** [database.cpp:211–254](../../../../../src/api/database.cpp#L211) · **Called by** `Connection::ExecuteLocked` · **Calls** `Binder::Bind`, `Connection::LockTable`, `Engine::catalog`, `Engine::log`, `Engine::pool`, `ExecuteStatement` · **Runs in the tests** 12,545<!--/facts-->

1. Lock the catalog: shared, or exclusively for DDL.
2. Bind and plan. Now it is known which tables are needed.
3. Check the number of parameters.
4. Lock the tables in the order of their numbers: exclusively if written, else shared. `EXPLAIN` locks none.
5. Run.

**Why in one order?** If one statement locked A then B and another B then A, each could get one and wait for the other. A fixed order excludes that *within* a statement. *Between* statements of one transaction the order is up to the user, so deadlocks remain possible.

**A second source of deadlocks:** two transactions read a table, then both write to it. Both hold `S` and want `X`. One is aborted at once. That is the price of having no `SELECT … FOR UPDATE`.

### `Connection::CommitTransaction`

<!--facts-->**Where** [database.cpp:149–170](../../../../../src/api/database.cpp#L149) · **Called by** `Connection::CommitLocked`, `Connection::ExecuteLocked` · **Calls** `Connection::AbortTransaction`, `Engine::Fail`, `Engine::FreeStorage`, `Engine::TrimLog`, `Engine::failure`, `Engine::log`, `LogManager::next_lsn`, `LogManager::size_bytes`, `Status::code` and 3 more · **Runs in the tests** 10,672<!--/facts-->

1. Commit. As a deadlock victim: roll back instead, report.
2. The commit itself failed: whether the record reached the disk is unknown. Stop the engine; recovery will decide.
3. Free the storage of dropped tables.
4. If the log has grown past its limit, and no transaction is open, empty it. That happens in the user's `COMMIT`, which then takes much longer than others.

### `Connection::UndoTo`

<!--facts-->**Where** [database.cpp:172–192](../../../../../src/api/database.cpp#L172) · **Called by** `Connection::AbortTransaction`, `Connection::ExecuteLocked` · **Calls** `Catalog::Reload`, `Engine::Fail`, `Engine::FreeStorage`, `Engine::catalog`, `Engine::failure`, `Transaction::context`, `TransactionManager::RollbackTo`, `UndoTo::operator()` · **Runs in the tests** 406<!--/facts-->

Rolls back to a savepoint. If DDL was among it, the catalog is read again from its tables, *before* any lock is released. New storage is freed. If undoing fails, the engine stops.

### `Database::Close`

<!--facts-->**Where** [database.cpp:44–75](../../../../../src/api/database.cpp#L44) · **Called by** `Database::~Database`, `Main` · **Calls** `Connection::RollbackLocked`, `Engine::Close`, `Engine::set_next_txn_id`, `LockManager::StopDeadlockDetection`, `TransactionManager::next_txn_id` · **Runs in the tests** 270<!--/facts-->

Refuses new connections, then goes round: every connection that is not busy is rolled back and marked closed. Those that are busy get another chance a millisecond later. Rounds, not a queue, since a busy one may be waiting for a lock that an idle one holds.

The destructor calls it too, but cannot report an error. Whoever wants to know whether the last write succeeded must call `Close` himself.

### `Connection::Explain`

<!--facts-->**Where** [database.cpp:312–316](../../../../../src/api/database.cpp#L312) · **Called by** `RunDotCommand` · **Calls** `Connection::Execute`, `Value::AsString` · **Runs in the tests** 377<!--/facts-->

Runs `"EXPLAIN " + sql` and puts the lines of the answer together. `EXPLAIN` takes no table locks. A text beginning with `ANALYZE` is refused by the binder ("not supported").

| Function | Defined | What it does |
|---|---|---|
| `Database::Open` | [database.cpp:13–31](../../../../../src/api/database.cpp#L13) | Opens engine, lock manager, detector (every 100 ms), transaction manager. |
| `Database::~Database` | [database.cpp:33–42](../../../../../src/api/database.cpp#L33) | Closes; destroys transactions, detector, locks, engine, in this order. |
| `Database::Connect` | [database.cpp:77–84](../../../../../src/api/database.cpp#L77) | A new session. |
| `Connection::~Connection` | [database.cpp:86–95](../../../../../src/api/database.cpp#L86) | Rolls back an open transaction, removes itself from the set. |
| `Connection::CheckOpen` | [database.cpp:97–100](../../../../../src/api/database.cpp#L97) | Error if the database is closed. |
| `Connection::Execute`, `Connection::Begin`, `Connection::Commit`, `Connection::Rollback` | [database.cpp:120–125](../../../../../src/api/database.cpp#L120), [database.cpp:102–106](../../../../../src/api/database.cpp#L102), [database.cpp:108–112](../../../../../src/api/database.cpp#L108), [database.cpp:114–118](../../../../../src/api/database.cpp#L114) | Take the latch, check, call the versions with `Locked`. |
| `Connection::BeginLocked` | [database.cpp:127–133](../../../../../src/api/database.cpp#L127) | Begins; an error if one is open. |
| `Connection::CommitLocked`, `Connection::RollbackLocked` | [database.cpp:135–140](../../../../../src/api/database.cpp#L135), [database.cpp:142–147](../../../../../src/api/database.cpp#L142) | Clear `txn_` *first*, since the call destroys the transaction. |
| `Connection::AbortTransaction` | [database.cpp:194–201](../../../../../src/api/database.cpp#L194) | Undoes all, then ends the transaction. |
| `Connection::LockTable` | [database.cpp:203–209](../../../../../src/api/database.cpp#L203) | Nothing to do if the lock or a stronger one is held; otherwise the lock manager. |

## Tests

`tests/unit/api/` runs SQL through this file; `tests/stress/crash_connections_test.cpp` uses several connections and kills the process.
