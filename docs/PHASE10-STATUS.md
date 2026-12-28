# Phase 10: the executor — SQL in, rows out

**423 tests passing, ASan clean.** A SQL string now produces rows.

```
SELECT name FROM users WHERE age > 30  ->  carol
```

## Volcano iterators

Every operator implements `Init` and `Next`, so operators compose without knowing about each other,
and a query uses memory proportional to *pipeline depth* rather than result size. `SELECT * FROM huge
LIMIT 10` reads ten rows because Limit simply stops calling Next.

Implemented: SeqScan, Filter, Projection, Sort, Limit/Offset, Distinct, plus Insert, Update, Delete,
CreateTable, DropTable.

The known cost is a virtual call per row per operator. Vectorised execution is the standard answer
and a phase 15 concern; nothing here has to change shape for it.

## Three-valued logic is the whole difficulty

SQL predicates yield TRUE, FALSE or **UNKNOWN**, and UNKNOWN is not FALSE. A WHERE clause keeps a row
only when the predicate is TRUE, so UNKNOWN and FALSE both reject -- which is why treating UNKNOWN as
FALSE *looks* right until a NOT appears above it.

The tests pin this down:

- `WHERE age = NULL` matches **nothing**, not even the row whose age is NULL
- `WHERE NOT (age = 99)` excludes the NULL row, because NOT UNKNOWN is still UNKNOWN
- `age = 25` and `NOT (age = 25)` together return **4 of 5 rows** -- the NULL row belongs to neither
  side, which is the surprising and correct consequence
- `FALSE AND UNKNOWN` is FALSE and `TRUE OR UNKNOWN` is TRUE, so both short-circuit
- `NOT IN (1, NULL)` matches nothing: the NULL might have been a match, so the answer is UNKNOWN
- `IS NULL` is the one operator that never returns UNKNOWN -- it exists to convert ignorance into a
  definite answer
- a CASE whose every WHEN is UNKNOWN falls through to ELSE

## The Halloween Problem

`UPDATE users SET age = age + 1` must increment each row **once**. A row moved by its own update can
be revisited by the same scan and updated again -- so RIDs are collected before any mutation, never
during. The test checks the resulting values, not just the affected count, because double-processing
produces a plausible count and wrong data.

## Strings are copied out at the scan

A tuple's strings point into a buffer pool page, and that page's pin is released when the iterator
advances. Every scanned string is copied into the Row, and `EvalContext` takes materialised values
rather than a `TupleRef` -- so nothing above a scan can outlive a latch. This is the same class of
bug as the parser's use-after-move, and the comment in `expression_evaluator.h` says so.

## The bug: ORDER BY on an unselected column

`SELECT name FROM users ORDER BY age` failed with *"column 2 is out of range for a row of 1"*.

Sort sits **above** Projection in the pipeline, so by execution time a row holds one projected value
-- while the sort key still referred to base column 2. I had written the warning in a comment
(*"once a projection has run, positions refer to its output"*) and then violated it one function
later.

The fix is the standard trick: bind ORDER BY keys before the projection, **append any key the SELECT
list does not already produce**, rewrite the sort key as a position into the projected row, and trim
the extra columns at the top of the plan. That is why ordering by an unselected column works at all.

A binder test then failed on the changed plan shape, which was the correct signal rather than a
nuisance -- the plan really had changed, and the S-expression showed exactly how.

## Aggregates: COUNT, SUM, AVG, MIN, MAX, GROUP BY, HAVING

**434 tests passing, ASan clean.**

```
SELECT dept, SUM(pay) FROM t GROUP BY dept HAVING COUNT(*) > 2  ->  eng|400
```

### NULL handling is the part everyone gets wrong

**Every aggregate except COUNT(\*) skips NULLs.** That single rule explains most of the surprises:

