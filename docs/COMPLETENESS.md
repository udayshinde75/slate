# What works, what does not

**573 tests passing, ASan clean** (as of 2026-12-28). Written after an audit rather than from memory, because the two
had drifted apart.

## Verified end to end, through the CLI

A statement typed at the prompt goes: lexer -> parser -> binder -> cost model -> executor -> heap and
index -> WAL -> disk, and back.

- **DDL**: CREATE TABLE, DROP TABLE, CREATE INDEX (with backfill)
- **DML**: INSERT (multi-row), UPDATE, DELETE, all maintaining indexes
- **Queries**: WHERE, projections, expressions, ORDER BY (both directions), LIMIT/OFFSET, DISTINCT
- **Joins**: INNER, LEFT, RIGHT, FULL, CROSS
- **Aggregates**: COUNT, SUM, AVG, MIN, MAX, GROUP BY, HAVING, COUNT(DISTINCT)
- **Access paths**: sequential scan, index point lookup, range scan, reverse scan, composite prefix,
  chosen by cost
- **Transactions**: BEGIN / COMMIT / ROLLBACK interactively, with autocommit otherwise
- **Durability**: data and indexes survive a process restart; ARIES recovery runs on unclean open

## Two audit findings

**A round-trip test appeared to fail** -- data seemed lost across a restart. It was a missing binary
from a stale reconfigure, not a data bug. Verified properly afterwards: rows and indexes both
survive. Worth recording because "the database lost my data" is exactly the claim that should not be
made on a single unverified observation.

**`kNotImplemented` for transaction control in the executor is correct**, not a gap. BEGIN is a
statement about the session, and `Connection` handles it; the executor never sees one.

## Filled this session

- **`||`** -- was returning "needs an output arena". Computed strings now live in a caller-supplied
  `std::deque<std::string>` owned by the output row, so they last exactly as long as the row that
  refers to them. `NULL || x` is NULL, not the empty string.
- **LIKE** -- was *exact match only*, which is worse than unimplemented: `LIKE 'al%'` returned a
  plausible empty result rather than an error. Now supports `%` and `_`, matched iteratively with a
  single backtrack point. Recursion would be exponential on `'%a%a%a%a%'`, which a user can type;
  there is a test asserting the pathological case completes in under a second.

## Subqueries (added after this audit)

**507 tests passing, ASan clean.** `IN (SELECT ...)`, `NOT IN`, `EXISTS`, and scalar `(SELECT ...)`.

**Uncorrelated only, and evaluated once.** The inner query does not see the outer row, so each
subquery runs a single time and its result is reused for every outer row. Running them per row would
give the same answer at N times the cost -- and that difference is exactly why correlated subqueries
are slow enough to be worth rewriting into joins.

Binding swaps in a **fresh scope** for the inner query, so its names resolve against its own FROM
clause. A reference to an outer column therefore fails to resolve, which is the correct error until
correlated subqueries exist -- there is a test asserting it is an error rather than something
silently misresolved.

### The NOT IN NULL rule

A NULL anywhere in the subquery's result makes every non-match UNKNOWN rather than FALSE, because the
NULL might have been the match. So `x NOT IN (SELECT ...)` returns **nothing at all** once the
subquery yields a single NULL.

This is the most surprising thing about NOT IN and it silently empties result sets in production, so
it has a test of its own rather than a line in a bigger one.

## INSERT ... SELECT (added after this audit)

**513 tests passing, ASan clean.**

```sql
INSERT INTO archive SELECT id, name, age FROM users WHERE age > 25;
INSERT INTO copy (name, id) SELECT name, id FROM users;   -- list order, not schema order
```

The source is bound in a **fresh scope**, like a subquery, so its names resolve against its own FROM
clause. Arity is checked at bind time rather than discovered mid-insert, when half the rows would
already be written.

### The Halloween Problem again, in its INSERT form

`INSERT INTO t SELECT ... FROM t` must read the table **as it was**, not as it is becoming. Here the
consequence is worse than the UPDATE version: each inserted row would feed the scan and the statement
would never terminate. The source is therefore materialised in full before any row is written, and
there is a test asserting a self-insert copies each original row exactly once.

## Index-only scans (added after this audit)

**520 tests passing, ASan clean.**

```
slate> .explain SELECT id FROM users WHERE id = 2
(project #0.0 (filter (= #0.0 2) (index-scan users using idx index-only 2)))
```

When the index contains every column a query touches, the row is built from the **decoded key** and
the heap is never read. That removes one random page read per matching row, which is most of what a
non-covering index scan costs -- and is exactly why adding a column to an index to make it "covering"
is worth doing.

