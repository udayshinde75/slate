# Slate: the engineering textbook

A complete explanation of Slate 1.2.1, a relational database engine in C++20: what each part does, why it is so, the theory behind it, and what is wrong with it. Written from the source code. Where the project's own documents differ from the source, the source counts.

**What it is for.** After working through it you should be able to explain every decision, write each component again, find faults, and say honestly where the limits are.

## Contents

| | Chapter | What you can do afterwards |
|--:|---|---|
| 0 | [Repository map](00_repository_map.md) | Find any file |
| | **Part I: The whole** | |
| 1 | [Introduction and overview](01_introduction_and_project_overview.md) | Say in two minutes what Slate is; build and use it |
| 2 | [Architecture](02_architecture.md) | Draw the system; follow a statement through it |
| | **Part II: Foundations** | |
| 3 | [C++ foundations](03_cpp_foundations.md) | Explain the C++ used here |
| 4 | [Memory and object lifetime](04_memory_and_object_lifetime.md) | Say who owns what, and what dies when |
| 5 | [Concurrency and synchronisation](05_concurrency_and_synchronisation.md) | Reason about threads and memory order |
| | **Part III: Storage** | |
| 6 | [Storage engine](06_storage_engine.md) | Read a page byte by byte |
| 7 | [Buffer pool](07_buffer_pool.md) | Write LRU-K; explain the races |
| 8 | [Indexing and B+ trees](08_indexing_and_bplus_trees.md) | Split and merge by hand |
| | **Part IV: Queries** | |
| 9 | [SQL parser](09_sql_parser.md) | Write a Pratt parser |
| 10 | [Query execution](10_query_execution.md) | Explain each operator and its cost |
| 11 | [Query optimisation](11_query_optimisation.md) | Predict which index is chosen |
| | **Part V: Transactions and crashes** | |
| 12 | [Transactions and locking](12_transactions_and_locking.md) | Find deadlocks; compare with MVCC |
| 13 | [Write-ahead logging](13_write_ahead_logging.md) | Say when something is durable |
| 14 | [Crash recovery and ARIES](14_crash_recovery_and_aries.md) | Trace a recovery |
| | **Part VI: Quality** | |
| 15 | [Testing and correctness](15_testing_and_correctness.md) | Choose the right kind of test |
| 16 | [Performance engineering](16_performance_engineering.md) | Measure, and doubt measurements |
| | **Part VII: Reference** | |
| 17 | [File-by-file reference](17_file_by_file_reference.md) | Look up a file |
| 18 | [Class and function reference](18_class_and_function_reference.md) | Look up a name |
| | **Part VIII: Judgement** | |
| 19 | [Architecture and design decisions](19_architecture_and_design_decisions.md) | Defend or criticise each decision |
| 20 | [Weaknesses and future improvements](20_weaknesses_and_future_improvements.md) | Name the bugs, and repair them in the right order |
| 21 | [Interview preparation](21_interview_preparation.md) | Practise, at four levels |
| 22 | [Glossary](22_glossary.md) | Look up a term |
| 23 | [References and further reading](23_references_and_further_reading.md) | Go further |

**[`reference/`](reference/README.md)** has a page for each source file, in the repository's folder structure. **[`PROGRESS.md`](PROGRESS.md)** says what was covered, how that was measured, and what was *not* done.

## Read this first

Reviewing the code brought to light [39 findings](20_weaknesses_and_future_improvements.md). The most serious:

- **R-31:** Opening a file that is not a Slate database destroys 8 KiB of it.
- **R-1:** Inserting and deleting repeatedly in an indexed table ends the program.
- **R-35:** Two similar aggregates in one query may both show the first one's result.
- **R-2:** `ORDER BY … DESC` over an index can lose rows.

## Ways through the book

| You want | Read |
|---|---|
| An overview in an evening | 1, 2, 20.1 |
| To prepare for an interview in a week | 2; 6 to 8; 12 to 14; 19; 20; 21 |
| To change the code | 2; the chapter on that part; the file's page in `reference/`; 15 |
| To learn databases from the beginning | 1 to 16 in order, with the exercises |
| To repair the faults | 20, then 15.10 for the tests |

## Conventions

- **Verified** or **Confirmed**: shown by running the program. **Inferred**: concluded from the code. **I recommend**, **Assessment**: opinion.
- If the reason for a decision is not recorded, the book says: *"Original design rationale not recoverable from the available source."*
- **R-n** is a finding in chapter 20.
- Links to lines hold for version 1.2.1 (`5093f42`). After changes to the code they shift.
- Measurements were made on an Apple M2 with a release build, unless stated otherwise.

## Checking the book

```bash
python3 docs/textbook/tools/check_book.py
```

It compares the book with the repository: does each file have an entry, does each link lead somewhere, does each line reference lie inside its file, is each function mentioned? It cannot tell whether an explanation is *right*.
