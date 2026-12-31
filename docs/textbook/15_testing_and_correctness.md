# 15. Testing and correctness

How one knows that a database is right, and how far one can know it. **Files:** `tests/`, `scripts/checks/`, `.github/`.

## 15.1 The problem

A database that is wrong once a year is useless, and nobody notices the year before. Ordinary tests check what somebody has thought of. The interesting mistakes are those nobody thought of.

So the question of this chapter is not "how many tests are there?" but **"which kind of mistake would which kind of test find?"**

## 15.2 What there is

| Kind | In Slate | Finds |
|---|---|---|
| Unit tests | 32 programs in `tests/unit/`, one or more for each module | wrong logic in one place |
| Tests through SQL | `tests/unit/api/`, `executor_test.cpp` | mistakes where modules meet |
| Model tests | random operations, compared with `std::map` or the like | orders nobody thought of |
| Crash tests | kill at every write; `tests/recovery/` | gaps in recovery |
| Concurrent tests | many threads; hooks at critical places | races |
| Tests with sanitizers | the same tests, instrumented | undefined behaviour, races |
| Against SQLite | `scripts/checks/compare_*.py` | wrong *answers* |
| Exhaustive models | `lock_protocol.py`, `unpinned_read_protocol.py` | all orders of a small protocol |

**In numbers:** 37 programs, 677 tests. All passed when run for this book. Measured coverage: **90.8% of lines, 79.0% of branches, 93.9% of functions**.

The least covered files: `transaction.cpp` 60% of lines, `crc32c.cpp` 66% (each computer runs only its own variant), `plan_printer.cpp` 70%, `recovery_manager.cpp` 75%.

> **What coverage says.** A line that was *not* executed is certainly not tested. One that was executed has perhaps never been *checked*. All defects in chapter 20 except the stack overflows lie in lines that tests execute.

## 15.3 Unit tests: what a good one looks like

In the style of `tests/unit/api/`:

```cpp
TEST_F(BetweenTest, BoundsAreInclusive) {
  Ok("INSERT INTO t VALUES (4), (5), (6), (7)");
  EXPECT_EQ(Run("SELECT n FROM t WHERE n BETWEEN 5 AND 6 ORDER BY n"), "5;6");
}
```

The name says what is promised. One thing per test. The expectation is written out, not computed the way the program does.

A bad one, from the notes in `docs/history/`: a test checked that rolling back twice did no harm. It passed. In truth the second rollback read a freed transaction, whose memory happened to say "aborted" still. The test had *confirmed* a use-after-free. AddressSanitizer would have found it.

## 15.4 Model tests

A slotted page is complicated: gaps, compaction, tombstones. What it *means* is simple: a map from slot to bytes.

```cpp
std::map<uint16_t, std::string> model;
for (int step = 0; step < 20'000; ++step) {
  switch (Random(3)) {
    case 0: insert into both; break;
    case 1: remove from both; break;
    case 2: replace in both; break;
  }
  Compare(page, model);
}
```

Little code, many situations. Slate has such tests for pages, free list, tree, pool and replacement policies.

**The limit: distribution.** The random test for the tree draws keys from a large range. R-1 needs 1,600 insertions and deletions *in the same leaf*. Random, spread widely, that never happens.

*A random test needs several distributions:* few keys, many keys, ascending, always the same, first full then empty. One line each.

## 15.5 Crash tests

[`crash_matrix_test.cpp`](reference/tests/recovery/crash_matrix_test.cpp.md): a small workload with *n* writes. For every *k* from 1 to *n*: run it, die at write *k*, open, compare. Also with a write that arrives only half.

The comparison is the heart: *every committed transaction is there completely, and nothing else.* For that the test must know what was confirmed *before* the crash.

`crash_connections_test.cpp` goes further: 13 connections with their own tasks (writers, movers, readers, table makers), a tiny pool, random kill, recovery, and checks. It found three defects in the version before.

**What `kill -9` cannot show:**

| Fault | Found? | Why |
|---|---|---|
| Log written after the page | yes | |
| A missing `fsync` | **no** | the kernel lives and finishes writing |
| A page only half written | only if simulated | |
| A drive that lies | no | |

A missing sync could be found with a file layer that keeps unsynced writes to itself and throws them away at the crash. [`fault_injection.h`](reference/src/storage/disk/fault_injection.h.md) would be the place. I would do this before any new feature.

## 15.6 Concurrency

Chapter 5 has the means. Two things deserve mention.