`DecodeKey` was written in phase 5 with the comment *"needed only for index-only scans (phase 11)"*.
It is now used for that.

### Covering means EVERY referenced column

Not just the select list -- WHERE, ORDER BY, GROUP BY and HAVING all count. `SELECT *` references
every column and is therefore almost never index-only, which has a test.

### Three bugs, each found by running rather than reading

1. **Segfault.** The point-lookup path records a RID but no key, and `Lookup()` cannot return one. An
   index-only scan now always takes the walk, which costs one comparison and keeps a single code path
   producing keys.
2. **The descending walk did not record keys either** -- the same omission, in the mirror function.
3. **`key column 1 is beyond the supplied values`.** Range bounds encoded a partial value list
   against the full key schema. This was the FOURTH appearance of that trap, so it is now one
   helper, `EncodePartial`, that every caller uses.

### Index-only through an aggregate (the gap, now closed)

`COUNT(*)` is now index-only. It references no particular column, so **any** index covers it -- and
counting without touching a single row is the largest win this offers.

The covering walk passes through Aggregate, collecting its grouping keys and aggregate arguments. So
`SUM(id)` and `GROUP BY id` are covered by an index on `id`, while `SUM(age)` and `GROUP BY name`
correctly are not.

**A mutation test corrected a claim I had made about this.** I asserted the bound-plan collection
was what prevented a wrong answer. Removing it changed no decision: `CollectReferencedColumns`
already walks function-call arguments from the AST, so `SUM(age)` was rejected by that path all
along. Disabling the *select-list* walk instead does break a test, which identifies the actual guard.

The bound-plan collection is kept as deliberate redundancy -- the two paths could drift, and a future
expression form the AST walk fails to recognise would still be caught by one working from resolved
positions. The comment now says it is redundant rather than claiming it is the protection.

## Hash join (added after this audit)

**531 tests passing, ASan clean.**

Build a hash table on the right input, probe once per left row: **O(n + m)** instead of nested-loop's
O(n × m). For two 10,000-row tables that is 20,000 operations against 100,000,000.

Chosen automatically when the join condition yields equijoin keys. `ExtractJoinKeys` splits a
conjunction into `left.a = right.b` pairs, requiring each side to read exactly one input and the two
to differ -- so `a.x = a.y` is recognised as a filter rather than a key, and hashing on it would
build a table keyed by a value the other side never produces.

**Nested-loop is not a fallback for correctness; it is the only option for an inequality.**
`ON a.id < b.uid` has no key to hash on, and there is a test asserting it still runs and still
returns the right answer.

NULL keys are excluded from the hash table entirely, because a NULL never equals anything -- not even
another NULL. Those rows can appear only through outer-join padding.

### The test that mattered, and why the obvious one did not

A mutation forcing nested loops everywhere **passed every correctness test**. That is not a gap in
the tests -- it is the defining property of the feature: both algorithms must return identical
results, or the optimiser's choice becomes visible to the user as a wrong answer.

So correctness tests structurally cannot prove the hash path runs. `QueryResult::join_algorithm`
exposes which one was chosen, and `HashJoinIsActuallySelectedForEquijoins` asserts it. That test does
fail under the mutation, which makes it the only one carrying the claim.

Worth generalising: when an optimisation is *required* to be invisible in its output, the output
cannot verify it was applied.

## Non-unique indexes, and surviving a crash (fixed 2026-12-28)

**545 tests passing on macOS, ASan and UBSan clean.**

`CREATE INDEX` without `UNIQUE` rejected duplicate values. The tree requires distinct keys and
expects a non-unique index to append the RID; `AppendRid` existed and was tested, but no SQL path
called it. Every index test happened to use a column of distinct values, so all of them passed.

What changed:

- Entries in a non-unique index carry the RID, on backfill, insert, update and delete alike.
- Index scans compare bounds by prefix. This also fixed `a <= 5` on an index over `(a, b)`, which
  dropped the rows where `a = 5`.
- `CREATE INDEX` builds the tree first and registers it last. A failed build used to stay registered
  and answer queries from a partial index.
- A stale entry is skipped rather than ending the scan.

**Any index plus a crash left a database that would not open.** Two causes: the empty root page was
never logged, and recovery treated records written outside a transaction as an unfinished one and
tried to undo them. The older crash tests closed the database cleanly after creating the index, which
hid both. `IndexesCreatedThroughSqlSurviveACrash` does not.

