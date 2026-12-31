# `src/concurrency/lock_manager.h`

**Why it exists.** Decides who may use a table or a row, who waits, and who must give way. **Used by** transaction manager, API and [`txn_lock_adapter.h`](txn_lock_adapter.h.md). **Implemented in** [`lock_manager.cpp`](lock_manager.cpp.md).

**Lock or latch?** A lock protects *data* for a *transaction*, can last long, and deadlocks are found and resolved. A latch protects *memory* for a *thread*, lasts nanoseconds, and deadlocks are excluded by the order of taking.

### `LockManager`

<!--facts-->**Where** [lock_manager.h:45–196](../../../../../src/concurrency/lock_manager.h#L45)<!--/facts-->

| Member | Purpose |
|---|---|
| `timeout_` | The last resort; 5 s by default, 30 s when opened through the API |
| `table_buckets_`, `table_entries_` | Hash table of table queues. Entries are only ever added, so finding one needs no lock |
| `row_queues_`, `row_map_latch_` | The same for rows, with a lock. Entries are never removed, so memory would grow with each row ever locked; production locks no rows |
| `waiting_txns_`, `registry_latch_` | Who is waiting, so the detector can abort by number |
| `waiters_`, `deadlocks_broken_` | Counters |
| `detector_` | The thread that looks for deadlocks |

**Rules for granting.** A request is granted if it is compatible with all granted locks *and* with all requests ahead of it. The second prevents a stream of readers from starving a writer.

**Alternatives.** *Wait-die* and *wound-wait* prevent deadlocks by age, without a detector, but abort transactions that would never have been in one. *Multi-version* control (MVCC) lets readers never wait; that would be the largest step forward for Slate.

### `LockManager::ReaderSlot`

<!--facts-->**Where** [lock_manager.h:110–112](../../../../../src/concurrency/lock_manager.h#L110)<!--/facts-->

A transaction number on 128 bytes of its own.

**Why slots.** Every statement takes a shared lock on the catalog. If each went through the queue's mutex, all statements of all threads would meet there. A reader takes one of 32 slots with one atomic exchange, mostly always the same one.

**Protocol.** The reader writes its slot and *then* looks at `strong`. A writer sets `strong` and *then* reads the slots. As with the buffer pool's marks, one of them always sees the other.

### `LockManager::LockRequest`

<!--facts-->**Where** [lock_manager.h:115–119](../../../../../src/concurrency/lock_manager.h#L115)<!--/facts-->

Who, how, and whether granted.

### `LockManager::LockQueue`

<!--facts-->**Where** [lock_manager.h:121–141](../../../../../src/concurrency/lock_manager.h#L121)<!--/facts-->

One object's requests in order, a mutex, a condition variable; `upgrading` (at most one at a time); `strong`; the slots (tables only). About 4 KiB per table.

### `LockManager::TableEntry`

<!--facts-->**Where** [lock_manager.h:145–149](../../../../../src/concurrency/lock_manager.h#L145)<!--/facts-->

A queue in the chain of its hash bucket.

| Function | Defined | What it does |
|---|---|---|
| `LockManager::GetTableQueue`, `LockManager::GetRowQueue` | [lock_manager.h:151](../../../../../src/concurrency/lock_manager.h#L151), [lock_manager.h:152](../../../../../src/concurrency/lock_manager.h#L152) | Find or create a queue; described in the `.cpp` page. |
| `LockManager::LockManager` | [lock_manager.h:51–52](../../../../../src/concurrency/lock_manager.h#L51) | Sets the timeout. |
| `LockManager::deadlocks_broken` | [lock_manager.h:98–100](../../../../../src/concurrency/lock_manager.h#L98) | How many the detector has resolved. |

**A comment that is not true:** `ForEachQueue` "every queue's latch, so a snapshot of the graph is consistent". The latches are held one after the other. See `BuildWaitsForGraph` for why it is nevertheless right.
