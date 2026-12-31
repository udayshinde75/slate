# 20. Weaknesses and future improvements

An independent review of Slate 1.2.1 (commit `5093f42`). Nothing in the source was changed for it. Every finding has a number, **R-n**, which the rest of the book uses.

**How to read the labels**

| Label | Meaning |
|---|---|
| **Confirmed** | Shown by running the program, on scratch copies. "Reproduce" says how |
| **From reading** | Follows from the code; not triggered |
| **Risk** | Correct today; would go wrong after a plausible change or in an unusual setting |

| Severity | Meaning |
|---|---|
| Critical | Destroys data, or makes a database unusable, in ordinary use |
| High | Wrong answers, a crash, or data that cannot be opened, in less ordinary use |
| Medium | Refuses valid work, or costs much more time or space than it should |
| Low | Small, or in a path nobody uses |

## 20.1 Where to start

If you repair five things, take these, in this order. Each is small.

| | Finding | Size of the repair |
|---|---|---|
| 1 | **R-31** A failed open overwrites 8 KiB of the file | One line: start with `closed_ = true` |
| 2 | **R-1** Inserting and deleting on an indexed table ends the program | Compact a leaf before splitting it |
| 3 | **R-35** Two aggregates are taken for one | Compare trees instead of printed text |
| 4 | **R-2** Descending scans lose rows | Step back over empty leaves |
| 5 | **R-36** `BETWEEN` swallows a comparison | Two numbers |

Then the two that need design: **R-5** (torn pages) and **R-21** (ranges never use an index).

All 677 tests pass, with these defects present. Section 20.7 asks why.

## 20.2 Confirmed bugs

### R-31 A failed open overwrites part of the file

**Critical. Confirmed.** `DiskManager::Open`, `~DiskManager` (disk_manager.cpp:26), `DiskManager::Close` (disk_manager.cpp:374).

**What happens.** You open a file that is not a Slate database: a typing mistake, a photo, a database from a later version. Slate correctly answers with an error. But the object was already created, with `closed_ == false`. Its destructor calls `Close`, and `Close` writes a header, with default values, to the page *not* used last: bytes 8,192 to 16,383.

**Why it matters.** The program reports "not a database", and has just destroyed part of the file. Nobody will connect the two.

**Reproduce.** On a copy:

```bash
cp some-text-file.txt /tmp/copy.txt && shasum /tmp/copy.txt
build/release/tools/slate-cli /tmp/copy.txt < /dev/null
shasum /tmp/copy.txt
```

**Improvement.** Begin with `closed_ = true`; set it to `false` as the last step of a successful open. Add a test that compares the bytes.

**Trade-off.** None.

**Lesson.** A destructor must cope with an object that was never completely built. In C++ a constructor that *throws* avoids this, since the destructor does not run. A factory that returns `Result` gives that protection up and must replace it.

### R-1 Inserting and deleting on an indexed table ends the program

**Critical. Confirmed.** `LeafPage::RemoveAt` (b_plus_tree_page.cpp:123), `FeasibleSplit` (b_plus_tree.cpp:37).

**What happens.** Removing an entry from a leaf removes its slot, 10 bytes, and leaves the key's bytes behind. Nothing ever collects them. A leaf in which entries come and go fills with dead bytes, until it is "full" with a single live entry. An insert then wants to split it, and a split needs at least two entries. `SLATE_CHECK(n >= 2)` ends the program.

**Why it matters.** This is the pattern of a job queue: insert, work, delete. After opening the database again, *each* further insert ends the program, so the table is stuck. And `SLATE_CHECK` takes down the whole process that embeds Slate.

**Reproduce.** On a new database, repeat 2,000 times:

```sql
CREATE TABLE q (id INTEGER PRIMARY KEY, n INTEGER);
INSERT INTO q VALUES (1, 0);
DELETE FROM q WHERE id = 1;
```

It ended after 1,627 rounds, with a 45-byte text key after about 170.

**Improvement.** In `Insert`, if the entry does not fit but the *live* bytes would, rebuild the leaf with `ExtractAll` and `LoadAll` instead of splitting; both exist. Count only live bytes in `UsedBytes`.