A database file holding a plain index from before this change must be recreated: its entries have no
RID, so deletes will not find them.

## Rollback, for a statement, a transaction or a crash (fixed 2026-12-28)

**566 tests passing on macOS, ASan and UBSan clean**; TSan clean on the concurrency and rollback suites.

Rolling back now restores a table and its indexes together, whether the cause is `ROLLBACK`, a
statement failing partway, or recovery finding an unfinished transaction. Index changes are undone by
key, through the tree, because a split or merge may have moved the entry since. Live rollback and
recovery share the code that undoes each step.

- **A failed statement inside a transaction undoes only itself.** It used to leave its first half
  behind for `COMMIT` to keep.
- **Transaction ids never repeat.** They restarted at 1 every session: the first one collided with
  `kCatalogTxnId`, which recovery treats as committed, and any other could inherit an old `COMMIT`.
- **`CREATE INDEX` is refused after other changes in the same transaction.** An index is not itself
  rolled back, so it would keep describing rows that `ROLLBACK` took away.

Undoing an insert is a delete, which exposed older bugs that rollback depends on:

- **An index that shrank by a level was corrupt.** The new root was never saved, so a large `DELETE`
  followed by an `INSERT` could make a query loop forever, no rollback needed.
- **Leaf merges were not logged**, so a crash after a large `DELETE` damaged the index.
- **Rows that outgrew their page were not logged as moved.** `ROLLBACK` kept the new value.
- **The list of free pages could be stale after a crash** and offer a page in use. It is now dropped
  on recovery, which wastes some space.
- **A completed rollback of an INSERT, then a crash**, replayed the row as zero bytes and aborted.

## Commits that recovery could not see (fixed 2026-12-28)

**572 tests passing on macOS, ASan and UBSan clean.**

Recovery reads the log until the first damaged record. Three things could leave a commit beyond it, or
stop recovery from running at all:

- **A crash that left half a record at the end of the log.** Later records were appended after it, so a
  second crash lost everything committed in between. After an unclean shutdown, `LogManager::Open` now
  cuts the damaged end off. Only one buffer is ever being written, so it refuses to cut more than that
  (1 MB) and reports corruption instead, leaving the file unchanged.
- **A failed log write**, as on a full disk. It left a hole, and later commits beyond it were reported
  durable. The log now refuses all further writes until the database is reopened.
- **A shutdown or an open that failed partway** was still recorded as a clean shutdown, so the next open
  skipped recovery. The engine now records one only after everything has been saved.

Commits already stranded behind old damage, by a build from before this change, are not recovered.

## Known bugs, reproduced and not yet fixed

- **A crash in the middle of a split or merge can damage that index.** Each page is logged as its own
  record. With the log cut at 150 points inside such a sequence, 81 left an index disagreeing with its
  table; at 151 points outside one, none did. The table itself was right every time. The sequence
  needs to become a single record.
- **DROP TABLE leaves the table's indexes in the catalog**, so their names cannot be reused.

Not tested: several connections writing at once through SQL. The executor never takes row locks, so
nothing separates their changes, and a rollback could undo a value another connection has replaced.

## Not implemented, and honest about it

- **Cost-based build-side choice.** The right input is always the build side. Choosing by size needs
  statistics on both inputs.
- **Correlated subqueries** -- rejected cleanly at bind time rather than misresolved.
- **NULLs in a UNIQUE index** -- two NULLs count as duplicates, where standard SQL allows any number.
  Ordinary indexes accept them.
- **String functions**, DATE arithmetic, CAST, `ORDER BY` on an expression.

## Known-unverified, carried from earlier phases

- **`btree_concurrency_bench` has never produced a scaling number.** The dev container has one
  hardware thread, so the benchmark refuses to print a table it cannot measure. B-link (step 3 of
  the concurrent tree) is deferred until it can run on real hardware.
- **The cost model's constants are guesses.** `kRandomPageMultiplier = 4.0` and
  `kRangeSelectivity = 0.30` are reasoned defaults, not measurements. The tests pin down the
  *decisions* so the constants can be calibrated without rewriting the suite.
- **`CostModel::Gather` walks the heap** counting rows on every planned statement. Correct, not
  fast.

## Suggested order from here

1. **Subqueries** -- the largest gap between this and SQL a person would recognise.
2. **Index-only scans** -- a large win, and cheap now that the planner costs plans.
3. **Hash join** -- matters once tables are big enough for O(n*m) to hurt.
4. **Calibrate the cost model** on real hardware, alongside the concurrency benchmark.
