# Review: B+ tree

Read-only review of `src/index/b_plus_tree.{h,cpp}` and `b_plus_tree_page.{h,cpp}`, closing the
provenance caveat in `PHASE5-PROVENANCE.md`. No code was changed.

**Verdict:** the single-threaded tree is well built. The classic B+ tree traps are handled correctly
and, in the hardest case, documented at the point where they matter. One significant gap: **the tree
writes no log records, so indexes are not crash-safe.**

## What is right

**The copy-up / push-up distinction is correct and explained.** `SplitLeafAndInsert` states it in a
comment at the exact line where getting it wrong would matter:

> A LEAF SPLIT COPIES THE SEPARATOR UP: the key remains in the right leaf, because leaves hold all
> the data. Contrast InsertIntoParent, where an internal split PUSHES its middle key up and removes
> it from both halves.

This is the bug that makes a tree look correct for hundreds of inserts and then lose a key. It is
handled, and a future reader is told why.

**Splits are feasibility-checked, not just midpoint-chosen.** `ChooseLeafSplit` picks a preferred
split point — including the 90/10 heuristic for rightmost inserts, which roughly doubles index
density on auto-increment keys — and `FeasibleSplit` then adjusts it so both halves physically fit.
Choosing a split point that does not fit is a subtle failure mode with variable-length keys, and it
is anticipated here.

**Sibling pointers are maintained in all three directions.** A split fixes `next` on the old leaf,
`prev`/`next` on the new one, **and** `prev` on the old successor. Forgetting that third one leaves a
chain that reads correctly forward and is broken backward — invisible to any forward-only test.

**Rebalance works in entry lists rather than in-page.** Extracting both nodes, deciding
borrow-vs-merge on whether the combined entries fit, then reloading, keeps all the byte arithmetic
in one place. Delete/merge is where most hobby B+ trees break; this structure is why this one does
not.

**`Validate()` and `ValidateSubtree()` check real invariants**, including key-range containment per
subtree (`lower_bound`/`upper_bound` threaded down the recursion), not merely sortedness within a
node.

## The gap: index modifications are not logged — FIXED

```
$ grep -c "LogRecord\|log_->"  src/index/b_plus_tree.cpp   ->  0
$ grep -c "header.lsn|PageHeader" src/index/b_plus_tree.cpp ->  0
```

The tree never writes a log record and never stamps a page LSN. `recovery_manager.cpp` already
anticipates this and counts such records as skipped, with a comment saying index redo arrives when
the tree starts logging.

**Consequences, in order of severity:**

1. **A crash leaves the heap and its indexes inconsistent.** The heap is recovered by redo; the index
   is not. An index entry can point at a row that redo rolled back, or a recovered row can have no
   index entry. Every subsequent index scan then returns wrong answers — silently.
2. **Splits and merges are multi-page operations with no atomicity.** A crash midway through a split
   leaves a structurally invalid tree: a new sibling that the parent does not reference, or a
   separator pointing at a page that was never written.
3. **`page.lsn` staying zero means the buffer pool's write-ahead check is trivially satisfied** for
   index pages. That is not currently wrong, since there is nothing to order against, but it stops
   being harmless the moment the first index record is written.

Point 2 is why the design calls for `kBTreeSmo` records that are **redo-only**: undoing a
half-finished split is far harder than finishing it, so recovery always replays an SMO to completion
and transaction undo skips over it via `undo_next_lsn`. The record type already exists in
`log_record.h`; nothing emits it.

## What this means for the concurrent tree

Adding latch crabbing to a tree that does not log would produce something both concurrent and
unrecoverable. The order that follows from this review is:

1. **Log index operations first** — `kIndexInsert`, `kIndexDelete`, and redo-only `kBTreeSmo` for
   splits and merges, with page LSN stamping.