**Trade-off.** Rebuilding is not covered by the `INDEX-INSERT` log record, which redo replays on the page as it finds it. Redo must therefore also compact when an entry does not fit, exactly the lesson of commit `f2fb2a2` for heap pages. Or log the rebuilt page as an image: simpler, 8 KiB each time.

### R-35 Two different expressions are taken for the same

**High: silently wrong answers. Confirmed.** binder.cpp:739, binder_window.cpp:141, ast_printer.cpp:188.

**What happens.** If a query contains `SUM(x)` twice, it should be computed once. To recognise that, the binder prints both and compares the text. The printer writes `<expr>` for every subquery, and `4` for both `4` and `4e0`.

With t(id, n) = (1, 10), (2, 20), (3, 30):

| Query | Slate | Right |
|---|---|---|
| `SELECT SUM(n + (SELECT 1)), SUM(n + (SELECT 100)) FROM t` | 63, 63 | 63, 360 |
| `SELECT SUM(n / 4), SUM(n / 4e0) FROM t` | 14, 14 | 14, 15 |
| the first, with `OVER (ORDER BY id)` | second column repeats the first | |
| `… HAVING SUM(n + (SELECT 100)) > 200 AND SUM(n + (SELECT 1)) > 200` | one row | none |

`EXPLAIN` shows it: `agg#0` appears twice. Grouping keys have the same weakness (binder.cpp:1832): `SELECT n/4 … GROUP BY n/4e0` is accepted.

**Improvement.** A function that compares two trees, kind by kind, with a `switch` that has no `default`, so that the compiler reports a forgotten kind. Two subqueries should count as different unless compared in full; computing something twice is harmless.

**Trade-off.** Some 80 lines that must grow with the tree.

### R-2 A descending index scan loses rows

**High: silently wrong answers. Confirmed.** b_plus_tree_page.cpp:68 (`UsedBytes`), b_plus_tree.cpp:755 (`Last`), b_plus_tree.cpp:789 (`SeekLast`).

**What happens.** From the same root as R-1: since dead bytes count as used, a leaf that has become empty is not "underfull" and is not merged. An empty leaf remains in the chain. Walking forwards passes over it. `Last` and `SeekLast` look at one leaf, find nothing, and say "end".

**Reproduce.** 1,000 rows with an indexed text of 45 bytes; delete the 150 greatest; `SELECT k FROM t ORDER BY k DESC LIMIT 1` returns nothing. The trace in [chapter 8](08_indexing_and_bplus_trees.md) shows the empty leaf arise.

`Validate` accepts it (b_plus_tree.cpp:1078), so no test could notice.

**Improvement.** In both functions, go on to the previous leaf while the current one is empty. Repair `UsedBytes` (R-1), and let `Validate` reject empty leaves other than the root.

**Also:** `Last` walks the *whole* chain from the first leaf, O(n), instead of going down on the right.

### R-3 A very wide table writes outside its buffer

**High. Confirmed with the address sanitizer.** `Schema::Create` (schema.cpp:60), `Tuple::Build` (tuple.cpp:147).

**What happens.** Column offsets are added up in 16 bits. 4,096 columns of `DECIMAL(5,2)` need 65,536 bytes, which becomes 0. The row's buffer is then far too small, and writing into it damages the heap.

**Why it matters.** SQL text alone can corrupt memory of the process. Where text comes from others, that is a security hole.

**Improvement.** Add up in `size_t` and refuse a schema whose fixed part does not fit in a page: such a row could never be stored.

### R-4 A long statement overflows the stack

**High. Confirmed.** `Parser::ParseExplain` (parser.cpp:793), `Parser::ParseFromClause` (parser.cpp:254).

`EXPLAIN` repeated 200,000 times, or 50,000 tables joined with commas, ends the process with a segmentation fault. Expressions are protected by `Nesting` and a limit on chains; these two paths are not.

**Improvement.** `Nesting` in `ParseExplain`; the limit on chains in the `FROM` clause.

### R-5 Half a page makes the database unopenable

