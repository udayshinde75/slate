# Phase 7: COMPLETE — ARIES recovery, verified against real crashes

**Done:** crash harness, write-fault injection, **analysis**, **redo**, heap wired to the log,
recovery verified end to end, and **undo with CLRs**. `RecoveryManager::Recover()` runs all three
passes.
**Also done:** `Engine`, which assembles the stack and runs recovery automatically on an unclean
open.
**Deferred to phase 8+:** fuzzy checkpointing (recovery currently scans from the start of the log,
which is correct but unbounded), and index redo (the B+ tree does not log yet).

273 tests passing.

## The acceptance criterion, met

`tests/recovery/auto_recovery_test.cpp` runs a real process, `SIGKILL`s it mid-workload, reopens, and
checks the result. Nothing in the test asks for recovery -- `Engine::Open` notices the unclean
shutdown and runs all three passes itself.

| | |
|---|---|
| 250 rows from a COMMITTED transaction | all recovered |
| 80 rows from an uncommitted transaction | all rolled back |
| crash *during* recovery | converges to the same state |
| clean shutdown | recovery skipped entirely |

The uncommitted case is the one worth dwelling on: the log is forced without a COMMIT record, so redo
faithfully reinstates all 80 rows and undo then has to remove them again. That exercises the full
repeat-history-then-roll-back sequence rather than letting redo quietly skip the work.

## Engine: ordering made structural rather than remembered

Two ordering constraints kept causing bugs, so they are now enforced by construction:

1. **Destruction order.** `~BufferPoolManager` flushes, and flushing consults the log for the
   write-ahead rule -- so destroying the log first is a use-after-free. It bit twice, both times
   presenting as a segfault blamed on whichever test ran last. Members are declared in construction
   order so the language unwinds them correctly.
2. **Recovery precedes the catalog.** The catalog lives in ordinary tables, so its own pages may be
   among those needing redo. Loading it first would mean reading pages recovery has not yet repaired.

`Engine::Open` also attaches the log to every heap centrally. Doing that per-caller would mean one
forgotten call makes one table silently unrecoverable.

## Undo (`RecoveryManager::Undo`)

Rolls back every loser by walking its `prev_lsn` chain backwards, writing a **compensation log
record** for each step. Records are processed in **globally descending LSN order** rather than one
transaction at a time — that is what turns many interleaved rollbacks into a single backward pass
over the log.

`undo_next_lsn` became a real field in the record format rather than being smuggled into a payload.
CLRs are a first-class ARIES concept and hacking them in would have been exactly the kind of
shortcut that causes a subtle bug later.

**Why CLRs exist, demonstrated:** `UndoIsIdempotentViaClrs` rolls back a transaction, re-analyses the
log — which now contains the CLRs — and rolls back again. The second pass undoes **zero** records,
because meeting a CLR means that step was already compensated, so undo jumps straight to
`undo_next_lsn`. Without them, repeated crashes during recovery would undo the same action many
times, which for non-idempotent operations is corruption rather than mere waste.

Atomicity is now demonstrable: an uncommitted transaction's 25 rows vanish completely, a committed
transaction's rows are untouched alongside it, and an uncommitted DELETE is rolled back by restoring
the row from its before-image.

## End to end: rows that never reached disk come back

`recovery_e2e_test.cpp` inserts 300 rows through the real heap, abandons the buffer pool without
flushing (so the log is durable and the data pages are not), reopens, and runs analysis + redo. All
300 rows return, values checked individually rather than merely counted.

This is what everything before it was building toward. Analysis and redo had only ever been tested
against *synthetic* logs applied to real pages — legitimate, and it caught real bugs, but it could
not show that the heap logs what recovery expects to read. Closing that loop immediately exposed
three defects that synthetic testing structurally could not:

**1. The page-chain link was never logged.** `InsertTuple` extends the chain with
`page.set_next_page(fresh_id)` — an in-memory mutation with no log record. After a crash the new page
existed on disk but nothing pointed at it, so the scan could not reach it. 187 of 300 rows survived;
the rest were stranded on unreachable pages. `LogRecord::LinkPage` now records it.

**2. The redo handler for page allocation was destructive.** It called `SlottedPage::Initialize`,
which *zeroes* the page — so redoing an allocation would have wiped any live rows on a page that had
survived. It now re-establishes the chain link instead and never re-initialises blindly.