2. ~~Extend the crash matrix.~~ **Written: `tests/recovery/index_crash_test.cpp`.** It builds a
   table and an index, inserts 200 rows through both, `SIGKILL`s the process, reopens, and requires
   three things: the index is structurally valid, every recovered row is findable through it, and
   every index entry points at a row that exists.

   It **fails today, as intended**:

   ```
   200 of 200 recovered rows are absent from the index
   the index and the heap disagree on how many rows exist
   ```

   The heap recovers all 200 rows; the index recovers none. That is the finding above demonstrated
   rather than argued.

   Marked `DISABLED_` so the suite stays green, and run with
   `--gtest_also_run_disabled_tests`. **Removing the prefix is the definition of done for index
   logging** -- it should then pass with no other change.
3. **Then** latch crabbing, optimistic descent, B-link.

Doing them in the other order means debugging concurrency bugs and recovery bugs at the same time,
in the same code, with no way to tell which is which.

## Steps 1 and 2 are done: 318 tests passing, index crash test green

`index_crash_test` went from "200 of 200 recovered rows are absent from the index" to passing, with a
structurally valid index, zero missing entries and zero dangling ones.

**What the fix needed, and what each part cost:**

- `LogRecord::IndexInsert` / `IndexDelete` / `BTreeSmo`, plus `LogAndStamp` and `LogSmo` on the tree.
- **A record format change.** The payload stored one page id, used for both `page_id` and
  `rid.page_id`. For a heap record those coincide; for an index record they do not -- `page_id` names
  the leaf, the RID points into the heap. Folding them together silently corrupted the RID of every
  index record on decode. `rid_page_id` is now a separate field.
- **SMO records carry a whole page image.** A split rearranges an unbounded number of entries across
  pages; replaying it logically would mean re-running the split algorithm at recovery time. Every
  page a split touches gets its own record, including the *successor's* back-pointer fix -- omit that
  and the chain reads correctly forward while being broken backward after a crash.
- **An injected redo handler**, because the direct approach did not link. Recovery is layer 2 and the
  tree is layer 3, so `slate_recovery` calling `LeafPage` would need `slate_index`, which needs
  `slate_recovery`. `BPlusTree::RedoIndexRecord` is free-standing and registered via
  `RecoveryManager::set_index_redo`. **The linker caught a layering inversion that reads fine.**

**Two mistakes worth recording.** First, I deferred `kIndexInsert` redo on the theory that SMO page
images would cover it -- but 200 keys never split the root, so the entire tree was one leaf whose
recovery depended on exactly the record I skipped. Second, I re-ran the test twice on unchanged
output before instrumenting; the probe that showed `IndexInsert=200, BTreeSmo=0` located the problem
immediately, and should have been the first move rather than the third.

## A further gap this surfaced: the root pointer is not persisted

`root_page_id_` changes in memory when the root splits, and nothing writes it anywhere. Reopening a
tree therefore requires the caller to have recorded the *current* root, which nothing does -- the
crash test has to publish it manually before dying.

This is a real durability gap, not a test artefact: after a root split and a crash, a caller
reopening with the old root would descend into what is now an interior subtree and silently see only
part of the index. **The fix belongs with the catalog** (`slate_indexes` already has a
`root_page_id` column, and nothing writes it), which is phase 8b.

### Half done: the mechanism exists, the durability does not

**Landed and passing (321 tests):**
- `IndexInfo` and `Catalog::CreateIndex` / `GetIndex` / `GetTableIndexes` / `UpdateIndexRoot`
- `BPlusTree::set_root_changed_handler`, called whenever the root moves. A callback rather than a
  catalog pointer: the tree is an access method and has no business knowing what a catalog is.
- `UpdateIndexRoot` **appends** a new `slate_indexes` row rather than editing in place, and
  `LoadIndexes` takes the last row per oid. A crash partway through therefore leaves the PREVIOUS
  root readable -- a valid tree -- rather than a half-written row that is neither.
- Three catalog tests, including a root updated three times and recovered correctly across a reopen.

**Verified working in-process:** a probe inserting 4000 keys shows the handler firing once, the root
moving 6 -> 8, and the catalog reporting 8. Height 2. The mechanism is correct.

**Still broken across a crash.** `DISABLED_RootSplitSurvivesACrash` reports:

```
only 488 of 4000 keys are reachable -- the tree was reopened at a stale root
```