**High. Confirmed.** `RecoveryManager::Redo` (recovery_manager.cpp:174), `BufferPoolShard::FetchPage`.

**What happens.** A page has 8 KiB; many drives and file systems guarantee only 4 KiB to arrive whole. After a power failure a page can be half new and half old. The checksum shows it. But recovery *reads* the page to compare its LSN, gets an error, and gives up: "cannot open: Corruption: checksum mismatch on page 33". The log is complete, and an undamaged copy of the same database recovers.

**Why the log cannot always help.** It holds *changes*, not the page. To repair page 33 one needs a whole older version. If the log covers the page since its creation, it could be rebuilt from nothing. If the page is older than the log, it cannot.

**Reproduce.** Kill Slate after inserting; overwrite the second half of a heap page with zeros in a copy; open it.

**Improvement.**

| | Cost | Used by |
|---|---|---|
| **Full-page images:** the first change to a page after the log was emptied logs the whole page | Log grows considerably | PostgreSQL |
| **Double write:** write pages to a separate area, sync, then to their place | Twice the writes | InnoDB |
| Rely on drives that write 8 KiB atomically, or on a copy-on-write file system | Nothing, and nothing guaranteed | |

I recommend the first: `BTREE-SMO` records already carry images, and redo already applies them. A test documents the gap (`TornWritesAreAlwaysDetectedNeverSilent`) and asks to be tightened "when redo lands". Redo landed; it was not.

### R-36 `BETWEEN` swallows a comparison behind it

**Medium: wrong answers in rare expressions. Confirmed.** parse_expression.cpp:456.

`n BETWEEN 5 AND 15 = TRUE` is read as `n BETWEEN 5 AND (15 = TRUE)`. Then `INTEGER` is compared with `BOOLEAN`, which the binder allows, and no row is found. Likewise `… IS NOT NULL`.

**Improvement.** Read both bounds with a binding power of `kBpCompare + 1`. And refuse to compare numbers with booleans.

### R-14 `CASE` with a date and a text never matches

**Medium: wrong answers. Confirmed.** binder.cpp:1067.

`CASE d WHEN '2026-01-01' THEN …` compares a date with a text without converting, which is never true. `d = '2026-01-01'` elsewhere converts the text. **Improvement.** Pass operand and `WHEN` through the function that `=` uses.

### R-6 The deadlock detector does not see everyone who blocks

**Medium. Confirmed.** `LockManager::BuildWaitsForGraph` (lock_manager.cpp:268).

Requests wait for those who *hold* an incompatible lock, and also for *earlier waiters* in the queue. The detector knows only the first kind of edge. A circle through the second stands until the timeout, 30 s with the default options.

**Improvement.** Add an edge to each earlier incompatible waiter: the same condition that `CanGrant` tests.

### R-15 Window functions and aggregates are not found inside some expressions

**Medium: valid SQL is refused. Confirmed.** `Binder::Contains` (binder.cpp:469). `-ROW_NUMBER() OVER (…)`, `CAST(ROW_NUMBER() OVER (…) AS …)`, `COUNT(*) IN (SELECT …)`. The function forgets what it is looking for when it descends through three kinds of node.

### R-7 A row that is too large costs a page each time

**Medium. Confirmed.** `TableHeap::InsertTuple` (table_heap.cpp:130). A row for which even an empty page is too small is refused only *after* a page was allocated and linked. 500 failures: 508 pages. **Improvement.** Check the size first.

### R-19 Small things in the parser

**Low. Confirmed.** `EXPLAIN analyze` in lower case is not recognised as `ANALYZE` (parser.cpp:796); a comment `/*` that never ends is accepted (lexer.cpp:163) and silently hides the rest.

### R-11 An empty file cannot be opened

**Low. Confirmed.** A file of zero bytes, as `mktemp` or a crash directly after creating leaves it, is "corrupt". SQLite treats it as a new database.

### R-34 A transaction cannot read a row it has written

**Low, in a path SQL does not use. Confirmed.** `TxnLockAdapter` (txn_lock_adapter.cpp:5). After `IX` and `X`, reading asks for `IS` and `S`, and the lock manager refuses to "downgrade". `Connection::LockTable` has the missing check. Must be repaired before anyone enables row locks.

