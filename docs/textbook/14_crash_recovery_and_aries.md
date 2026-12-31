# 14. Crash recovery and ARIES

From a wreck back to a database. **Files:** [`recovery_manager.h`](reference/src/recovery/recovery_manager.h.md), [`engine.cpp`](reference/src/engine/engine.cpp.md). **Before this:** [the log](13_write_ahead_logging.md).

## 14.1 The problem

The power has failed. In the data file is a mixture: changes of committed transactions are missing (*no force*), changes of open ones are there (*steal*). In the log is everything that happened up to some point.

**Goal:** the state in which every committed transaction is complete and no other has left a trace.

## 14.2 ARIES

*Algorithms for Recovery and Isolation Exploiting Semantics*, Mohan and others, 1992. Three principles:

1. **Log first.** The last chapter.
2. **Repeat history.** Redo repeats *everything*, including what will be undone at once. Afterwards the state is exactly that at the crash.
3. **Log the undoing too.** Each step back writes a record, the CLR. If the power fails during recovery, nothing is undone twice.

And three passes:

```mermaid
flowchart LR
  subgraph log["the log, from old to new"]
    direction LR
    s["begin"] --- m["…"] --- e["end"]
  end
  A["1 Analysis →<br/>who was open?"] --> R["2 Redo →<br/>repeat everything"] --> U["3 Undo ←<br/>take back the losers"]
```

**Why repeat what will be undone?** It seems wasteful. But undo says "restore slot 1 on page 8", and relies on the page looking as it did then. If one only repeated the winners, the losers' changes would be there on some pages and not on others, and each undo would first have to find out.

## 14.3 A real recovery, step by step

A program did this and then killed itself without closing:

```sql
-- before: t = {(1, 10)}, u = {}
A: BEGIN                                  B: BEGIN
A: INSERT INTO t VALUES (2, 20)
                                          B: INSERT INTO u VALUES (7, 70)
A: UPDATE t SET n = 11 WHERE id = 1
                                          B: INSERT INTO u VALUES (8, 80)
A: COMMIT
                                          B: INSERT INTO u VALUES (9, 90)
-- killed
```

**The log,** as Slate prints it:

```text
lsn=1371 INSERT  txn=5            rid=(7,1) after=35B
lsn=1472 INSERT  txn=6            rid=(8,0) after=35B
lsn=1573 UPDATE  txn=5 prev=1371  rid=(7,0) before=35B after=35B
lsn=1709 INSERT  txn=6 prev=1472  rid=(8,1) after=35B
lsn=1810 COMMIT  txn=5 prev=1573
lsn=1876 TXN-END txn=5 prev=1810
lsn=1942 INSERT  txn=6 prev=1709  rid=(8,2) after=35B
```

Check one: 1371 + 66 + 35 = 1472. The LSN is a place.

### Analysis

| Record | Transactions | Pages: first LSN |
|---|---|---|
| 1371 | 5 active, last 1371 | 7: 1371 |
| 1472 | + 6 active, 1472 | + 8: 1472 |
| 1573 | 5: 1573 | |
| 1709 | 6: 1709 | |
| 1810 | 5 **committed** | |
| 1876 | 5 removed | |
| 1942 | 6: 1942 | |

Slate's own output: `scanned 7 records, 1 txns in flight, 2 dirty pages, 1 losers, redo from 1371`. The loser is 6.

### Redo

Page 7 and page 8 on the disk are as they were before; their LSNs are smaller than 1371.

| Record | Page LSN | Do it? | Page LSN afterwards |
|---|---|---|---|
| 1371 | older | yes | 7: 1371 |
| 1472 | older | yes | 8: 1472 |
| 1573 | 1371 | yes | 7: 1573 |
| 1709 | 1472 | yes | 8: 1709 |
| 1942 | 1709 | yes | 8: 1942 |

`examined 5, applied 5`. Now u contains three rows that must not exist. *That is intended.*

### Undo

Transaction 6, backwards along `prev_lsn`:

| Undo | Written | `undo_next` |
|---|---|---|
| 1942: slot (8,2) away | CLR at 2043 | 1709 |
| 1709: slot (8,1) away | CLR at 2109 | 1472 |
| 1472: slot (8,0) away | CLR at 2175 | none |
| finished | TXN-END at 2241 | |

`undo_next` says: "when you see me, go on *there*". A CLR is itself never undone.

**Result:** t = {(1, 11), (2, 20)}, u = {}.

### And once more

Suppose the power fails now, before the log is emptied. Recovery again, on the same files:

`scanned 11 records … 0 losers`; `examined 8, applied 0, skipped (pageLSN=8)`.

Every page LSN is already as high as the record or higher. *Nothing* is done. This property is called **idempotence**: doing it twice is the same as doing it once. Without it, a crash during recovery would be fatal, and just after a power failure another one is not unlikely.

## 14.4 Crash at every point

The same log, cut off at each record, and 30 bytes into it as well. Real results, 15 openings:

| What is left of the log | t | u |
|---|---|---|
| 0 to 4 records, with or without a piece of the next | (1, 10) | empty |
| 4 records and 30 bytes **of the COMMIT** | (1, 10) | empty |
| **5 records: COMMIT is complete** | (1, 11), (2, 20) | empty |
| 6 or 7 | (1, 11), (2, 20) | empty |

There is *one* point at which everything changes, and it is the last byte of the COMMIT record. No state in between has ever been seen. If you show one thing about Slate in an interview, show this table.

