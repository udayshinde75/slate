# Changelog

## 1.2.1

**Upgrade from any earlier version.** This fixes two serious bugs, one of which could leave a database
that does not open. SQL and the file format are unchanged since 1.1.0, so 1.1.0 and 1.2.0 can still
open files from 1.2.1. Slate 1.0 cannot: see the note under 1.1.0 before upgrading from it.

### Fixed

- **A `ROLLBACK` could fail, and the database could then not be opened again**, with the error
  `no room to redo a payload`. It took a transaction that deleted or shortened rows on a full page,
  put many small rows in their place, and was then rolled back or cut short by a crash. Every earlier
  version has this. Nothing is lost: keep the database file and the `.wal` file next to it, and this
  version opens them.
- **All connections could stop for good** when one planned a query on a table that another was changing.
  It took a row that had grown, moved to another page and later moved back. This was seen on macOS, and
  depends on how the system hands out locks. Versions 1.1.0 and 1.2.0 have this.

## 1.2.0

**Upgrade if you use 1.1.0 or 1.0.** Both can lose data or refuse to open a database:

- **Committed changes could be lost**, and queries give wrong answers, when several connections used a
  database larger than its cache (128 MiB unless you set `buffer_pool_bytes`). 1.2.0 stops this, but
  cannot bring back what an earlier version lost. One connection at a time, as in `slate-cli`, was
  not affected.
- **A database could not be opened again after a crash or a kill**, with an error such as
  `leaf is full` or `cannot extend the slot directory`. Nothing is lost in this case: keep the
  database file and the `.wal` file next to it, and 1.2.0 opens them.

Reading is also faster, above all from several connections at once. SQL and the file format are
unchanged, so 1.1.0 can still open files from 1.2.0.

### Fixed

- **Lost changes with several connections.** To make room in the cache, a thread writes out a changed
  page, and others go on meanwhile. If one of them brought in the page the first was after, that page
  was in memory twice, and changes to one of the copies were forgotten.
- **Databases that did not open after a crash**, for two reasons. Recovery did not gather the free
  space of a full page before adding a row to it, as the original insert had. And it stopped at an
  index page that had been freed and used again since the last time the log was emptied.
- Threads sharing one `BPlusTree` object could miss a key, or lose an insert, while another thread
  merged pages. SQL was never affected: a statement that changes a table locks all of it.

### Changed

Statements per second, on an Apple M2 with 4 fast cores and 4 slow ones:

| Connections | 1 | 2 | 4 | 8 |
|---|---|---|---|---|
| `SELECT` by key, 1.1.0 | 152,000 | 156,000 | 150,000 | 160,000 |
| `SELECT` by key, 1.2.0 | 311,000 | 343,000 | 516,000 | 647,000 |
| Scan of 20,000 rows, 1.1.0 | 283 | 413 | 505 | 375 |
| Scan of 20,000 rows, 1.2.0 | 574 | 1,125 | 1,947 | 2,327 |

- **Reading no longer writes to the log.** Every `SELECT` used to add two records, 132 bytes, and wake
  the thread that writes them to disk.
- **Statements that only read a table no longer queue up to lock it**, and finding a table, view or
  index takes no lock of its own.
- **Index lookups no longer get slower with more threads.** Eight threads used to manage 0.4 times
  what one did, and now manage 3.5 times.
- **A scan fetches each page once** instead of once for every row, and reuses the memory of rows it has
  finished with.

Changing rows is about as fast as before: writers to one table still take turns.

## 1.1.0

**Database files are upgraded the first time this version opens them.** The file format is now
version 3, and Slate 1.0 cannot open a file after that. Keep a copy of any file 1.0 still has to read.

### Added

- `DECIMAL(p, s)`, exact, with up to 38 digits. A number written with a point is one, so `0.1 + 0.2`
  is `0.3`.
- `CHECK` and foreign keys, with every `ON DELETE` and `ON UPDATE` action, declared with the table or
  added and dropped with `ALTER TABLE`.
- Views, which can be read but not written to.
- Window functions: ranking, `LAG` and `LEAD`, `FIRST_VALUE`, `LAST_VALUE` and `NTH_VALUE`, and the
  aggregates, with `ROWS` frames.
- `slate-cli --version`.
- Another CMake project can use Slate with `add_subdirectory` and `slate::slate`. It no longer has to
  set C++20 itself, and does not build the tests.
- The MIT licence.

### Fixed

- A number too large to read ended the process instead of being refused.
- A cleanly closed database that was copied without its log could not be opened again after a crash
  during its first open.
- `DEFAULT 5 NOT NULL` did not parse.
- `slate-cli --help` created a database of that name.

## 1.0.0

Never tagged; it is commit `bf0e8f9`. It added `ALTER TABLE`, `PRIMARY KEY`, `UNIQUE`, `DEFAULT`,
`UNION`, `INTERSECT`, `EXCEPT`, `WITH`, correlated subqueries, `CAST` and scalar functions, and made
several connections at once safe. The file format became version 2; older files must be recreated.

### Fixed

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
