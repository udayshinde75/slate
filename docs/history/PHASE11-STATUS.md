# Phase 11: indexes are actually used

**458 tests passing.** Before this, the B+ tree was crash-safe, concurrent, logged — and **nothing
queried through it**. Every lookup was a full scan.

```
slate> .explain SELECT name FROM t WHERE id = 2
(project #0.1 (filter (= #0.0 2) (index-scan t using idx_id 2)))
```

## What landed

- **`CREATE INDEX` works and backfills.** An index created on a non-empty table that did not
  backfill would be worse than useless: queries would silently miss every row that predates it.
  A UNIQUE index over existing duplicates fails with an error naming the index.
- **The planner picks an index** when a WHERE clause has equalities covering all of an index's
  columns, and falls back to a scan otherwise.
- **Index maintenance on INSERT, UPDATE and DELETE.** UPDATE removes the old key before writing and
  adds the new one after -- doing it the other way round would delete the entry just inserted.

## The Filter stays above the index scan

An index narrows what is *examined*; it does not prove the predicate. A composite index may be chosen
for a prefix, and the WHERE clause may carry terms the index does not cover. There is a test that
`WHERE id = 2 AND age > 100` uses the index and still returns nothing, because bob is id 2 and aged
25.

## Deliberately narrow rules

- **Only a full equality match on every indexed column.** A prefix match or a range scan is a real
  improvement and a separate change. Guessing wrong here produces a slower plan, so the rule stays
  one that is easy to verify.
- **OR never uses an index.** A row satisfying either side could be anywhere in the index, so an OR
  cannot narrow a lookup. AND splits into independent conjuncts and can.

## Two bugs, both caught before the tests existed

**1. The index was not maintained on INSERT.** The first version backfilled at CREATE and then never
updated, so `INSERT ... ; SELECT ... WHERE id = <new>` returned nothing. The CLI showed it in the
first four-statement session.

*An index that is not maintained is worse than no index*: the planner chooses it and returns the
wrong answer silently. A missing index is slow; a stale index is incorrect.

**2. `KeyColumn`'s ordinal indexes the KEY, not the row.** I passed the table's column ordinal, so a
composite index on `(id, age)` asked for key value 2 when only 2 were supplied -- and failed with
*"key column 2 is beyond the supplied values"*. Single-column indexes worked by coincidence, because
`users(id)` has ordinal 0 either way.

The test that caught it (`CompositeIndexNeedsEveryColumn`) failed at `CREATE INDEX`, not at the
assertion it was written for.

## The strongest test

`IndexedAndUnindexedQueriesAgree` runs the same question two ways -- `WHERE id = N` (uses the index)
and `WHERE id + 0 = N` (cannot) -- across eight values, after an insert, a delete and an update. Any
divergence between the index and the table shows up as a mismatch rather than as a wrong answer
somebody has to notice.

## Range scans and composite prefixes

**473 tests passing.** `WHERE id > 5`, `BETWEEN`, two-sided ranges, and prefix matches on composite
indexes now use the index.

```
slate> .explain SELECT name FROM t WHERE a = 2 AND b > 10
(project #0.2 (filter (AND (= #0.0 2) (> #0.1 10)) (index-scan t using idx 2 > 10)))
```

### Why the equality prefix must come first

A B+ tree sorts entries by the **whole** key, so a range on column *i* is contiguous only once
columns 0..*i*-1 are pinned to a single value. An index on `(a, b)` therefore serves
`a = 1 AND b > 5` and `a > 1`, but **not `b > 5` alone** -- those entries are scattered across every
value of `a`. There is a test asserting the last case falls back to a scan *and still returns the
right answer*.

This is also the concrete reason the B+ tree was worth building rather than a hash index: ranges need
ordered entries.

### The details that silently return one row too many

- **Exclusive bounds.** `Seek` lands *on* the bound, so `>` must skip the exact match. Without that,
  `> 5` behaves like `>= 5`.
- **A partial equality match is not a point lookup.** Several entries share a prefix, so it walks the
  range rather than calling `Lookup`. The branch checks the prefix covers *every* indexed column, not
  merely that no bound was supplied.
- **Encoding a prefix needs a TRIMMED key schema.** `EncodeKey` validates one value per schema
  column, so a short value list against the full schema fails -- and returning empty on that failure
  made every prefix query silently return nothing.

