# Review: lock wiring in TableHeap

Read-only review of `src/storage/table/table_heap.cpp` and
`src/concurrency/txn_lock_adapter.cpp`, closing the "nobody has read this" caveat in
`SESSION-NOTE.md`. No code was changed.

**Verdict:** the design is sound and the adapter is well factored. Two defects found, one of them
significant. Neither is caught by the existing suite, which is the point of reviewing.

## What is right

- **Naming by intent.** `LockRowForWrite` rather than `LockRowExclusive` keeps mode selection --
  which is isolation-level policy -- inside the adapter. The heap only knows it is about to read or
  write. `ReleaseRowAfterRead` follows the same principle: the heap announces it is done, the adapter
  decides whether that means anything.
- **Isolation policy is in exactly one place.** READ UNCOMMITTED takes no shared locks, READ
  COMMITTED releases immediately, REPEATABLE READ holds to commit -- all in `TxnLockAdapter`, none of
  it leaking into the heap.
- **Hierarchy respected.** Every row lock is preceded by the matching table intention lock.
- **Re-request guards.** The adapter checks for an already-held stronger mode before re-requesting,
  avoiding a downgrade the lock manager would reject.
- **Null `locks` means no locking**, which is what lets the catalog bootstrap before a lock manager
  exists.

## Defect 1: lock/latch ordering is inverted in InsertTuple — FIXED

`UpdateTuple` (line ~174) locks, then latches:

```
LockForWrite(txn, rid);                       // transaction lock
pool_->FetchPageWrite(rid.page_id, ...);      // then page latch
```

`InsertTuple` (line ~78) does the reverse:

```
auto guard = pool_->FetchPageWrite(page_id, ...);   // page latch FIRST
...
txn->locks->LockRowForWrite(rid);                   // transaction lock while latched
```

This is the hazard `docs/design/04` names explicitly: *never acquire a transaction lock while holding
a latch. Latches are not deadlock-detected; a lock wait under a latch is an undetectable hang.*

The deadlock detector cannot see it. Its waits-for graph is built from lock queues, and a latch wait
appears nowhere in it, so a cycle running through a latch is invisible. **Only the lock timeout
prevents a permanent hang**, and it resolves the situation by aborting a transaction that did nothing
wrong.

**Is it reachable today?** Probably not. An insert's RID is brand new, and no other transaction can
hold a lock on a RID that did not exist a moment ago. It becomes reachable as soon as slot numbers
are reused -- which is what a vacuum does (phase 16) -- or through a page being freed and
reallocated to a different table while a stale lock survives.

**Why it is written this way** is a genuine design tension, not carelessness: the RID does not exist
until the row is placed, and placing it requires the latch. Options:

1. Reserve the slot, drop the latch, take the row lock, re-latch and place. Correct, and costs a
   second latch acquisition on the insert path.
2. Keep the current order and document that fresh RIDs are uncontended by construction -- then make
   vacuum's slot reuse the trigger for revisiting it.

### Fixed with a third option: acquire without ever waiting

Neither listed option was needed. The hazard is not *acquiring* a lock under a latch — it is
**blocking** under one. So `TryLockRowForWrite` acquires or fails immediately, and the insert path
uses it at both latched call sites.

A fresh RID is uncontended by construction, so it always succeeds. If that ever stops being true —
which is what vacuum's slot reuse would do — the call fails fast and the caller must drop the latch
and retry, rather than waiting where nothing can see it waiting.

This keeps the single-latch-acquisition insert path (option 1 would have cost a second one) and does
not rely on an invariant holding forever (option 2 would have).

**Validated by mutation.** Reverting `TryLockRow` to blocking makes
`TryLockFailsImmediatelyRatherThanWaiting` fail in exactly 500ms — the fixture's blocking timeout —
with "TryLockRow blocked; a caller holding a latch would have hung here". Unlike the phase 7a crash
matrix, this guard demonstrably catches its own regression.

Three tests added: try-lock succeeds uncontended, fails in under 50ms when contended (against a
500ms blocking timeout), and leaves no residue in the queue after repeated failures — residue would
block the holder with a phantom waiter after it released.

## Defect 2: table scans take no locks at all — FIXED

`TableIterator::Advance` contains **zero** lock calls. A full scan reads every row with no row lock
and no table lock.

Consequences:

- A scan can read rows written by an uncommitted transaction. That is a **dirty read at every
  isolation level**, including REPEATABLE READ and SERIALIZABLE.
- The isolation tests pass because they exercise `GetTuple`. `RepeatableReadHoldsSharedLocksToCommit`
  verifies the point-access path and says nothing about scans.
- Nearly all query execution goes through scans, so this is the path that will matter most once
  phases 9-11 land.

**Recommended fix:** a scan should take `LockTableForRead` once at `Begin()`, and then either a row
lock per tuple (precise, expensive) or rely on the table-level S lock (coarse, cheap, and sufficient
for REPEATABLE READ). The table-level lock is the right default: a scan reads everything, so
row-level granularity buys nothing and costs a lock acquisition per row.

`TableIterator` currently has no `TxnContext`, so this needs a signature change to
`Begin(TxnContext*)`.

### Fixed, and the fix needed a sixth interface method

`Begin(TxnContext*)` now acquires before touching the first page, and a failure is carried into the
iterator rather than discarded — a scan that silently proceeds unlocked after a lock failure is a
dirty read wearing a disguise. `Begin()` with no argument still scans unlocked, which the catalog
bootstrap needs.

The first attempt reused `LockTableForRead`, and the conflict test failed. That was informative
rather than annoying: `LockTableForRead` takes **IS**, which is *compatible* with a writer's IX. That
is right for a point read, where the row-level S lock does the real work — but a scan has no single
row to lock, and must also exclude rows that do not exist yet. It needs a genuine table-level **S**.

Collapsing "read one row" and "read every row" into one intent is exactly why scans were reading
through uncommitted writes. `LockTableForScan()` now expresses the difference, and upgrades to SIX
rather than S when the transaction already holds IX for its own writes.

Three tests added: a scan blocked by an uncommitted writer, the same scan proceeding once that writer
commits, and an unlocked scan still working.

## Why the suite did not catch either

Both defects live in paths the tests do not exercise *as locked paths*:

- Every test calls `ScanIds()`, which uses the iterator -- and the iterator takes no locks, so no test
  ever observes a scan conflicting with anything.
- The insert ordering inversion needs slot reuse to become reachable, and nothing reuses slots yet.

This is the value of reading code that passes its tests: a suite tests the behaviour someone thought
to write down, and both of these are behaviours nobody thought to write down.
