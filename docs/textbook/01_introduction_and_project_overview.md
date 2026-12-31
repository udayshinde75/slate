# 1. Introduction and project overview

## 1.1 What this book is for

Slate is a relational database engine in C++20: 25,800 lines of source under `src/`, written without any library beyond the standard one. This book explains it from the ground up. When you have worked through it you should be able to

- say what every file does, and what would break without it;
- defend each design decision, or say why you would now decide differently;
- write the important parts again from an empty file;
- find a fault from its symptoms;
- say where Slate is weak before somebody else does.

The last point is meant seriously. The review for this book found defects that 677 passing tests had not shown, among them one that damages files. They are in [chapter 20](20_weaknesses_and_future_improvements.md). In an interview, "here is a bug in my system, here is why my tests missed it, and here is the repair" is a stronger answer than any list of features.

## 1.2 How to read what is written here

Three kinds of statement are kept apart.

| Kind | How it is marked |
|---|---|
| **Fact.** Read in the source, or measured | No mark, usually with a link to the line |
| **Inference.** Why something was probably done | "Inferred", "probably"; [chapter 19](19_architecture_and_design_decisions.md) says for each decision whether the project itself records a reason |
| **Opinion.** What I would do | "I recommend", "I would", "Improvement" |

Defects have numbers, **R-1** to **R-38**. All are defined in chapter 20.

Line numbers are those of version 1.2.1, commit `5093f42`. Measurements come from an Apple M2 and say so.

**Where the history is known and where not.** The git history begins on 28 December 2026 with an import of an existing project (`ce6808e`), and has 31 commits. What happened before is told only by the project's own notes in `docs/history/`. Those are the author's account, not something this book could check. Where they were the only source, the text says so.

## 1.3 What a database engine has to do

Imagine keeping the orders of a shop in a text file. It works, until one of these happens:

| Trouble | What is needed | In Slate |
|---|---|---|
| The file is larger than memory | Read it in pieces, keep the ones in use | [Pages](06_storage_engine.md) and a [buffer pool](07_buffer_pool.md) |
| Finding order 48,113 reads everything | A sorted structure on disk | [B+ tree](08_indexing_and_bplus_trees.md) |
| Each question needs a new program | A language that says *what*, not *how* | [SQL parser](09_sql_parser.md), [executor](10_query_execution.md) |
| Some ways to the answer are a thousand times slower | Choosing between them | [Planner](11_query_optimisation.md) |
| Two people change the same order | Rules about who waits | [Locks](12_transactions_and_locking.md) |
| The power fails halfway through | A record from which one can repair | [Log](13_write_ahead_logging.md) and [recovery](14_crash_recovery_and_aries.md) |

None of these is difficult alone. The difficulty is that they meet. A page that is written back too early breaks recovery; a rolled-back insert must also leave the index; a lock held while waiting for a disk stops everyone. Most of the interesting mistakes in Slate's history happened *between* two modules that were each correct.

## 1.4 Slate in one page

- **Embedded.** A library in your process, like SQLite. No server, no network, no users.
- **One file** for the data, `shop.slate`, and one beside it for the log, `shop.slate.wal`.
- **Pages of 8 KiB** with a CRC32C checksum each.
- **Tables** are chains of pages with rows in no order; **indexes** are B+ trees in the same file.
- **A buffer pool** divided into shards, with LRU-K as the rule for what to evict.
- **Transactions** with strict two-phase locking on *whole tables*. Readers of a table do not disturb each other; a writer has it alone.
- **A write-ahead log** with group commit, and recovery in three phases after ARIES.
- **SQL** with joins, grouping, subqueries, window functions, views, common table expressions, foreign keys, checks and `ALTER TABLE`.
- **Row by row**: every operator hands one row at a time to the next (the *Volcano* model).

What it is not: there are no row locks in use, no old versions of rows (MVCC), no parallel queries, no statistics, no joins that use an index. Chapter 20 and [`docs/COMPLETENESS.md`](../COMPLETENESS.md) say more.