**3. Redo did not repeat history for allocation.** `page_count` lives in the header and only becomes
durable at checkpoint, so a crash reverts it and every page allocated since reads as "beyond the
high-water mark" — unreadable, though its bytes are on disk. This was the gap Phase 1 documented and
explicitly deferred to the WAL. `DiskManager::EnsurePageCount` closes it: the log names the page, so
redo raises the mark to reach it.

A fourth, subtler one followed: a page recovered that way claims `page_type == kHeap` (AllocatePage
stamps it) but has `free_ptr == 0`, because the slotted layout is applied in memory by `TableHeap`
and the crash lost exactly that. Detecting "unformatted" needs the free pointer, not the type.

**Every one of these is a silent-data-loss bug**, and none was reachable without an end-to-end test.

## Redo (`RecoveryManager::Redo`)

Repeats history from `redo_lsn`, applying every redoable record through three filters:

1. **Page not in the dirty page table** — every change to it reached disk before the crash.
2. **`recLSN > record.lsn`** — this change predates the earliest one still missing.
3. **`page.lsn >= record.lsn`** — the page already carries this change.

Filter 3 is the one that matters. It is a single integer comparison, and it is the entire reason redo
is **idempotent** — and therefore why crashing *during* recovery is survivable: recovery simply runs
again and skips everything it already did. There is a test asserting a second redo pass applies zero
records and that all 20 records take filter 3.

Redo also **repeats history for losers**, which looks wasteful but is not: undo can only reverse a
change it can see, so the page must first be restored to its exact state at the crash.

`SlottedPage` gained two recovery-only operations, `RedoPlaceAt` and `RedoDeleteAt`, which place at
an **exact** slot. `Insert()` chooses its own slot, which is wrong for redo: the RID was assigned
before the crash and is already in the log and possibly in an index, so redo must reproduce the
original placement rather than an equivalent one.

## A real API defect found while testing

The redo tests segfaulted in `TearDown`. Not a redo bug: `~BufferPoolManager` flushes, and flushing
consults the log to honour the write-ahead rule — so destroying the `LogManager` first leaves the
pool holding a dangling pointer. It presents as a crash attributed to whichever test ran last rather
than to the real cause.

`set_log()` now documents the constraint at the source. The deeper fix — making the dependency
un-misusable rather than documented — is worth doing when the engine facade is assembled.

## Analysis pass (`src/recovery/recovery_manager.{h,cpp}`)

Scans forward from the last checkpoint and rebuilds the state that existed at the crash:

- **Transaction table** — every transaction still in flight, with the head of its `prev_lsn` chain
  (which is where undo will start) and its outcome.
- **Dirty page table** — page to `recLSN`, the LSN of the record that *first* dirtied it. Only the
  first record sets it: moving `recLSN` later would make redo skip changes that never reached disk.
  There is a test for exactly that.
- **`redo_lsn` = min(recLSN)** — where redo begins. Everything earlier is known to be on disk, so
  replaying it would be wasted work.
- **Losers** — everything without a COMMIT record. Note an explicitly *aborted* transaction is still
  a loser: the abort was logged, but nothing guarantees its undo had finished when the crash hit.

Twelve tests, all passing on the first run, built against synthetic logs so histories that would be
hard to produce by crashing at exactly the right instant can be constructed directly. Analysis is
also verified **idempotent** (recovery gets re-run when a crash interrupts recovery) and tolerant of
a **torn log tail**, which is what a crash actually leaves behind.

## Why the harness came first

The design doc's rule for this phase is blunt: *"Recovery bugs are silent. Build the harness first,
then the recovery code."* Recovery code that has never been executed under a real crash is
decorative, and writing it before there is any way to falsify it is how projects end up with a
recovery path that has never once run.

## What the harness does

`tests/recovery/crash_matrix_test.cpp` forks a child, lets it run a real workload against a real
database, and **SIGKILLs it** at 24 different points chosen to straddle checkpoints, page fills and
buffer-pool evictions. Each point gets its own fresh database; the parent then reopens and audits it.

SIGKILL to a forked child rather than a mock, because a mocked "crash" unwinds the stack, runs
destructors and flushes buffers — none of which a real crash does. Here, whatever the kernel had not
yet written is simply gone.

## What it currently asserts

Structural, because there is no redo/undo yet:

- the database **opens, or fails with a clean `kCorruption`** — never hangs, never crashes, never
  silently presents an empty database
