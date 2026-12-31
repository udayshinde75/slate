# `src/concurrency/lock_manager.cpp`

**Why it exists.** The lock manager of [`lock_manager.h`](lock_manager.h.md).

### `LockManager::Acquire`

<!--facts-->**Where** [lock_manager.cpp:128–239](../../../../../src/concurrency/lock_manager.cpp#L128) · **Called by** `LockManager::LockRow`, `LockManager::LockTable`, `LockManager::TryLockRow` · **Calls** `AbortReasonName`, `IsLockUpgrade`, `IsStrong`, `LockManager::CanGrant`, `LockManager::MoveReadersToQueue`, `LockManager::UpdateStrong`, `LockModeName`, `Status::InvalidArgument`, `Transaction::Abort` and 4 more · **Runs in the tests** 15,811<!--/facts-->

The general way, through the queue.

1. An aborted transaction gets nothing. One that has already released a lock breaks two-phase locking and is aborted.
2. Latch the queue. Wants more than `S`: set `strong`; if it was not set, move the readers from the slots into the queue.
3. Already held: the same mode is nothing to do; a weaker one is an error; a stronger one is an **upgrade**. Only one may run. Its old lock is removed and the request placed in *front*, since it could never pass those behind.
4. Compatible with everything: granted. Otherwise enter the list of waiters and wait, at most `timeout_`.
5. Aborted meanwhile, or time over: withdraw, wake the others, error.
6. Granted: wake the others, since behind several readers may now be able to go.

**The non-blocking way** looks once. **R-13:** when an upgrade fails there, the request is removed, *and with it the `S` lock already held*. The transaction still believes it has it. Only tests come here.

**Why two different upgrades cannot run together.** Both hold `S`, both want `X`, each waits for the other's `S`. No waiting would ever resolve that, so the second is aborted at once.

### `LockManager::CanGrant`

<!--facts-->**Where** [lock_manager.cpp:101–126](../../../../../src/concurrency/lock_manager.cpp#L101) · **Called by** `LockManager::Acquire` · **Calls** `AreLockModesCompatible` · **Runs in the tests** 66,815<!--/facts-->

The two conditions of the header page. The position in the queue does not matter for granted locks: an upgrade stands in front of locks that are still held.

**Worked example.** Queue: `S`(T1, granted), `X`(T2), `S`(T3). T3 is compatible with T1 but not with T2 ahead of it: it waits. T1 ends → T2 gets `X`. T2 ends → T3.

### `LockManager::TryShareWithoutQueue`

<!--facts-->**Where** [lock_manager.cpp:47–69](../../../../../src/concurrency/lock_manager.cpp#L47) · **Called by** `LockManager::LockTable` · **Calls** `FirstSlot` · **Runs in the tests** 40,664<!--/facts-->

1. `strong` is set: no.
2. Try up to 8 slots from the thread's own place on.
3. Slot taken; look at `strong` again. Not set: done.
4. Set meanwhile: try to take the number back out. Succeeds: the writer had not seen it; into the queue, behind the writer. Fails: the writer has moved it into the queue as granted, so the lock *is* held.

Step 4 is the subtle one. The comparing exchange decides who came first, with no third possibility.

### `LockManager::LockTable`

<!--facts-->**Where** [lock_manager.cpp:366–391](../../../../../src/concurrency/lock_manager.cpp#L366) · **Called by** `Connection::LockTable`, `TxnLockAdapter::LockTableForRead`, `TxnLockAdapter::LockTableForScan`, `TxnLockAdapter::LockTableForWrite` · **Calls** `LockManager::Acquire`, `LockManager::GetTableQueue`, `LockManager::TryShareWithoutQueue`, `Transaction::RecordTableLock`, `Transaction::id`, `Transaction::state`, `Transaction::table_lock` · **Runs in the tests** 47,115<!--/facts-->

First request for `S` in the growing phase: by slot. Otherwise, if a lock is held in a slot, it is first moved to the queue, because `Acquire` knows only the queue.

### `LockManager::BuildWaitsForGraph`

<!--facts-->**Where** [lock_manager.cpp:268–282](../../../../../src/concurrency/lock_manager.cpp#L268) · **Called by** `LockManager::FindCycleVictim` · **Calls** `AreLockModesCompatible`, `LockManager::ForEachQueue` · **Runs in the tests** 274<!--/facts-->

For each waiting request an edge to each *granted*, incompatible one.

**R-6.** Requests also wait for *ungranted* ones ahead of them. This edge is missing. Example: T1 holds `S` on A, T2 waits for `X` on A, T3 wants `S` on A and waits for T2; if T2's progress depends on T3, there is a circle that nobody sees. The timeout ends it, after 30 s with the default options of the API.

**Can the queues change while the graph is being built?** Yes, but no false deadlock arises. Under strict locking, "Ti waits for Tj" ends only when Tj ends (or Ti gives up). At the moment the last edge of the circle is seen, its start is alive; so the edge leading to it still exists; so *its* start is alive; and so on round the circle. All edges exist at that moment.

### `LockManager::FindCycleVictim`

<!--facts-->**Where** [lock_manager.cpp:284–324](../../../../../src/concurrency/lock_manager.cpp#L284) · **Called by** `LockManager::DetectAndBreakOnce` · **Calls** `LockManager::BuildWaitsForGraph` · **Runs in the tests** 271<!--/facts-->

Depth-first search with three colours: white = not visited, grey = on the current path, black = finished. An edge to a grey node closes a circle. The victim is the youngest in it. Ordered containers make the result the same every time.

The comment says "iterative with an explicit stack"; it is recursive. The depth is at most the number of waiting transactions.

**Cost.** O(V + E), but the graph visits each queue ever created.

### `LockManager::DetectAndBreakOnce`

<!--facts-->**Where** [lock_manager.cpp:326–346](../../../../../src/concurrency/lock_manager.cpp#L326) · **Called by** `LockManager::StartDeadlockDetection` · **Calls** `LockManager::FindCycleVictim`, `LockManager::ForEachQueue`, `Transaction::Abort` · **Runs in the tests** 246<!--/facts-->

Finds a victim, marks it as aborted under the registry's latch, wakes everybody. The victim finds the mark in its wait condition and returns `kDeadlock`. The waker takes each queue's latch before waking: otherwise the victim could have checked just before the mark and fallen asleep just after the signal (*lost wake-up*).

| Function | Defined | What it does |
|---|---|---|
| `IsStrong` | [lock_manager.cpp:12–14](../../../../../src/concurrency/lock_manager.cpp#L12) | More than `S`: `IX`, `SIX`, `X`. |
| `FirstSlot` | [lock_manager.cpp:18–22](../../../../../src/concurrency/lock_manager.cpp#L18) | A number per thread. |
| `LockManager::GetTableQueue` | [lock_manager.cpp:26–45](../../../../../src/concurrency/lock_manager.cpp#L26) | Finds a table's queue without locking; adds one under a lock, looking again first. Release/acquire on the bucket makes the new entry fully visible. |
| `LockManager::GetRowQueue` | [lock_manager.cpp:89–99](../../../../../src/concurrency/lock_manager.cpp#L89) | The same with a shared mutex. |
| `LockManager::MoveReadersToQueue` | [lock_manager.cpp:71–80](../../../../../src/concurrency/lock_manager.cpp#L71) | Slots → granted requests. |
| `LockManager::UpdateStrong` | [lock_manager.cpp:82–87](../../../../../src/concurrency/lock_manager.cpp#L82) | Whether any request is still strong. |
| `LockManager::Release` | [lock_manager.cpp:241–253](../../../../../src/concurrency/lock_manager.cpp#L241) | Removes a request, wakes all. |
| `LockManager::ReleaseTable` | [lock_manager.cpp:393–402](../../../../../src/concurrency/lock_manager.cpp#L393) | From the slot, or else from the queue. |
| `LockManager::ForEachQueue` | [lock_manager.cpp:255–266](../../../../../src/concurrency/lock_manager.cpp#L255) | Visits all queues, each under its latch. |
| `LockManager::StartDeadlockDetection` | [lock_manager.cpp:348–359](../../../../../src/concurrency/lock_manager.cpp#L348) | Starts the thread: every so often, until no circle is left. |
| `LockManager::StopDeadlockDetection` | [lock_manager.cpp:361–364](../../../../../src/concurrency/lock_manager.cpp#L361) | Asks it to stop and waits; up to one interval, since it sleeps. |
| `LockManager::UnlockTable`, `LockManager::UnlockRow` | [lock_manager.cpp:404–411](../../../../../src/concurrency/lock_manager.cpp#L404), [lock_manager.cpp:447–452](../../../../../src/concurrency/lock_manager.cpp#L447) | Release before the end; begins the shrinking phase. |
| `LockManager::LockRow` | [lock_manager.cpp:413–431](../../../../../src/concurrency/lock_manager.cpp#L413) | Requires an intention lock on the table. |
| `LockManager::TryLockRow` | [lock_manager.cpp:433–445](../../../../../src/concurrency/lock_manager.cpp#L433) | Without waiting. |
| `LockManager::ReleaseAll` | [lock_manager.cpp:454–464](../../../../../src/concurrency/lock_manager.cpp#L454) | At the end of the transaction. |
| `LockManager::table_queue_count`, `LockManager::row_queue_count`, `LockManager::waiter_count` | [lock_manager.cpp:466–469](../../../../../src/concurrency/lock_manager.cpp#L466), [lock_manager.cpp:470–473](../../../../../src/concurrency/lock_manager.cpp#L470), [lock_manager.cpp:474–476](../../../../../src/concurrency/lock_manager.cpp#L474) | For tests. |

## Tests

`lock_manager_test.cpp`, `deadlock_test.cpp`. Missing: R-6 and R-13.