- `COUNT(*)` is 5 while `COUNT(age)` is 4, over the same rows
- `AVG(age)` is 115/**4**, not 115/5 -- the NULL is excluded from the denominator too
- `SUM` over no rows is **NULL, not 0**. COUNT is the only aggregate that returns a number when it
  saw nothing.
- `SELECT COUNT(*) FROM empty` returns **one row containing 0**, but
  `SELECT x, COUNT(*) FROM empty GROUP BY x` returns **no rows**. The group of everything exists even
  when empty; groups over no rows do not exist at all.

### The grouped-query rule

A bare column that is not a grouping key has many values per output row, so any choice among them is
arbitrary -- which is exactly the behaviour that made MySQL's historical default notorious.
`SELECT name, COUNT(*) FROM users GROUP BY age` is rejected, and the error names the fix.

### Aggregates are resolved to indices at bind time

The aggregation operator emits `[group keys..., aggregate results...]`, and everything above it --
HAVING, the select list -- reads that row **positionally**. So `SELECT COUNT(*) + 1` binds to
`(+ agg#0 1)` and the select list never recomputes an aggregate. Identical aggregates are
deduplicated: `SELECT COUNT(*) ... HAVING COUNT(*) > 1` maintains one counter.

Memory is proportional to the number of **groups**, not to input size, because accumulators hold
running state rather than rows. `COUNT(DISTINCT x)` is the exception -- it must remember what it has
seen -- which is why it is the aggregate that turns a cheap query into an expensive one.

### Two bugs, both found by a smoke test before the suite existed

1. **The evaluator had no case for `kAggregateRef`**, so every aggregate query died with "unhandled
   expression kind".
2. **The grouped-column rule fired on aggregate *arguments*.** Inside `SUM(pay)`, a bare `pay` is
   exactly what belongs there -- the rule applies to the select list, not to aggregate inputs. The
   binder was rejecting nearly every aggregate over a non-grouped column, which is most of them.

Running nine representative queries through the whole stack found both in one pass, well before the
formal tests were written.

## Joins: INNER, LEFT, RIGHT, FULL, CROSS

**446 tests passing, ASan clean.**

```
SELECT users.name, SUM(orders.amt) FROM users JOIN orders ON users.id = orders.uid
GROUP BY users.name  ->  alice|300; bob|50
```

### Columns resolve to FLAT offsets

A join concatenates its inputs, so the second table's column 0 lives at position *(width of the
first table)*. The binder gives each scope entry a `column_offset` and resolves references through
it, which means **the executor never asks which table a column came from** -- it is always just an
index into the row. `SELECT users.id, orders.oid` binds to `(project #0.0 #1.3 ...)`.

### Nested-loop first, deliberately

O(n*m), and correct for every join type and every condition -- including ones a hash join cannot
answer. `ON users.id < orders.uid` has a test precisely because a hash join with no nested-loop
fallback could not evaluate it.

The right side is **materialised once** rather than re-executed per left row. Re-running a scan for
every outer row would be O(n) full table scans, which turns a slow query into an unusable one.

Hash join is the natural next step for equijoins; the shape here does not change for it.

### Outer joins and NULLs

- LEFT keeps unmatched left rows padded with NULLs; RIGHT does the mirror; FULL does both. Each has a
  witness in the fixture -- carol has no orders, order 13 belongs to no user.
- **An UNKNOWN join condition does not match**, exactly as in WHERE. There is a test that
  `ON users.age = orders.amt` joins nothing (eve's age is NULL) while the LEFT version still keeps
  all five users.
- A column on an outer join's nullable side is marked nullable **even when declared NOT NULL**, since
  the padding can produce a NULL the schema forbids.

### The tests that were made obsolete

`JoinsAreRejectedWithAnHonestMessage` asserted joins do not bind. It failed, which is the good kind
of failure -- it was replaced with tests for what is now true. The duplicate-table-name check that
was documented as *unreachable until joins land* is now live and tested.

One test failure was my own arithmetic: I predicted 8 rows for a non-equi join where the answer is 6.
The join was right and the expectation was wrong.

## Not implemented

INSERT..SELECT, `||` (needs an output arena), LIKE patterns (exact match only), CREATE INDEX
population, subqueries. Each returns an explicit error rather than a wrong answer.