- every page below the high-water mark verifies checksum **and** self-identification
- the free list is traversable and acyclic
- the catalog loads and every table it names still has a schema
- every surviving row decodes

A second test crashes the *same* database eight times in a row and requires it stays coherent —
reopening already rewrites the header, so idempotence matters before ARIES exists.

## What this validates

It passed on the first run, which is evidence for the Phase 1–4 design decisions rather than an
accident:

- **dual header pages with alternating generations** (ADR-0001 era) — a torn header write can only
  damage the older slot
- **checksums plus embedded page id** — bit rot and misdirected writes both caught
- **free-list ordering** — deallocate publishes the link before the head, so a crash leaks a page
  rather than corrupting the list
- **catalog bootstrap ordering** — the header's catalog root is published last

## Mutation test: the harness has a measured blind spot

The harness was validated by deliberately breaking an invariant and checking whether it noticed.
`DatabaseHeader::SlotFor` was changed to always return slot 0, removing the alternation that makes a
torn header write survivable.

| | broken alternation detected? |
|---|---|
| `crash_matrix_test` (SIGKILL sweep) | **no — still passed** |
| `disk_manager_test` (targeted torn-write simulation) | **yes — 3 tests failed** |

**The crash matrix did not catch it.** The reason is structural, not a tuning problem: the sweep kills
at *operation* boundaries, and the workload performs only 8 checkpoints across 4000 inserts. The
probability of SIGKILL landing inside one of 8 short write-plus-fsync windows is close to zero.

So the two layers cover different axes, and neither substitutes for the other:

- **Deterministic unit tests** have the power to hit narrow I/O windows, because they simulate the
  damage directly rather than hoping to land on it.
- **The crash matrix** covers whole-system coherence across many crash timings — page state, free
  list, catalog, row decoding — which no unit test does.

The honest claim is therefore *"storage stays coherent across a SIGKILL sweep"*, not *"crash-safe"*.

### The gap is now closed

`src/storage/disk/fault_injection.h` adds a seam inside `FileHandle::WriteAt`, compiled out unless
`SLATE_FAULT_INJECTION=ON`. It converts crash timing from a probability into an **enumeration**:
abort before physical write N, or tear write N in half, swept over every N. This is a seam rather
than a mock — the real FileHandle, real syscalls and real file are all still in play; only the moment
of death is chosen.

`WriteFaultMatrixTest` sweeps both fault kinds across every reachable write point against an
**already-created** database (faulting during creation asserts nothing: a database that was never
written cannot be expected to open).

## What the enumerated sweep established

**Aborting before any physical write: coherent at every point.** The database opens, every page
verifies, the free list is traversable, the catalog loads, and every surviving row decodes.

**Torn writes: damage is always detected, never silent.** And this produced the most useful result of
the phase — a torn write at physical write 2 leaves a data page with a checksum mismatch. The
database still opens (the dual header holds), but that page is unreadable.

**That is not a storage bug. It is the precise demonstration of why redo exists.** Detecting the
torn page is the storage layer's job, and the checksum does it reliably. *Repairing* it is recovery's
job, and recovery does not exist yet. Asserting full page readability today would be asserting that
ARIES is already written.

So `TornWritesAreAlwaysDetectedNeverSilent` currently requires:
- the database still opens
- damage is always reported as a clean `kCorruption`, naming the page
- nothing corrupt is ever served silently as valid data

**When redo lands, tighten it to full page readability.** If it fails at that point, redo is not
doing its job — which makes this test the acceptance criterion for Phase 7b rather than merely a
regression guard.

## Corrections made while validating

Two of my own assertions were wrong and were caught by running the sweep:

1. **"Must open after any crash" applied to write 1**, where the child dies before a single byte is
   written. A database that was never created cannot open; that is a legitimate state, not
   corruption. Fixed by pre-creating the database so faults land on established state.
2. **A coverage floor of `faulted > 60`** when the workload performs only ~18 physical writes — the
   buffer pool absorbs most inserts and reaches the device only on eviction and checkpoint. The
   sweep saturates long before 120; the floor now guards that the injector fires at all rather than
   asserting a write count that cannot occur.

## What Phase 7b adds here

Once redo/undo exist, the transactional assertions drop straight into `AssertCoherentAfterCrash`:

- every transaction that returned committed is fully present
- no uncommitted transaction is present, even partially
- recovering the same state twice yields the same result (redo idempotence, via the page-LSN check)
- crashing *during* recovery is survivable