### R-13 A failed attempt to upgrade a row lock loses the lock

**Low, unused path. From reading.** `LockManager::TryLockRow` (lock_manager.cpp:178) removes the old lock before trying the new one, and does not put it back.

### R-20 Reserving space on macOS reserves nothing useful

**Low. From reading and measuring.** `FileHandle::Preallocate` passes the total size where the system expects the *additional* size. The file grows correctly all the same.

## 20.3 Performance

### R-21 A range never uses an index

**High. Confirmed.** `CostModel::kRangeSelectivity` (cost_model.h:78) and `Binder::TryIndexScan`.

`SELECT s FROM t WHERE id BETWEEN 5 AND 6`, 600,000 rows, primary key on `id`: a scan of the whole table. Without statistics the model assumes that a range selects a fixed share of the table, 10% with two bounds and 30% with one; by that estimate a scan is always cheaper, *whatever the size*. The estimates are consistent, the assumption is not.

The tests do not show it, since they use `BindForcingIndexes`.

The project half knew: ADR-0006 says that "the planner rarely picks an index" for a range and calls the constant "a guess standing in for a histogram". The arithmetic says *never*: the estimate of touched pages is the smaller of 10% of the rows and all pages, and with 50 rows assumed per page 10% of the rows is always more than all pages.

**Improvement**, from small to large: (1) for `BETWEEN` with two constants on an integer key, use their distance as an upper limit; (2) look up smallest and largest key, two descents, and interpolate; (3) histograms, as the design intended.

### R-39 Tables joined with a comma are multiplied

**High for those who write so. Confirmed.** `Binder::BindFrom`, `Binder::BindPlainSelect`.

`FROM c, o WHERE c.id = o.customer` becomes a cross product with a filter above it. Join keys are looked for only in `ON`. With 2,000 and 6,000 rows: 2.31 s, against 0.13 s for the same query with `JOIN … ON`. The difference grows with the product of the sizes.

**Improvement.** Before building the join, take equalities between the two sides out of `WHERE`. Only for inner joins and products; the condition may stay in the filter, which costs little.

### R-17 An index scan collects everything first

**Medium. Confirmed.** `IndexScanExecutor` (executor.cpp:235). `ORDER BY id LIMIT 1` on 600,000 rows takes about 26 ms instead of microseconds, since all RIDs are collected before the first row. A comment promises that it "reads ten rows" (binder.cpp:2086).

**Why it was done:** the iterator would otherwise hold a page latch while the table is read. Since iterators now copy, that reason may be gone. **Improvement.** Collect in portions of, say, 256.

### R-16 Nested scalar subqueries take exponential time to plan

**Medium. Confirmed.** `id = (SELECT … WHERE id = (SELECT …))`: each level is bound twice (binder.cpp:1559 and binder.cpp:1767). Depth 18: 0.45 s, 20: 1.7 s, 22: 6.3 s. **Improvement.** Bind once, and use the result twice.

### R-32 Space given free by `DELETE` is not used again in the same session

**Medium. Confirmed.** `TableHeap::InsertTuple` (table_heap.cpp:161). The hint where to insert only moves forwards. Filling and emptying a table grew it from 8 to 80 to 298 pages. After opening again, the space is found, by R-8.

### R-8 The first insert after opening walks the whole table

**Medium. Confirmed.** `TableHeap::InsertTuple` (table_heap.cpp:92). The hint is not stored. The first insert visits every page, and marks each as changed: 5,883 reads and 5,885 writes for one row.

**Improvement for both:** a *free space map*, a page or more that notes roughly how much is free where.

### R-10 Dropping a table syncs once per page

**Medium. Confirmed.** `DiskManager::DeallocatePage`. 596 pages: 2.05 s. **Improvement.** Link all pages first, then one sync, then the header.

### R-37 A new page goes to the file three times