### A test rewritten rather than deleted

`CompositeIndexNeedsEveryColumn` asserted a prefix match falls back to a scan. That was true until
this change, and it failed correctly. It became `CompositeIndexServesAPrefixOfItsColumns`, because
the prefix case is the more useful half of a composite index: an index on `(id, age)` should serve
every query on `id`.

### A note on the working tree

Three functions (`CollectRanges`, `TryIndexScan`, and the index scan's `Init`) were each found to
exist in more than one version, from partial edits. Each was replaced with a single authoritative
definition. Worth knowing when reading the history: a symptom that looks like a logic error can be a
second definition winning.

## ORDER BY served by an index

**479 tests passing, ASan clean.** A Sort is dropped when the plan beneath it already emits rows in
the requested order.

```
slate> .explain SELECT name FROM t ORDER BY id LIMIT 3
(limit 3 (project #0.1 #0.0 (index-scan t using idx)))     <- no sort
```

This is the largest structural win available at this point. **Sort is a blocking operator** -- it
buffers every input row before emitting the first -- so removing it turns `ORDER BY id LIMIT 10` from
*read and sort the whole table* into *read ten rows*.

### Two separate cases

1. **A WHERE clause already chose an index.** The Sort above it is then redundant if the ORDER BY is
   a prefix of that index's columns.
2. **No WHERE, but an ORDER BY with a LIMIT.** An unbounded index walk is chosen purely for its
   order.

The second is a genuine trade, not a free win: walking the index and fetching each row touches two
structures instead of one. Without statistics there is no way to know whether that beats a sort, so
it is taken **only when a LIMIT is present**, where the saving is unambiguous -- the scan stops after
N rows rather than sorting the table to find them. That is a deliberate placeholder for a cost model,
and the comment in the binder says so.

### Conservative on purpose

`SortIsRedundant` says yes only when an index scan sits at the bottom, reached through operators that
preserve order (Filter, Projection -- not Aggregate, Distinct or Join), and the ORDER BY is an
ascending prefix of the index's columns.

**A wrong "yes" returns rows in the wrong order**, which is a correctness bug rather than a slow
query. DESC therefore keeps its Sort, because reverse iteration does not exist yet -- and there is a
test asserting exactly that, rather than leaving it as an assumption.

## Reverse iteration: DESC without a sort

**482 tests passing.** `ORDER BY ... DESC` is now served by a backward index walk.

```
slate> .explain SELECT name FROM t ORDER BY id DESC LIMIT 3
(limit 3 (project #0.1 #0.0 (index-scan t using idx desc)))     <- no sort
```

`IndexIterator` gained `operator--`, and the tree gained `Last()` and `SeekLast()` -- the mirrors of
`Begin()` and `Seek()`. A descending range walks from the upper bound down rather than reversing the
output afterwards, because reversing would mean buffering everything, which is the cost this exists
to avoid.

`operator--` is a separate function rather than a direction flag: the two directions differ in how
they cross a page boundary (index 0 versus `key_count() - 1`), and a flag would put a branch in the
hot path of the common forward case.

### Two bugs, both found by a probe before any test existed

1. **The reverse walk never terminated.** Stepping off the front of the first leaf left `index_`
   holding the `kBeforeFirst` sentinel, but `End()` is a default-constructed iterator with
   `index_ == 0` -- and `operator==` compares both fields. The walk produced the right entries and
   then looped forever. A 500-key probe printing each step showed it in one run.
2. **`SeekLast` returned nothing for a key above every entry.** `LowerBound` returns `key_count()`
   there -- one past the end -- and constructing an iterator at that position materialised onto the
   next page before stepping back into the wrong leaf. It now clamps to the last real entry.

Both were found on a 500-key tree spanning many leaves, chosen so backward page transitions were
actually exercised; a five-key tree would have passed while the boundary logic was wrong.

### Mixed directions still sort

`ORDER BY a ASC, b DESC` keeps its Sort: an index walk goes forwards or backwards, not both, and
serving that would need an index declared with mixed directions. There is a test.

## Not done

Index-only scans (returning columns from the index without touching the heap), and a cost model. The
planner uses an index whenever it *can*, which is the right default at this size but is not a cost
decision.