## 1.5 Size

| | |
|---|---|
| Files under version control | 217 |
| Lines, all kinds | 51,136 |
| Types / functions in C++ | 314 / 1,401 |
| Test programs / tests | 37 / 677 |
| Code executed by the tests (measured) | 90.8% of lines, 79.0% of branches, 93.9% of functions |

[Chapter 0](00_repository_map.md) has the figures per directory.

## 1.6 The first quarter of an hour

Build it and open a database:

```bash
cmake --preset release && cmake --build build/release -j
```

```bash
./build/release/tools/slate-cli /tmp/first.slate
```

```sql
CREATE TABLE t (id INTEGER PRIMARY KEY, name VARCHAR(20));
INSERT INTO t VALUES (1, 'Ada'), (2, 'Grace');
EXPLAIN SELECT name FROM t WHERE id = 2;
```

The plan says `(filter … (get t))`: Slate reads the whole table, although there is a primary key. For two rows in one page that is right, since going through the index would read two pages. [Chapter 11](11_query_optimisation.md) has the calculation.

Then look at what lies on the disk. `slate-dump` reads the file without the engine:

```bash
./build/release/tools/slate-dump /tmp/first.slate
```

> **A warning.** Never give `slate-cli` the name of a file that is not a Slate database. It reports an error *and damages the file* (R-31).

## 1.7 A program that uses Slate

```cpp
#include "api/database.h"
#include <cstdio>

int main() {
  auto opened = slate::Database::Open("/tmp/first.slate");
  if (!opened.ok()) {                       // no exceptions: every call says how it went
    std::puts(opened.status().ToString().c_str());
    return 1;
  }
  auto database = std::move(opened).value();     // unique_ptr<Database>
  auto connection = database->Connect().value(); // one per thread

  (void)connection->Execute("BEGIN");
  auto r = connection->Execute("INSERT INTO t VALUES (?, ?)",
                               {slate::Value::Integer(3), slate::Value::Varchar("Edgar")});
  if (!r.ok()) std::puts(r.status().ToString().c_str());   // the transaction is still open
  (void)connection->Execute("COMMIT");     // returns when the log is on the disk

  return database->Close().ok() ? 0 : 1;   // the only place where the last error can be seen
}
```

Four things in it will come back throughout the book. Errors are *values* ([chapter 3](03_cpp_foundations.md)). Ownership is visible in the types ([chapter 4](04_memory_and_object_lifetime.md)). A connection belongs to one thread at a time ([chapter 5](05_concurrency_and_synchronisation.md)). `COMMIT` is a promise about the disk ([chapter 13](13_write_ahead_logging.md)).

`Value::Varchar("Edgar")` accepts a literal, which lives as long as the program. A temporary `std::string` does not compile there: that overload is deleted, because the value would only *point* to text that is already gone.

## 1.8 Ways through the book

| You want to | Read |
|---|---|
| Understand the whole once | 2, then 6 to 14 in order |
| Refresh C++ and threads | 3, 4, 5 |
| Look up a file | [Chapter 17](17_file_by_file_reference.md), then its page |
| Look up a function | [Chapter 18](18_class_and_function_reference.md) |
| Prepare for an interview | 2, 19, 20, [21](21_interview_preparation.md), and the traces in 7, 8, 13, 14 |
| Change something | The file's page; 15 on tests; 20 on what is known to be broken |

Each chapter on a subsystem has the same course: the problem, the idea, the theory, how Slate does it, a worked example, where Slate differs from the textbook, common mistakes, and questions.

## 1.9 What was read for this book, and what was not

All source files, tools, benchmarks and build files were read in full. Of the tests, all names and their comments were read, and the bodies of the most important ones; the rest were run, and measured for coverage. The design documents were read for their reasons, and the history notes for their openings. [`PROGRESS.md`](PROGRESS.md) keeps the exact account.