**Low. Confirmed.** Extending the file writes each page, `AllocatePage` writes it again, and `AdoptNewPage` (buffer_pool_manager.cpp:242) reads it back. For 2 million rows: 18,852 needless reads. **Improvement.** Lay out the new page directly in the frame.

### R-18 A filter keeps every text it has made

**Low. Confirmed.** `FilterExecutor::strings_` is never emptied: 78 MB instead of 35 MB for a scan of 600,000 rows.

### Smaller observations

Not worth a number, but worth knowing. All from reading the source, unless marked *run*.

| Where | What | Consequence |
|---|---|---|
| `RecoveryManager::Undo` | Skips a log record that cannot be found; rolling back at run time reports it | Recovery could finish incompletely and say nothing |
| `CostModel::Gather` | Looks at the scan's status inside the loop only | A failed scan gives a wrong row count, without an error |
| `FileHandle::Sync` on macOS | Falls back to plain `fsync` if the file system knows no `F_FULLFSYNC` | Weaker durability, unannounced |
| `SyncDirectory` on macOS | Plain `fsync` | A new file's name may be lost on power failure |
| New files | Mode 0644 | Every user of the computer can read the database |
| Log header | The version is not checked | A future format would be read as damage |
| `TrimLog` | Runs inside some user's `COMMIT` | That one commit is slow |
| Rollback | Reads the log from the file, which costs a sync | Many small rollbacks are slow |
| `BPlusTree::Last` | Walks all leaves from the left | `ORDER BY k DESC LIMIT 1` grows with the table |
| `BufferPoolShard::UnpinPage` | Ignores one unpin too many | A programming mistake stays hidden |
| Hit rate | Unpinned reads are not counted | The figure is too low |
| Lock queues | Never removed, about 4 KiB per table | Grows with tables created and dropped |
| Hash join | `std::map`; always stores the right side | Slower than necessary, memory by the order written |
| Message for a text that is too long | `ääää` into `VARCHAR(3)`: "value of length 8"; the limit counts characters, the message bytes (*run*) | Confusing with non-ASCII text |
| `/*` without end | Accepted silently to the end of the input | A typing mistake hides statements |
| `explain analyze` | Recognised only in capitals | Odd message |
| `LIMIT ?` | Not possible | Paging needs a new text each time |
| `WITH` entries | Run once for each use | Slow when used twice |
| `slate-cli` | Exit code 0 although statements failed (*run*) | Scripts cannot notice |
| `slate-dump --page abc` | Ends with an uncaught exception (*run*) | |

## 20.4 Potential risks

### R-23 Damage near the end of the log is taken for a torn end

**From reading.** `LogManager::TrimTornTail` (log_manager.cpp:113). A bad sector in the last MiB of the log looks like the usual half-written end. It is cut off, together with *committed* transactions behind it, and nobody is told. **Improvement.** Search beyond the damage for a valid record with a matching LSN; if there is one, it is no torn end.

### R-24 A record's LSN is not compared with its place

**From reading.** `LogRecord::Decode`. The log is also not tied to its database: a log from another one would be accepted. **Improvement.** Store the database's uuid in the log's header; it exists.

### R-22 Recovery holds the log in memory

**From reading.** `LogManager::ReadFrom`, called three times. The log is emptied only when no transaction is open. Under constant load that never happens; it can grow to any size, and after a crash may not fit in memory. **Improvement.** An iterator; and a real checkpoint, for which record types and analysis are prepared.

### R-33 Writing a page beside someone who changes it

**From reading.** `BufferPoolShard::FlushFrameLocked` relies on the pin alone. Harmless today, since pages are flushed only without open transactions. A checkpoint beside running transactions would hit it at once.

### R-38 An exception leaves a transaction open

**From reading.** `Connection::ExecuteLocked` (database.cpp). If `new` throws in autocommit, the transaction stays open with its locks. The project's own design says that the API catches everything ([01-architecture.md](../design/01-architecture.md), section 8, rule 3); it does not. **Improvement.** `try` around the call, roll back, return a `Status`.

### R-9 A moved arena invites misuse

**From reading.** `Arena`'s default move leaves the old object with a pointer into memory it no longer owns.

