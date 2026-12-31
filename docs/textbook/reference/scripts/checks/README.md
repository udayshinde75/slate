# `scripts/checks/`

Eleven Python programs that check Slate from outside. None runs in CI; a person starts them. [Chapter 15](../../../15_testing_and_correctness.md) puts them in context.

**Common to all:** the first lines say how to call them. The working directory must not exist and is kept for inspection. Random numbers come from a seed, so a failure can be repeated.

## Against another implementation

*Differential testing*: the same random statements in Slate and in SQLite or Python; every difference is a mistake in one of them. It needs nobody to work out the right answer.

### `compare_queries.py`

Queries: joins of every kind, subqueries, grouping, set operations, `WITH`, on three small tables with many `NULL`s and duplicates. Compares the rows as multisets, and the first column's order.

Where the two differ on purpose, the program avoids it: SQLite gives `INTERSECT` no precedence, so mixed ones are skipped. **Limits:** statements refused by Slate are counted and listed, *not* reported as wrong. No two aggregates in a query that differ only in a subquery are likely to occur, nor `BETWEEN` with a comparison behind it, nor a `DECIMAL`. That is why R-35 and R-36 were not found.

### `compare_writes.py`

`INSERT`, `UPDATE`, `DELETE`, `ALTER TABLE`, transactions, closing and opening. After a difference, `shrink` repeats the run and names the first statement after which the two disagree. `UPDATE`s that move unique keys are skipped if SQLite refuses them, since it checks row by row, against the standard.

### `compare_foreign_keys.py`

Three tables with random foreign keys and all five actions, on `DELETE` and `UPDATE`.

### `compare_windows.py`

Window functions with random partitions, orders and frames.

### `compare_decimals.py`

`DECIMAL` arithmetic against Python's `decimal` with 200 digits. Checks the documented rule for more than 38 digits. Ends with code 1 on a difference.

## Crashes

### `crash_sweep.py`

Works, kills Slate, then cuts the log at many places and recovers each copy. Table and indexes must agree. `torn` cuts within index splits, `whole` elsewhere. It reads the log's binary format itself, in a few lines.

### `crash_sweep_alter.py`, `crash_sweep_constraints.py`

The same around `ALTER TABLE` (the table must be one of its committed versions), and around constraints and views.

### `crash_repeat.py`

Kills at random moments, again and again on the *same* database, sometimes during recovery. Checks that everything confirmed is there: the state must be that after statement k or a later one that was sent. With a second program it alternates between two versions of Slate on one file.

**What a kill cannot show.** `SIGKILL` ends the process, not the operating system. What was written but not synced remains. So none of these detects a *missing sync*, nor a page of which only half reached the disk (**R-5**).

## All orders

### `lock_protocol.py`

A *model* of the reader slots in `lock_manager.cpp`, and an exhaustive search through every order in which the threads can take their steps. It confirms: no writer beside a reader, no standstill, nothing left behind. At the end it leaves out a step and must find the fault; this shows that the search can find one.

### `unpinned_read_protocol.py`

The same for reading pages without a pin (`read_marks.h`).

**Limits of both.** They follow the code *by hand*; nobody notices if one changes. And they assume that all threads see all writes in one order (*sequential consistency*). Mistakes in memory orders are outside; see [chapter 5](../../../05_concurrency_and_synchronisation.md).