Slate's own test `crash_matrix_test.cpp` does the same more thoroughly: it kills the process at every single *write*, and also lets the write arrive half.

## 14.5 A crash during undo

Undo has written the CLR at 2043, then the power fails. The new analysis: 6 is active, last LSN 2043. Redo repeats 1371 … 1942 *and the CLR*. Undo begins at 2043, sees a CLR, goes to its `undo_next`, 1709. The insert at 1942 is not touched a second time.

**Without CLRs** undo would begin at 1942 again. For "slot away" that would be harmless; for "restore the old value", after someone has used the slot anew, it would not. And with every crash during undo the work would begin from the start.

## 14.6 Indexes

A key may have moved to another page since, because somebody else has split it. So:

- **Redo** by page: "key K on page 12". At that moment in history it *was* there.
- **Undo** by tree: "delete K, wherever it is now".

*Redo physically, undo logically.* [`Engine::UndoIndexRecord`](../../src/engine/engine.cpp#L128) does it.

**Splits** are one record with whole pages, and are never undone ([chapter 8](08_indexing_and_bplus_trees.md)).

## 14.7 The order in the engine

[`Engine::Open`](../../src/engine/engine.cpp#L11) does more than the three phases, and the order has reasons:

| Step | Why here |
|---|---|
| Mark as "not closed properly" | before the first change |
| Analysis, redo | |
| Write all pages | so that redo need not be repeated |
| Forget the free list | allocation is not logged; a page may be on it and in use |
| Undo | may itself split and need new pages, hence after the free list |
| Load the catalog | it lies in tables, which are only now right |
| Next transaction number from the log | a number used twice would connect the chains of two transactions |
| Empty the log | last: until here everything can be repeated |

**Two case studies.** *"Recovery before the catalog"* was a lesson in the history notes: the other way round, the engine read the definition of a table that was never committed. *"Never reuse numbers"* is a commit of 28 December: after a restart numbers began at 1 again, and an undo followed the chain of a stranger.

## 14.8 Where Slate differs from ARIES

| ARIES | Slate | Consequence |
|---|---|---|
| Fuzzy checkpoints | none; the log is emptied when idle | Under constant load, recovery takes as long as the log is |
| Analysis from the last checkpoint | from the beginning | |
| Dirty page table filters redo | filters nothing, since it contains all pages | Each page is read once more |
| Undo of losers can run beside new transactions | first finish, then open | Simpler |
| ABORT record at the beginning of the rollback | at the *end* | "Aborted" means: finished |
| Works with row locks | could; tables are locked | |
| Log is read page by page | **completely in memory**, three times | R-22 |

## 14.9 Torn pages: what Slate cannot do

An experiment on copies. Slate was killed after inserting. In one copy the second half of page 33 was filled with zeros, as a power failure in the middle of 8 KiB can do.

| Copy | Opening |
|---|---|
| untouched | recovers, all rows there |
| page 33 torn | `cannot open: Corruption: checksum mismatch on page 33` |

The log is complete in both. But redo asks the page for its LSN, reading fails, and that is the end (**R-5**).

**Why can it not simply repeat all records for page 33?** They say "in slot 5 now stands …". For that the *other* slots must be right. If the log goes back to the creation of the page, one could begin with an empty one. If it does not, the old rows are nowhere.

**The common answer: full-page images.** The first change to a page after the log was emptied logs the *whole* page. Redo then begins with that image, whatever is on the disk. PostgreSQL does so (`full_page_writes`). Cost: 8 KiB per page touched and checkpoint.

**Does this happen in practice?** Only with a real power failure or a crash of the operating system. If only the process dies, the kernel finishes writing. Such tests as "kill -9" *cannot* find it. Slate's test tears a page on purpose, checks that it is noticed, and notes in a comment that more would be desirable.

## 14.10 Common mistakes

1. *"Redo only the committed."* Then undo cannot rely on anything.
2. *"Undo first, then redo."* Undo needs the state at the crash.
3. *"A CLR is undone if there is another crash."* Never; it is only repeated.
4. *"A transaction without COMMIT in the log was rolled back."* It *will be*, by recovery.
5. *"Page LSN equal to record LSN: apply."* No: equal means it is in there already.

## 14.11 Exercises

1. In the log above, page 8 was written to the disk after 1709. What does redo do? *(Skips 1472 and 1709, applies 1942.)*
2. Draw the undo of two losers whose records alternate. Why with *one* heap instead of one after the other? *(One pass backwards.)*
3. Write a mini-ARIES: pages as `std::array<int, 4>`, records with before and after, crash as an exception at write number *n*. Test all *n*.
4. Add checkpoints. What must be written down? *(Open transactions with last LSN; dirty pages with first LSN.)* Where does redo begin? *(At the smallest first LSN.)*
5. Design full-page images for Slate. Which record type exists already, and which flag? *(`BTREE-SMO` carries images; `kFormatPage` begins with an empty page.)*

## 14.12 Questions

1. *How long does recovery take?* In proportion to the log since it was last emptied.
2. *What if the log is damaged in the middle?* Within the last MiB: cut off, silently. Further ahead: opening fails.
3. *How do you test recovery?* Kill at every write, compare with a model of what was committed, recover *twice*.
4. *Why not simply copy the database at each commit?* For small databases, a good idea. That is what shadow paging does, page by page.
