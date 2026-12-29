# Changelog

## Unreleased

### Changed

- **Reading no longer writes to the log.** Every `SELECT` used to add two records, 132 bytes, and wake
  the thread that writes them to disk.
- **Reading by key is faster**: about 2.1 times on one connection and 3.8 times on four (Apple M2).
  Statements that only read a table no longer queue up to lock it.
- **Index lookups no longer get slower with more threads.** Eight threads used to manage 0.4 times
  what one did, and now manage 3.5 times. Reading many rows on eight connections is about twice as
  fast.
- **Finding a table, view or index takes no lock of its own.** Every statement locks the whole catalog
  first anyway. Reading by key on eight connections is about 1.4 times as fast for it.
- **Reading a whole table is about twice as fast.** A scan fetches each page once instead of once for
  every row, and reuses the memory of rows it has finished with. Scans on several connections no longer
  hold each other up at every row.

### Fixed

- Threads sharing one `BPlusTree` object could miss a key, or lose an insert, while another thread
  merged pages. SQL was never affected: a statement that changes a table locks all of it.

The file format is unchanged.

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