### R-12 Numbers depend on the program's language settings

**From reading.** `std::strtod` uses the locale. In a program that sets a German one, `1.5` would be read as `1`. **Improvement.** `std::from_chars`.

### R-30 `noexcept` functions that allocate memory

**From reading.** For example `VerifyPage`. With memory exhausted, the program ends instead of reporting.

## 20.5 Maintenance

### R-25 Comments that are no longer true

They speak of phases to come that are finished, of "one of three steps", of a decoder that is missing and is not. Among others: recovery_manager.h:14, lock_manager.h:182, disk_manager.h:57, buffer_pool_manager.h:158, `transaction.h`, `b_plus_tree.h`, `key_codec.h`, `tuple.h`, `page_guard.h`, `src/CMakeLists.txt`. For a reader, a wrong comment is worse than none.

### R-26 Code that nobody uses

`Status::WithContext`, `Arena::Reset`, `CostModel::Sort`, `SetReadAhead`, `Binder::IsGroupingKey`, `kSerializationFailure`, and more; the reference says so at each. Some was made ready for features that did not come.

### R-28 Layers are a convention

Every internal header can be included from everywhere, since `src/` is a public include directory. The design planned a script that checks this; it was not written. **Improvement.** 30 lines of Python in CI.

## 20.6 Limits by design

These are decisions, not mistakes. [Chapter 19](19_architecture_and_design_decisions.md) discusses them.

### R-27 Deleted rows leave their slot for ever

There is no `VACUUM`. A slot of a deleted row, 4 bytes, stays, because an index entry of an unfinished transaction may still refer to it.

### R-29 LRU-K differs from the published algorithm

Accesses by scans do not count at all; the history of a page is lost with its frame, where the paper keeps it for a while; time is a counter. The measurements show it works.

**Whole tables are locked.** One writer per table; readers wait for it. **No MVCC.** **No server, no users, no rights.** **Joins are run in the order written.** **Recovery time and log size are not bounded** while transactions overlap.

## 20.7 Why did the tests not find these?

The most instructive question of this chapter.

| Finding | Why not |
|---|---|
| R-31 | Tests check that opening *fails*, not what happened to the file |
| R-1 | Random tests spread keys widely; no leaf saw 1,600 cycles. *Repeating the same* is also a pattern |
| R-2 | The checker, `Validate`, had the same idea of "correct" as the code |
| R-35 | The comparison with SQLite could find it, but its generator almost never makes two aggregates that differ only there |
| R-36 | A test's name says "BETWEEN does not swallow the following AND". The author thought of one trap and tested that one |
| R-21 | The tests used a special entrance to force an index |
| R-5 | It was known, and written down in a test's comment. Comments do not fail |
| R-3, R-4 | Nobody tried extremes of *size* |

**Four rules** follow. Check side effects of failures. Let the checker know less, or something else, than the code. Vary the shape of random tests, not just the values. Turn known gaps into *failing* or disabled tests, not comments.

## 20.8 Personal preferences

Matters of taste, with no claim to be right.

- `binder.cpp` has 2,604 lines, and most of them are one class. I would separate names, types, grouping and access paths.
- Error texts sometimes decide the flow (binder.cpp:322). A code of its own would be safer.
- `HashJoin` uses `std::map`. The name promises something else.
- Comments tell the history of mistakes. I find that valuable; others would move it to the commit messages.

## 20.9 A plan

| Step | Content | Why now |
|---|---|---|
| 1 | R-31, R-1, R-2, R-35, R-36, R-3, R-4, R-14 | Data and answers. Days |
| 2 | R-5: page images in the log | The last gap in durability |
| 3 | R-21, R-39, R-17: ranges through indexes, comma joins | The largest speed-up for users |
| 4 | R-32, R-8, R-10: free space map | Tables stop growing |
| 5 | A checkpoint beside transactions (R-22, R-33) | Bounded recovery |
| 6 | Row locks (R-34, R-13, R-6 first), or MVCC | Several writers per table |

MVCC is the larger step, and the better goal: readers would no longer wait for writers. The row format has 24 bytes reserved for it since phase 3.
