# Phase 8: concurrency control — lock manager landed

**Done:** `Transaction`, lock modes with the full compatibility matrix, hierarchical `LockManager`
with FIFO queues, rigorous 2PL enforcement, upgrade handling, lock timeouts, **deadlock detection**.
**Also done:** `TransactionManager` — begin, commit, and live rollback.
**Also done:** the heap now takes locks, and isolation levels are enforced.
**Next:** the concurrent B+ tree (latch crabbing, then optimistic descent, then B-link), and range
locking to close phantoms at SERIALIZABLE.

311 tests passing.

## Isolation, enforced

`slate_concurrency` already depends on `slate_table`, so the heap cannot depend back on
`LockManager` without a cycle. It depends on `RowLockInterface` instead -- five methods, implemented
by `TxnLockAdapter` on the concurrency side. Same pattern as `LogFlushInterface` and for the same
reason: the heap needs to say *"I am about to write this row"* and has nothing to gain from knowing
about lock modes, queues or deadlocks.

| level | shared locks | consequence |
|---|---|---|
| READ UNCOMMITTED | none | dirty reads, by definition |
| READ COMMITTED | taken, released when the read returns | no dirty reads; non-repeatable reads |
| REPEATABLE READ | held to end of transaction | repeatable; phantoms still possible |
| SERIALIZABLE | as above | range locking still to come |

Exclusive locks are held to end of transaction at **every** level. That is rigorous 2PL for writes,
and it is what prevents cascading aborts: nobody can read uncommitted data, so nobody has to be
rolled back when a writer aborts.

The tests assert the levels by their observable behaviour rather than by inspecting internals:
READ UNCOMMITTED genuinely reads an uncommitted value, READ COMMITTED lets a writer straight through
after a read, and REPEATABLE READ blocks that same writer.

`ReleaseRowAfterRead` is a deliberate, documented departure from two-phase locking for READ
COMMITTED only. Releasing a lock normally pushes a transaction into its shrinking phase, which would
abort its next acquisition -- so the state is explicitly restored. Non-repeatable reads are the
level's defining property, not an accident.

## TransactionManager

Commit order is fixed and the reason is written into the header:

1. append the COMMIT record
2. **flush the log up to it — the transaction is committed here**
3. release locks
4. append TXN-END, mark committed

Releasing locks before step 2 would let another transaction read data that is not yet durable; a
crash would then have committed the reader on the strength of a writer that never committed.

**Rollback reuses the recovery machinery deliberately.** `RollbackChain` walks the transaction's
`prev_lsn` chain writing CLRs, in the same shape as `RecoveryManager::Undo`. A live rollback and a
crash-recovery rollback must not be able to diverge: a bug in only one of them would be nearly
impossible to notice, because each is exercised by a different kind of test.

Atomicity is now demonstrable **without crashing anything**: 30 inserts vanish on rollback while a
committed neighbour's 10 rows survive; deleted rows come back; an updated value reverts to its
before-image; and a second rollback attempt finds the CLRs and does no further work.

## Deadlock detection

**Detection, not prevention.** Prevention schemes (wait-die, wound-wait) abort transactions that
would never actually have deadlocked; that abort rate costs more than a background thread does.

- **Waits-for graph** built from the lock queues: an edge from an ungranted request to every granted
  request it conflicts with, in the same queue.
- **Deterministic cycle detection.** Nodes and edges are explored in ascending transaction id (the
  graph is a `std::map` of `std::set`, so the ordering is structural rather than incidental). A
  non-deterministic detector makes deadlock tests flaky, flaky tests get disabled, and disabled tests
  are where the bugs live. There is a test asserting the same graph yields the same victim twenty
  times running.
- **Victim = youngest in the cycle** — highest id, least work done, least work discarded.
- **`DetectAndBreakOnce()` is exposed** so tests need no sleeping, alongside the background thread.

Tests cover: no cycle when nobody waits; a waiting *chain* correctly not reported as a cycle; the
classic two-transaction cycle with the survivor completing; a three-transaction cycle; determinism;
and the background detector firing unprompted with a 10-second lock timeout set, so it is detection
and not the clock that resolves it.

## What is here

- **Five lock modes** — IS, IX, S, SIX, X — with all 25 compatibility cells asserted individually.
  Intention modes are what let table-level and row-level locking coexist: to lock one row exclusively
  a transaction takes IX on the table and X on the row, so a transaction wanting the whole table with
  S sees the IX and waits rather than inspecting a million row locks.
- **FIFO queues, not grant-on-compatibility.** Granting purely on compatibility starves writers: a
  steady stream of readers means an X request never runs. There is a test that queues a writer behind
  a reader, then arrives with a second reader, and requires the late reader to wait.
- **Rigorous 2PL** — all locks released at end of transaction, in one place. Acquiring after
  releasing aborts the transaction.
- **Multi-granularity enforcement** — a row lock without an intention lock on its table is rejected,
  and an X row lock under only IS is rejected.
- **Upgrade conflicts rejected outright.** Two transactions both holding S and both wanting X
  deadlock with no cycle through distinct resources for a detector to find, so the second upgrade is
  refused rather than left to hang.
- **Lock timeouts** as a backstop, so a bug in the (not yet written) detector turns a hang into an
  abort. A hang in production is worse than a rollback.

## The bug the tests caught

An upgrading transaction is re-queued at the **front**, because it already holds a conflicting lock
and could never succeed waiting behind newcomers. But `CanGrant` originally checked only requests
*ahead* of the requester — and nothing is ahead of the front. So an upgrade was granted **while
another transaction still held a conflicting S lock**.

That is a serializability violation, not a fairness quirk: two transactions would have believed they
held incompatible locks on the same object simultaneously.

`CanGrant` now checks two independent conditions, and both are necessary:

- an incompatible **granted** lock anywhere in the queue — position is irrelevant to a lock already held
- an incompatible request queued **ahead** — which is what prevents writer starvation

Only `SecondConcurrentUpgradeIsRejected` caught it. The other fifteen tests passed throughout,
including the contention test with eight threads, because none of them combined an upgrade with a
concurrently held conflicting lock.

## Not yet done

- **Deadlock detection.** Cycles currently resolve by timeout, which works but aborts a victim later
  than necessary and cannot distinguish deadlock from slow.
- **The heap does not take locks yet.** `LockManager` is correct in isolation and tested as such;
  wiring it into `TableHeap` is the next integration step, and it belongs with the transaction
  manager rather than bolted on here.
- **Isolation levels are declared but not enforced.** `IsolationLevel` exists on `Transaction`; the
  lock discipline that distinguishes READ COMMITTED from REPEATABLE READ comes with that wiring.