The reason is one layer down: **the catalog's own system tables write unlogged.** `Engine::Open`
attaches the log to user tables; `slate_indexes` is not one of them. So the split is durable in the
log while the row recording the new root exists only in a buffer pool that the crash discards.

An attempt to route catalog writes through the log broke `HeapAndIndexAgreeAfterASigkill` -- catalog
pages then participate in redo, and something in that interaction is wrong. **It was reverted rather
than left half-applied.** Catalog logging deserves its own increment: it changes when catalog pages
become recoverable, which interacts with the bootstrap ordering in `Engine::Open` (recovery runs
before the catalog loads, precisely because catalog pages may need redoing).

**Definition of done:** remove the `DISABLED_` prefix and have it pass.

### Done: 322 tests, both index crash tests green

`RootSplitSurvivesACrash` inserts 4000 keys (splitting the root), `SIGKILL`s the process, reopens,
and finds all 4000 reachable through the catalog's recorded root. It previously reported "only 488 of
4000 keys are reachable".

**What changed:** `Catalog::WriteIndexRow` now writes through a logged `TxnContext`, so index
metadata is recovered like user data.

**What I got wrong along the way, recorded because it matters.** The first attempt at catalog logging
broke `HeapAndIndexAgreeAfterASigkill` with "the index is not in the catalog after recovery". I
diagnosed that as undo rolling back the catalog's writes, since its `TxnContext` had `txn_id = 0` and
never committed, and added `kCatalogTxnId` with an exemption in analysis.

Both tests then passed -- but **a mutation test showed the exemption is not what fixed it.** Replacing
the check with `if (false)` leaves both tests green. A probe then showed why: exactly **one** catalog
record is logged today (`CreateIndex`); `CreateTable` and the column rows still write unlogged, so
undo has almost nothing of the catalog to find. What actually fixed it was the `TxnContext` acquiring
a non-zero `txn_id`, and I do not yet have a verified account of the mechanism.

The exemption is retained because it is the correct rule -- catalog writes genuinely must not be
undone -- and it becomes load-bearing as more of the catalog is logged. But it is **currently
untested**, and the comment in `recovery_manager.h` says so rather than claiming otherwise.

### Catalog logging completed: 323 tests, and the exemption is now verified

`CreateTable`, `WriteColumnRows` and `DeleteRowsFor` now log through `CatalogTxn()`. A table created
and then lost to a `SIGKILL` comes back with its schema intact and a usable heap
(`CreatedTableSurvivesACrash`).

Two things that fix needed beyond the obvious:

- **`TableHeap::Create` had to log its first page.** `AllocatePage` writes a zeroed page; the slotted
  layout is applied in memory. Without a record, recovery restored an addressable page with no
  layout, so the table came back and its first insert failed. The test asserts usability, not merely
  presence -- which is why this surfaced rather than passing as "recovered".
- **Deletes are logged as well as inserts.** An unlogged `DeleteRowsFor` means a dropped table
  reappears after a crash, pointing at pages that have since been reallocated.

**The caveat from the previous increment is resolved.** Re-running the mutation now that DDL is
logged, `CreatedTableSurvivesACrash` fails with "a table created before the crash was not recovered".
The exemption is load-bearing, and the original diagnosis -- undo rolling back the catalog's writes,
because a transaction with no COMMIT record is a loser by definition -- was correct. It simply had
nothing to act on until more of the catalog was logged.

The test that would have caught this all along is the same one that caught it now: assert the
recovered object is **usable**, not that it exists.

## Scope of this review

Read closely: `SplitLeafAndInsert`, `InsertIntoParent`, `Rebalance`, `DescendToLeaf`, `Validate`,
`ValidateSubtree`, and the page views. Skimmed: the iterator and the statistics helpers
(`Height`, `CountEntries`, `LeafFillFactor`), which are diagnostic rather than load-bearing.

The tree remains verified black-box by two `std::map` shadow models over ~8 seconds of randomised
operations with `Validate()` after every mutation. This review does not replace that evidence; it
adds a reading of the parts where a shadow model would be least likely to expose a rare structural
error.
