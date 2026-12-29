# What works, what does not

Current as of 2026-12-29. The first half describes Slate as it is now; the second is a history of how
it got here, in which older sections describe limits that no longer exist.

## Supported

- **Tables**: `CREATE TABLE` with `PRIMARY KEY`, `UNIQUE`, `NOT NULL`, `DEFAULT`, `CHECK` and foreign
  keys; `DROP TABLE`; `ALTER TABLE` to add, drop and rename columns, rename the table, or add and
  drop a `CHECK` or foreign key; `IF [NOT] EXISTS`.
- **Foreign keys** with every `ON DELETE` and `ON UPDATE` action. They are judged at the end of the
  statement, so its rows may refer to each other in any order (`RESTRICT` does not wait).
- **`DECIMAL(p, s)`**, exact, with up to 38 digits. A number written with a point is one: `0.1 + 0.2`
  is `0.3`. A number that needs more places than its column has is rounded to fit, half away from
  zero; one too large for it is refused.
- **Views**: `CREATE VIEW`, `DROP VIEW`. They can be read, not written to. What a view uses cannot be
  dropped or renamed while the view exists.
- **Indexes**: `CREATE [UNIQUE] INDEX` on one or several columns, `DROP INDEX`.
- **Changes**: `INSERT` (several rows, or from a query), `UPDATE`, `DELETE`.
- **Queries**: `WHERE`, `GROUP BY`, `HAVING`, `ORDER BY`, `LIMIT`/`OFFSET`, `DISTINCT`, `CASE`,
  `BETWEEN`, `LIKE`; `INNER`, `LEFT`, `RIGHT`, `FULL` and `CROSS JOIN`; `UNION [ALL]`, `INTERSECT`,
  `EXCEPT`; `WITH`; subqueries in `FROM` and anywhere an expression goes, correlated or not.
- **Functions**: `COUNT`, `SUM`, `AVG`, `MIN`, `MAX`; `CAST`, `UPPER`, `LOWER`, `LENGTH`, `SUBSTR`,
  `TRIM`, `REPLACE`, `ABS`, `ROUND`, `FLOOR`, `CEIL`, `COALESCE`, `NULLIF`, `YEAR`, `MONTH`, `DAY`.
- **Window functions**: `ROW_NUMBER`, `RANK`, `DENSE_RANK`, `PERCENT_RANK`, `CUME_DIST`, `NTILE`,
  `LAG`, `LEAD`, `FIRST_VALUE`, `LAST_VALUE`, `NTH_VALUE` and the aggregates, `OVER (PARTITION BY ...
  ORDER BY ... ROWS ...)`.
- **Transactions**: `BEGIN`, `COMMIT`, `ROLLBACK`, covering table and index definitions too. A
  statement that fails undoes only itself. Transactions are serializable.
- **Several connections** in one process. A second process is refused while the file is open. Tables are locked as a whole: readers share, a writer waits
  for everyone else using that table. A deadlock rolls one transaction back; a wait ends after 30
  seconds.
- **Crashes**: whatever `COMMIT` returned for is there after reopening, and nothing unfinished is.
- **EXPLAIN** shows a plan without running it.

## How it is checked

- The test suite in debug, ASan+UBSan, GCC with warnings as errors, and GCC release builds; the
  concurrent tests under TSan.
- Random queries, window functions and changes, with constraints, cascading foreign keys, rollbacks and
  reopening, run in both Slate and SQLite and compared. These found most of the wrong answers listed
  under "Before 1.0" below. `DECIMAL` arithmetic is compared with Python's.
- The log of a killed process, cut at many points and recovered each time, with every index compared
  to its table.

The scripts for the last two are in `scripts/checks/`.

## Not supported

Each of these is refused with an error:

Triggers, `SAVEPOINT`, `JOIN ... USING`, `NATURAL JOIN`, `NULLS FIRST/LAST`, `WITH RECURSIVE`,
`INTERSECT ALL`, `EXCEPT ALL`, `ON CONFLICT`, `RETURNING`, `CREATE TABLE ... AS`, `CURRENT_DATE`,
`EXPLAIN ANALYZE`; constraints checked only at `COMMIT` (`DEFERRABLE`); changing a view's tables
through it; in window functions, `RANGE` with a number, `GROUPS`, `DISTINCT`, `FILTER` and named
windows.

## Known limits

- **More threads are not faster.** Writers to one table take turns. The B+ tree alone, measured with
  `btree_concurrency_bench`, is slower with 8 threads than with 1; why is not yet known.
- **A crash can waste space.** Pages that were free, or being freed, are forgotten rather than reused.
  No data is affected.
- **The log is emptied only when no transaction is open** and it has passed 64 MB. If transactions
  overlap without a break, it keeps growing.
- **After a failed disk write the database stops** and has to be reopened, which recovers it.
- **`ALTER TABLE` that adds or drops a column copies the table**, so it takes time and space in
  proportion.
- **A foreign key without an index on the columns that refer** makes each delete from the table it
  refers to read the whole referring table. `CREATE INDEX` on those columns avoids that.
- **Window functions, like sorting, hold all their rows in memory.**
- **The file format is version 3.** Files from version 1.0 (format 2) are upgraded when they are
  opened, after which 1.0 can no longer open them. Older files are refused.
- **The cost model's constants are estimates**, not measurements. They affect speed, not answers.

## Before 1.0: what was wrong (fixed 2026-12-28)

Silent wrong answers or lost data, each with a test now:

- **A join checked only the equal keys of its `ON` condition.** `ON a.x = b.y AND a.z > 5` ignored the
  second half, and outer joins padded the wrong rows.
- **Closing the database with a transaction open kept its changes**, as if it had committed.
- **A crash in the middle of an index split or merge could damage the index.** The whole change is now
  one log record.
- **Two programs could open the same file**, each overwriting what the other wrote.
- **Two connections could overwrite each other's changes.** Nothing took table locks.
- **`EXPLAIN` of a change carried it out.** Numbers out of range were stored as different ones.
- **A grouped subquery inside a grouped query mixed up the two sets of groups**, and a subquery used as
  a value took the first of several rows instead of refusing.
- **`DROP TABLE` left its indexes behind**, and table definitions did not roll back.
- **The log grew forever.** Deeply nested statements could overflow the stack.

# History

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