**The hook.** The test for the page twice in memory stops a thread *in the middle* of writing and lets another run. That turns a chance of one in a million into certainty.

**The model with a proof that it can fail.** `lock_protocol.py` goes through all orders of a small model of the reader slots. At the end it removes one step, and must then find a fault. A search that never finds anything might just be broken.

Its limit: it is a *copy* of the code by hand, and assumes sequential consistency.

## 15.7 Against another database

`compare_queries.py` makes random queries and gives them to Slate and SQLite. Nobody has to know the right answer. The most effective method for a query engine, and the reason why few wrong answers are left.

It did not find R-35, although it is a wrong answer. Its generator hardly ever makes two aggregates that differ *only* in a subquery. **A generator finds what it can say.** Extending the grammar is worth more than running it longer.

Second gap: a query that Slate *refuses* is counted but not reported. R-15, valid SQL refused, was perhaps in that list all along.

**A way that needs no second database** (Rigger and Su, 2020): *ternary logic partitioning*. For any condition *p*, the rows with `p`, with `NOT p` and with `p IS NULL` together must be all rows. One line in Python, and R-36 falls at once if *p* contains `BETWEEN … = TRUE`.

## 15.8 Sanitizers

| | Finds | Slowdown |
|---|---|---|
| Address (ASan) | reading and writing outside, after freeing | 2× |
| Undefined (UBSan) | overflow, alignment, wrong shifts | 1.2× |
| Thread (TSan) | data races, latch orders | 5–15× |

They see only what runs. R-3, a heap overflow, had never been executed; a single test with 4,096 columns would have been enough.

## 15.9 CI

On each pull request: Linux with GCC in four configurations, and TSan for a selection of tests by name.

**Missing,** in the order I would add it:

1. **macOS.** The project supports it, and its sync is different. ADR-0005 has the best sentence on this: "A file that never breaks the build is a file nobody is building."
2. **The Python checks,** five minutes of each with a new seed, at night.
3. **Clang** on Linux.
4. TSan for *all* tests of the pool.
5. Fuzzing the parser and `LogRecord::Decode`.

The design planned fuzzing from the start and kept the parser free of dependencies for it. It was not built. R-4 is exactly what a fuzzer finds in the first minute.

## 15.10 What is not tested

| Missing test | Would have found |
|---|---|
| Bytes of a file before and after a refused open | R-31 |
| 2,000 × insert and delete of one key | R-1 |
| Backward scan after deleting at the end | R-2 |
| Table with 4,096 columns | R-3 |
| 100,000 levels of everything that nests | R-4 |
| Torn page, then opening | R-5: known, only noted |
| Two aggregates that differ in a constant's type | R-35 |
| Plan of a range on a large table, without forcing the index | R-21 |
| Pages used after filling and emptying five times | R-32 |
| Size of the file after 100 refused inserts | R-7 |

Each is under 15 lines. **They would be the best first contribution to this project.**

## 15.11 How would you test it independently?

A question often asked: *you get this engine without its tests; how do you gain confidence?*

1. Write down what is promised: the four letters of ACID, plus "answers agree with the standard".
2. For answers: SQLite, and partitioning (15.7).
3. For durability: a program that writes numbers in ascending order and reports each commit over the network to *another* computer. Pull the plug. Afterwards every reported number must be there. That is the only honest test for `fsync`.
4. For isolation: a bank. Many threads transfer amounts at random; the total must be the same at every moment, for every reader. For more: record all operations and check the history (Elle, Jepsen).
5. For robustness: a fuzzer for SQL, another that flips bits in files. Allowed: an error. Not allowed: a crash or a wrong answer.
6. Then read the code, and for each `SLATE_CHECK` ask how to reach it. *That is how R-1 was found.*

## 15.12 Common mistakes

1. *"90 percent covered, so 90 percent right."*
2. *"The test passes, so it tests something."* Break the code and see whether it fails. That is *mutation testing*; the project did it by hand for one bug.
3. *"A flaky test is a bad test."* Perhaps it is the only one that sees the race.
4. *"`Validate()` after each step is enough."* Only if it thinks differently from the code.

## 15.13 Exercises

1. Write three of the tests from 15.10. See them fail.
2. Write the partitioning check of 15.7 as a Python script that uses `slate-cli`.
3. Remove the `+ 1` in `LogManager::Flush` in a copy. Does a test fail, and which? What does that promise break ([section 13.3](13_write_ahead_logging.md))?
4. Design a file layer that forgets unsynced writes. What does `Sync` do? What does a crash do?
