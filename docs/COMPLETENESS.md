# What works, what does not

As of version 1.2.0. What changed between versions is in [CHANGELOG.md](../CHANGELOG.md).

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
- **Several connections** in one process. A second process is refused while the file is open. Tables
  are locked as a whole: readers share, a writer waits for everyone else using that table. A deadlock
  rolls one transaction back; a wait ends after 30 seconds.
- **Crashes**: whatever `COMMIT` returned for is there after reopening, and nothing unfinished is.
- **EXPLAIN** shows a plan without running it.

## How it is checked

- The test suite in debug, ASan+UBSan, GCC with warnings as errors, and GCC release builds; the
  concurrent tests under TSan.
- Random queries, window functions and changes, with constraints, cascading foreign keys, rollbacks and
  reopening, run in both Slate and SQLite and compared. These found most of the wrong answers listed
  under 1.0.0 in the changelog. `DECIMAL` arithmetic is compared with Python's.
- The log of a killed process, cut at many points and recovered each time, with every index compared
  to its table.
- The same databases used and killed again and again, sometimes while they recover, and compared each
  time with what had been committed.
- Thirteen connections with a cache that is too small, killed at random moments, and every row, index
  and balance compared with what each connection had committed
  (`tests/stress/crash_connections_test.cpp`).
- Every order in which the steps of taking and giving up a shared table lock, and of reading a page
  without locking it, can happen, tried on models of that code.

The other checks from SQLite on are in `scripts/checks/`.

## Not supported

Each of these is refused with an error:

Triggers, `SAVEPOINT`, `JOIN ... USING`, `NATURAL JOIN`, `NULLS FIRST/LAST`, `WITH RECURSIVE`,
`INTERSECT ALL`, `EXCEPT ALL`, `ON CONFLICT`, `RETURNING`, `CREATE TABLE ... AS`, `CURRENT_DATE`,
`EXPLAIN ANALYZE`; constraints checked only at `COMMIT` (`DEFERRABLE`); changing a view's tables
through it; in window functions, `RANGE` with a number, `GROUPS`, `DISTINCT`, `FILTER` and named
windows.

## Known limits

- **More threads help reading, not writing.** Writers to one table take turns. Reading by key, 4
  threads manage about 1.7 times what one does and 8 about 2.1 times; scanning a table, 3.4 and 4
  times (Apple M2, which has 4 fast cores and 4 slow ones).
- **Creating, changing or dropping a table, index or view waits for every open transaction to end**,
  and they for it, even if they use other tables.
- **`ON DELETE RESTRICT` allows one `DELETE` to remove a row together with the rows that refer to it**,
  in a table that refers to itself. SQLite refuses that. No reference is left broken.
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
