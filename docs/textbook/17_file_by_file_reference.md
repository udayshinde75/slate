# 17. File-by-file reference

Every file of the repository, with a link to its description. The descriptions are in [`reference/`](reference/README.md), in the *same folder structure* as the repository: `src/index/b_plus_tree.cpp` is described in `reference/src/index/b_plus_tree.cpp.md`.

## 17.1 How to read a page

Each page has the same parts:

1. **Why it exists**, who uses it, what it depends on, what would be missing without it.
2. **Types:** purpose, members, invariants, ownership, copy and move, alternatives.
3. **Functions.** Important ones have a section: steps, a worked example, cost, what can fail. Simple ones have a line in a table, since `size()` does not become clearer by a page of text.
4. **Tests,** and what they do not cover.

Every link to a line points to version 1.2.1.

**Labels.** *Confirmed* means shown by running. *R-n* is a finding in [chapter 20](20_weaknesses_and_future_improvements.md).

## 17.2 What holds unless a page says otherwise

To save repeating it a thousand times:

| Question | Default |
|---|---|
| **Errors** | Returned as `Status` or `Result`; the object remains usable. A wrong *use* ends the program through `SLATE_CHECK`, or, in debug builds, `SLATE_ASSERT` |
| **Exceptions** | None are thrown by Slate itself. `std::bad_alloc` may come from containers (R-38) |
| **Threads** | One object, one thread. Functions that may be called from several say so |
| **Allocation** | None beyond what the return type needs |
| **Time and space** | O(1) |
| **Preconditions** | Pointers are not null; views outlive the call |
| **Ownership** | Plain pointers and references do not own; `std::unique_ptr` does |
| **Copy and move** | Types of values: both. Types with a resource: move only. Types others point to: neither |
| **Destructor** | Releases what the members own, nothing more |

## 17.3 In which order to read the source

| Step | Files | Why here |
|---|---|---|
| 1 | `include/slate/status.h`, `value.h` | They appear everywhere |
| 2 | `page_layout.h`, `slotted_page.*`, `tuple.*` | The smallest complete idea |
| 3 | `disk_manager.*`, `file_handle_posix.cpp` | How bytes become durable |
| 4 | `frame.h`, `page_guard.h`, `buffer_pool_manager.*` | The first concurrency |
| 5 | `log_record.h`, `log_manager.*` | |
| 6 | `table_heap.*` | Pages, pool and log together |
| 7 | `b_plus_tree_page.*`, `b_plus_tree.*` | The hardest file: read `StructureChange` first |
| 8 | `lock_manager.*`, `transaction_manager.*` | |
| 9 | `recovery_manager.*`, `engine.cpp` | Now everything needed is known |
| 10 | `parser.cpp`, `parse_expression.cpp` | Independent; may come at any time |
| 11 | `binder.cpp`, `executor.cpp` | Long, not difficult |
| 12 | `database.cpp` | Puts it all together |

## 17.4 All files

"Included by" counts files that include a header directly: first in the engine, then in tests, tools and benchmarks. A high first number means that a change there reaches far.


### Public types: `include`

| File | Included by | Purpose |
|---|--:|---|
| [`slate/config.h`](reference/include/slate/config.h.md) | 27 + 2 | Version, page size, identifier types and invalid values. |
| [`slate/status.h`](reference/include/slate/status.h.md) | 34 + 2 | `Status`, `StatusCode`, `Result<T>`: the error model. |
| [`slate/value.h`](reference/include/slate/value.h.md) | 11 + 0 | `TypeId` and the 24-byte `Value`. |

### Common: `src/common`

Theory: [chapter 3](03_cpp_foundations.md).

| File | Included by | Purpose |
|---|--:|---|
| [`arena.cpp`](reference/src/common/arena.cpp.md) |  | Bump allocator. |
| [`arena.h`](reference/src/common/arena.h.md) | 4 + 1 | `Arena` and its STL adaptor. |
| [`crc32c.cpp`](reference/src/common/crc32c.cpp.md) |  | CRC32C: scalar, SSE4.2 and ARMv8, chosen at run time. |
| [`crc32c.h`](reference/src/common/crc32c.h.md) | 4 + 1 | Interface of CRC32C. |
| [`decimal.cpp`](reference/src/common/decimal.cpp.md) |  | Exact decimal arithmetic on 128-bit integers. |
| [`decimal.h`](reference/src/common/decimal.h.md) | 12 + 0 | Interface of the decimal arithmetic. |
| [`foreign_key_action.h`](reference/src/common/foreign_key_action.h.md) | 2 + 0 | `ForeignKeyAction`, whose numbers are stored on disk. |
| [`macros.h`](reference/src/common/macros.h.md) | 39 + 3 | Three assertion tiers and the error-propagation macros. |
| [`stack_guard.cpp`](reference/src/common/stack_guard.cpp.md) |  | Finds out how much stack the current thread has left. |
| [`stack_guard.h`](reference/src/common/stack_guard.h.md) | 4 + 0 | Interface of the stack check. |
| [`status.cpp`](reference/src/common/status.cpp.md) |  | `Status` out-of-line parts, and the two functions that abort. |
| [`utf8.h`](reference/src/common/utf8.h.md) | 3 + 0 | Counting characters in UTF-8. |
| [`value.cpp`](reference/src/common/value.cpp.md) |  | Type names, comparison and printing of values. |
| [`value_cast.cpp`](reference/src/common/value_cast.cpp.md) |  | Conversions between SQL types, dates and number parsing. |
| [`value_cast.h`](reference/src/common/value_cast.h.md) | 8 + 0 | Interface of the conversions. |

### Storage: `src/storage`

Theory: [chapter 6](06_storage_engine.md).

| File | Included by | Purpose |
|---|--:|---|
| [`disk/database_header.cpp`](reference/src/storage/disk/database_header.cpp.md) |  | Encoding of the mirrored header. |
| [`disk/database_header.h`](reference/src/storage/disk/database_header.h.md) | 2 + 1 | `DatabaseHeader`. |
| [`disk/disk_manager.cpp`](reference/src/storage/disk/disk_manager.cpp.md) |  | Page I/O, allocation, free list, header writes. |
| [`disk/disk_manager.h`](reference/src/storage/disk/disk_manager.h.md) | 3 + 1 | `DiskManager`. |
| [`disk/fault_injection.cpp`](reference/src/storage/disk/fault_injection.cpp.md) |  | Test seam that makes the n-th write fail or tear. |
| [`disk/fault_injection.h`](reference/src/storage/disk/fault_injection.h.md) | 2 + 1 | Interface of the seam. |
| [`disk/file_handle.h`](reference/src/storage/disk/file_handle.h.md) | 3 + 3 | `FileHandle`: RAII file with positional I/O. |
| [`disk/file_handle_posix.cpp`](reference/src/storage/disk/file_handle_posix.cpp.md) |  | The only file that makes system calls for file I/O. |
| [`page/page_layout.cpp`](reference/src/storage/page/page_layout.cpp.md) |  | Page header, checksum, verification. |
| [`page/page_layout.h`](reference/src/storage/page/page_layout.h.md) | 9 + 4 | `PageHeader`, `PageType`, little-endian helpers. |
| [`page/slotted_page.cpp`](reference/src/storage/page/slotted_page.cpp.md) |  | Slot directory, insert, update, delete, compaction, redo. |
| [`page/slotted_page.h`](reference/src/storage/page/slotted_page.h.md) | 5 + 3 | `SlottedPage` view over page bytes. |
| [`table/lock_interface.h`](reference/src/storage/table/lock_interface.h.md) | 2 + 0 | What the heap needs from locking, without depending on it. |
| [`table/table_heap.cpp`](reference/src/storage/table/table_heap.cpp.md) |  | Rows by RID, page chain, forwarding, scans, logging. |
| [`table/table_heap.h`](reference/src/storage/table/table_heap.h.md) | 4 + 2 | `TableHeap` and its iterator. |
| [`tuple/tuple.cpp`](reference/src/storage/tuple/tuple.cpp.md) |  | Row encoding. |
| [`tuple/tuple.h`](reference/src/storage/tuple/tuple.h.md) | 9 + 1 | `Tuple`, `TupleView`, `RID`. |

### Buffer pool: `src/buffer`

Theory: [chapter 7](07_buffer_pool.md).

| File | Included by | Purpose |
|---|--:|---|
| [`buffer_pool_manager.cpp`](reference/src/buffer/buffer_pool_manager.cpp.md) |  | Fetch, load, evict, flush, unpinned reads, delayed frees. |
| [`buffer_pool_manager.h`](reference/src/buffer/buffer_pool_manager.h.md) | 7 + 2 | `BufferPoolManager`, `BufferPoolShard`, `AlignedSlab`, options and statistics. |
| [`frame.h`](reference/src/buffer/frame.h.md) | 2 + 0 | `Frame`: one slot of the pool, and its two locks. |
| [`log_flush_interface.h`](reference/src/buffer/log_flush_interface.h.md) | 2 + 0 | The two log operations the pool needs for the write-ahead rule. |
| [`page_guard.h`](reference/src/buffer/page_guard.h.md) | 1 + 0 | RAII pins and latches: `PageGuard`, `ReadPageGuard`, `WritePageGuard`. |
| [`read_marks.cpp`](reference/src/buffer/read_marks.cpp.md) |  | Per-thread marks naming the frame a thread reads without a pin. |
| [`read_marks.h`](reference/src/buffer/read_marks.h.md) | 2 + 0 | Interface of the marks. |
| [`replacer/clock_replacer.cpp`](reference/src/buffer/replacer/clock_replacer.cpp.md) |  | CLOCK (second chance). |
| [`replacer/clock_replacer.h`](reference/src/buffer/replacer/clock_replacer.h.md) | 2 + 1 | Interface of CLOCK. |
| [`replacer/lru_k_replacer.cpp`](reference/src/buffer/replacer/lru_k_replacer.cpp.md) |  | LRU-K with an ordered list of cold frames. |
| [`replacer/lru_k_replacer.h`](reference/src/buffer/replacer/lru_k_replacer.h.md) | 2 + 1 | Interface of LRU-K. |
| [`replacer/lru_replacer.cpp`](reference/src/buffer/replacer/lru_replacer.cpp.md) |  | LRU with an intrusive list. |
| [`replacer/lru_replacer.h`](reference/src/buffer/replacer/lru_replacer.h.md) | 2 + 1 | Interface of LRU. |
| [`replacer/replacer.cpp`](reference/src/buffer/replacer/replacer.cpp.md) |  | Policy names and the factory. |
| [`replacer/replacer.h`](reference/src/buffer/replacer/replacer.h.md) | 5 + 2 | `Replacer` interface, `AccessType`, `ReplacerPolicy`. |

### Log and recovery: `src/recovery`

Theory: [chapter 13](13_write_ahead_logging.md).

| File | Included by | Purpose |
|---|--:|---|
| [`log_manager.cpp`](reference/src/recovery/log_manager.cpp.md) |  | Append, group commit, flush, torn-tail trimming, reset. |
| [`log_manager.h`](reference/src/recovery/log_manager.h.md) | 5 + 3 | `LogManager`. |
| [`log_record.cpp`](reference/src/recovery/log_record.cpp.md) |  | Encoding, checksum and decoding of log records. |
| [`log_record.h`](reference/src/recovery/log_record.h.md) | 2 + 0 | `LogRecord`, record types, payload builders. |
| [`recovery_manager.cpp`](reference/src/recovery/recovery_manager.cpp.md) |  | Analysis, redo, undo. |
| [`recovery_manager.h`](reference/src/recovery/recovery_manager.h.md) | 4 + 4 | `RecoveryManager` and its result structures. |

### Catalog: `src/catalog`

| File | Included by | Purpose |
|---|--:|---|
| [`catalog.cpp`](reference/src/catalog/catalog.cpp.md) |  | Tables, columns, indexes, constraints and views, kept in system tables. |
| [`catalog.h`](reference/src/catalog/catalog.h.md) | 5 + 7 | `Catalog` and the structures describing tables, indexes, constraints, views. |
| [`schema.cpp`](reference/src/catalog/schema.cpp.md) |  | Column offsets and schema helpers. |
| [`schema.h`](reference/src/catalog/schema.h.md) | 4 + 1 | `Column` and `Schema`. |

### Indexes: `src/index`

Theory: [chapter 8](08_indexing_and_bplus_trees.md).

| File | Included by | Purpose |
|---|--:|---|
| [`b_plus_tree.cpp`](reference/src/index/b_plus_tree.cpp.md) |  | Search, insert, split, remove, borrow, merge, scan, validate. |
| [`b_plus_tree.h`](reference/src/index/b_plus_tree.h.md) | 3 + 5 | `BPlusTree` and its iterator. |
| [`b_plus_tree_page.cpp`](reference/src/index/b_plus_tree_page.cpp.md) |  | Layout of leaf and internal pages. |
| [`b_plus_tree_page.h`](reference/src/index/b_plus_tree_page.h.md) | 2 + 0 | `BPlusTreePage` view over page bytes. |
| [`key_codec.cpp`](reference/src/index/key_codec.cpp.md) |  | Order-preserving encoding of SQL values. |
| [`key_codec.h`](reference/src/index/key_codec.h.md) | 3 + 1 | Interface of the key encoding. |

### Transactions and locks: `src/concurrency`

Theory: [chapter 12](12_transactions_and_locking.md).

| File | Included by | Purpose |
|---|--:|---|
| [`lock_manager.cpp`](reference/src/concurrency/lock_manager.cpp.md) |  | Table locks, reader slots, deadlock detection. |
| [`lock_manager.h`](reference/src/concurrency/lock_manager.h.md) | 3 + 2 | `LockManager`, lock modes, compatibility matrix. |
| [`transaction.cpp`](reference/src/concurrency/transaction.cpp.md) |  | Transaction state helpers. |
| [`transaction.h`](reference/src/concurrency/transaction.h.md) | 4 + 0 | `Transaction`, `IsolationLevel`, `TransactionState`. |
| [`transaction_manager.cpp`](reference/src/concurrency/transaction_manager.cpp.md) |  | Begin, commit, abort, undo to a savepoint. |
| [`transaction_manager.h`](reference/src/concurrency/transaction_manager.h.md) | 2 + 2 | `TransactionManager`. |
| [`txn_lock_adapter.cpp`](reference/src/concurrency/txn_lock_adapter.cpp.md) |  | Turns the heap's lock requests into `LockManager` calls. |
| [`txn_lock_adapter.h`](reference/src/concurrency/txn_lock_adapter.h.md) | 1 + 1 | `TxnLockAdapter`. |

### Engine: `src/engine`

Theory: [chapter 14](14_crash_recovery_and_aries.md).

| File | Included by | Purpose |
|---|--:|---|
| [`engine.cpp`](reference/src/engine/engine.cpp.md) |  | Opens the stack, runs recovery, upgrades old files, closes. |
| [`engine.h`](reference/src/engine/engine.h.md) | 2 + 5 | `Engine`: lifetime and start-up. |

### Parser: `src/parser`

Theory: [chapter 9](09_sql_parser.md).

| File | Included by | Purpose |
|---|--:|---|
| [`ast/ast.h`](reference/src/parser/ast/ast.h.md) | 2 + 0 | Syntax tree nodes, allocated in an arena. |
| [`ast_printer.cpp`](reference/src/parser/ast_printer.cpp.md) |  | Prints a syntax tree as S-expressions, for tests. |
| [`lexer.cpp`](reference/src/parser/lexer.cpp.md) |  | Characters to tokens. |
| [`lexer.h`](reference/src/parser/lexer.h.md) | 2 + 1 | `Lexer`. |
| [`parse_expression.cpp`](reference/src/parser/parse_expression.cpp.md) |  | Pratt expression parser. |
| [`parser.cpp`](reference/src/parser/parser.cpp.md) |  | Recursive-descent statement parser. |
| [`parser.h`](reference/src/parser/parser.h.md) | 4 + 1 | `Parser` and `ParseResult`. |
| [`token.h`](reference/src/parser/token.h.md) | 2 + 0 | `TokenType` and `Token`. |

### Planner: `src/planner`

Theory: [chapter 11](11_query_optimisation.md).

| File | Included by | Purpose |
|---|--:|---|
| [`binder.cpp`](reference/src/planner/binder.cpp.md) |  | Names to columns, types, plan shape, access-path and join choice. |
| [`binder.h`](reference/src/planner/binder.h.md) | 6 + 1 | `Binder`. |
| [`binder_constraints.cpp`](reference/src/planner/binder_constraints.cpp.md) |  | Binding of CHECK, foreign keys and `ALTER TABLE` constraints. |
| [`binder_window.cpp`](reference/src/planner/binder_window.cpp.md) |  | Binding of window functions. |
| [`bound_expression.h`](reference/src/planner/bound_expression.h.md) | 2 + 0 | Expressions whose names and types are resolved. |
| [`cost_model.cpp`](reference/src/planner/cost_model.cpp.md) |  | Page-read cost estimates. |
| [`cost_model.h`](reference/src/planner/cost_model.h.md) | 2 + 1 | `CostModel`, `TableStats` and the constants. |
| [`logical_plan.h`](reference/src/planner/logical_plan.h.md) | 1 + 0 | Plan nodes. |
| [`plan_printer.cpp`](reference/src/planner/plan_printer.cpp.md) |  | `EXPLAIN` text. |

### Executor: `src/execution`

Theory: [chapter 10](10_query_execution.md).

| File | Included by | Purpose |
|---|--:|---|
| [`aggregate_state.h`](reference/src/execution/aggregate_state.h.md) | 2 + 0 | The running state of one aggregate function. |
| [`executor.cpp`](reference/src/execution/executor.cpp.md) |  | Every operator, `INSERT`/`UPDATE`/`DELETE`, constraint checks, DDL. |
| [`executor.h`](reference/src/execution/executor.h.md) | 4 + 1 | `Executor`, `QueryResult`, `DdlChanges`, and the entry point for a plan. |
| [`expression_evaluator.cpp`](reference/src/execution/expression_evaluator.cpp.md) |  | Evaluates a bound expression against a row. |
| [`expression_evaluator.h`](reference/src/execution/expression_evaluator.h.md) | 3 + 0 | Interface of the evaluator. |
| [`scalar_function.cpp`](reference/src/execution/scalar_function.cpp.md) |  | `UPPER`, `SUBSTR`, `ROUND` and the other scalar functions. |
| [`scalar_function.h`](reference/src/execution/scalar_function.h.md) | 2 + 0 | Interface of the scalar functions. |
| [`window_executor.cpp`](reference/src/execution/window_executor.cpp.md) |  | Window functions. |
| [`window_executor.h`](reference/src/execution/window_executor.h.md) | 2 + 0 | Factory of the window operator. |

### Interface: `src/api`

Theory: [chapter 2](02_architecture.md).

| File | Included by | Purpose |
|---|--:|---|
| [`database.cpp`](reference/src/api/database.cpp.md) |  | `Database` and `Connection`: open, connect, run a statement, commit, abort. |
| [`database.h`](reference/src/api/database.h.md) | 1 + 5 | The public API. |

### Build of the library: `src/CMakeLists.txt`

| File | Included by | Purpose |
|---|--:|---|
| [`src/CMakeLists.txt`](reference/src/CMakeLists.txt.md) |  | One static library per module; the link graph is the declared layering. |

### `tools`

| File | Included by | Purpose |
|---|--:|---|
| [`CMakeLists.txt`](reference/tools/README.md) |  | Builds `slate-dump` and `slate-cli`. |
| [`slate-cli/main.cpp`](reference/tools/slate-cli/main.cpp.md) |  | Interactive SQL shell. |
| [`slate-dump/main.cpp`](reference/tools/slate-dump/main.cpp.md) |  | Read-only inspector for database files. |

### `examples`

| File | Included by | Purpose |
|---|--:|---|
| [`04_catalog_persistence.cpp`](reference/examples/04_catalog_persistence.cpp.md) |  | Two-process demonstration that a file describes itself. |
| [`CMakeLists.txt`](reference/examples/README.md) |  | Builds `catalog_demo`. |

### `benchmarks`

Theory: [chapter 16](16_performance_engineering.md).

| File | Included by | Purpose |
|---|--:|---|
| [`CMakeLists.txt`](reference/benchmarks/README.md) |  | Four benchmark executables; built only with `SLATE_BUILD_BENCHMARKS`. |
| [`micro/btree_bench.cpp`](reference/benchmarks/micro/btree_bench.cpp.md) |  | B+ tree lookup latency against `std::map`; cost and benefit of the 90/10 rightmost split. |
| [`micro/btree_concurrency_bench.cpp`](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) |  | Readers-only, writers-only and mixed throughput of one tree by thread count. |
| [`micro/replacer_bench.cpp`](reference/benchmarks/micro/replacer_bench.cpp.md) |  | Trace-driven hit rate and time per reference of LRU, CLOCK and LRU-K. |
| [`micro/table_heap_bench.cpp`](reference/benchmarks/micro/table_heap_bench.cpp.md) |  | Insert and scan throughput through heap, pool and disk manager. |

### `tests`

Theory: [chapter 15](15_testing_and_correctness.md).

| File | Included by | Purpose |
|---|--:|---|
| [`CMakeLists.txt`](reference/tests/README.md) |  | Fetches GoogleTest 1.15.2 and declares one executable per suite. |
| [`data/format-version-2.db`](reference/tests/README.md) |  | A real database file of format 2, for the upgrade test. Binary. |
| [`recovery/auto_recovery_test.cpp`](reference/tests/recovery/auto_recovery_test.cpp.md) |  | Kill a process, reopen, find the committed rows. |
| [`recovery/crash_matrix_test.cpp`](reference/tests/recovery/crash_matrix_test.cpp.md) |  | Kill at many points; surviving state must be coherent. |
| [`recovery/index_crash_test.cpp`](reference/tests/recovery/index_crash_test.cpp.md) |  | After a crash, heap and indexes must agree. |
| [`stress/btree_concurrency_test.cpp`](reference/tests/stress/btree_concurrency_test.cpp.md) |  | Several threads on one tree. |
| [`stress/crash_connections_test.cpp`](reference/tests/stress/crash_connections_test.cpp.md) |  | Thirteen connections, small cache, random kills. |
| [`unit/api/constraints_test.cpp`](reference/tests/unit/api/constraints_test.cpp.md) |  | CHECK, foreign keys, views, format upgrade. |
| [`unit/api/rollback_test.cpp`](reference/tests/unit/api/rollback_test.cpp.md) |  | After a rollback, table and indexes are as before. |
| [`unit/api/sql_correctness_test.cpp`](reference/tests/unit/api/sql_correctness_test.cpp.md) |  | Statements that used to be answered wrongly. |
| [`unit/api/sql_fixture.h`](reference/tests/README.md) | 0 + 3 | Shared fixture: a database in its own directory. |
| [`unit/api/window_test.cpp`](reference/tests/unit/api/window_test.cpp.md) |  | Window functions through SQL. |
| [`unit/buffer/buffer_pool_test.cpp`](reference/tests/unit/buffer/buffer_pool_test.cpp.md) |  | Pool behaviour, including races while a page is written. |
| [`unit/buffer/replacer_test.cpp`](reference/tests/unit/buffer/replacer_test.cpp.md) |  | One contract for all three policies, plus policy specifics. |
| [`unit/catalog/catalog_test.cpp`](reference/tests/unit/catalog/catalog_test.cpp.md) |  | Bootstrap, persistence, DDL. |
| [`unit/common/arena_test.cpp`](reference/tests/unit/common/arena_test.cpp.md) |  | Arena alignment, growth, reset. |
| [`unit/common/crc32c_test.cpp`](reference/tests/unit/common/crc32c_test.cpp.md) |  | Published vectors; hardware against scalar. |
| [`unit/common/status_test.cpp`](reference/tests/unit/common/status_test.cpp.md) |  | Status, Result and the macros. |
| [`unit/concurrency/deadlock_test.cpp`](reference/tests/unit/concurrency/deadlock_test.cpp.md) |  | Deadlock detection and victims. |
| [`unit/concurrency/isolation_test.cpp`](reference/tests/unit/concurrency/isolation_test.cpp.md) |  | Locks taken by the heap at each isolation level. |
| [`unit/concurrency/lock_manager_test.cpp`](reference/tests/unit/concurrency/lock_manager_test.cpp.md) |  | Compatibility, upgrades, waiting, reader slots. |
| [`unit/concurrency/transaction_manager_test.cpp`](reference/tests/unit/concurrency/transaction_manager_test.cpp.md) |  | Begin, commit, rollback against a real heap. |
| [`unit/execution/executor_test.cpp`](reference/tests/unit/execution/executor_test.cpp.md) |  | SQL in, rows out. |
| [`unit/index/b_plus_tree_test.cpp`](reference/tests/unit/index/b_plus_tree_test.cpp.md) |  | Structure, splits, merges, scans, randomised model. |
| [`unit/index/key_codec_test.cpp`](reference/tests/unit/index/key_codec_test.cpp.md) |  | Byte order equals SQL order. |
| [`unit/parser/lexer_test.cpp`](reference/tests/unit/parser/lexer_test.cpp.md) |  | Tokens and their errors. |
| [`unit/parser/parser_test.cpp`](reference/tests/unit/parser/parser_test.cpp.md) |  | Precedence and statement shapes as S-expressions. |
| [`unit/planner/binder_test.cpp`](reference/tests/unit/planner/binder_test.cpp.md) |  | Binding errors and plan shapes. |
| [`unit/planner/cost_model_test.cpp`](reference/tests/unit/planner/cost_model_test.cpp.md) |  | Plan decisions at several scales. |
| [`unit/recovery/analysis_test.cpp`](reference/tests/unit/recovery/analysis_test.cpp.md) |  | Analysis on synthetic logs. |
| [`unit/recovery/log_manager_test.cpp`](reference/tests/unit/recovery/log_manager_test.cpp.md) |  | Record codec, group commit, torn tails. |
| [`unit/recovery/recovery_e2e_test.cpp`](reference/tests/unit/recovery/recovery_e2e_test.cpp.md) |  | Real heap, crash, analysis and redo. |
| [`unit/recovery/redo_test.cpp`](reference/tests/unit/recovery/redo_test.cpp.md) |  | Redo on synthetic logs. |
| [`unit/recovery/undo_test.cpp`](reference/tests/unit/recovery/undo_test.cpp.md) |  | Undo and compensation records. |
| [`unit/storage/disk_manager_test.cpp`](reference/tests/unit/storage/disk_manager_test.cpp.md) |  | Allocation, free list, header mirroring, corruption. |
| [`unit/storage/file_handle_test.cpp`](reference/tests/unit/storage/file_handle_test.cpp.md) |  | Positional I/O, short reads, locking. |
| [`unit/storage/page_layout_test.cpp`](reference/tests/unit/storage/page_layout_test.cpp.md) |  | Header layout, sealing, verification. |
| [`unit/storage/slotted_page_test.cpp`](reference/tests/unit/storage/slotted_page_test.cpp.md) |  | Slots, compaction, randomised model. |
| [`unit/storage/table_heap_test.cpp`](reference/tests/unit/storage/table_heap_test.cpp.md) |  | Stable RIDs, forwarding, scans. |
| [`unit/storage/tuple_test.cpp`](reference/tests/unit/storage/tuple_test.cpp.md) |  | Row encoding round trips. |

### `scripts`

Theory: [chapter 15](15_testing_and_correctness.md).

| File | Included by | Purpose |
|---|--:|---|
| [`checks/compare_decimals.py`](reference/scripts/checks/README.md) |  | Differential test: DECIMAL arithmetic against Python's `decimal`. |
| [`checks/compare_foreign_keys.py`](reference/scripts/checks/README.md) |  | Differential test: foreign keys and CHECK against SQLite. |
| [`checks/compare_queries.py`](reference/scripts/checks/README.md) |  | Differential test: random SELECTs against SQLite. |
| [`checks/compare_windows.py`](reference/scripts/checks/README.md) |  | Differential test: window functions against SQLite. |
| [`checks/compare_writes.py`](reference/scripts/checks/README.md) |  | Differential test: random changes, rollbacks and reopens against SQLite. |
| [`checks/crash_repeat.py`](reference/scripts/checks/README.md) |  | Kills the same databases again and again; compares with what was committed. |
| [`checks/crash_sweep.py`](reference/scripts/checks/README.md) |  | Cuts the log of a killed process at many points; compares indexes with tables. |
| [`checks/crash_sweep_alter.py`](reference/scripts/checks/README.md) |  | The same around `ALTER TABLE`. |
| [`checks/crash_sweep_constraints.py`](reference/scripts/checks/README.md) |  | The same around constraints and views. |
| [`checks/lock_protocol.py`](reference/scripts/checks/README.md) |  | Exhaustive model of the reader-slot protocol in the lock manager. |
| [`checks/unpinned_read_protocol.py`](reference/scripts/checks/README.md) |  | Exhaustive model of reading a page without a pin or a latch. |

### `cmake`

| File | Included by | Purpose |
|---|--:|---|
| [`SlateSanitizers.cmake`](reference/cmake/SlateSanitizers.cmake.md) |  | `slate_sanitizers` interface target: ASan, UBSan, TSan flags. |
| [`SlateWarnings.cmake`](reference/cmake/SlateWarnings.cmake.md) |  | `slate_warnings` interface target; `-Werror` only with `SLATE_CI`. |
| [`tsan.supp`](reference/cmake/tsan.supp.md) |  | One TSan suppression: lock-order reports inside `BPlusTree::StructureChange`. |

### `.github`

| File | Included by | Purpose |
|---|--:|---|
| [`workflows/ci.yml`](reference/.github/workflows/ci.yml.md) |  | CI on Linux: a matrix of four presets, plus a separate ThreadSanitizer job. |

### `docs`

Theory: [chapter 19](19_architecture_and_design_decisions.md).

| File | Included by | Purpose |
|---|--:|---|
| [`COMPLETENESS.md`](reference/docs/README.md) |  | Current status: what is supported, how it is checked, known limits. |
| [`adr/0001-macos-only.md`](reference/docs/README.md) |  | Decision (superseded): macOS only. |
| [`adr/0002-lru-k-default-replacement.md`](reference/docs/README.md) |  | Decision: LRU-K with K=2 by default; holds the before/after figures for the LRU-K optimisation. |
| [`adr/0003-catalog-in-system-tables.md`](reference/docs/README.md) |  | Decision: the catalog is stored in ordinary tables. |
| [`adr/0004-wal-lsn-conventions.md`](reference/docs/README.md) |  | Decision: start offsets and end offsets in the log, and the one predicate that waits. |
| [`adr/0005-linux-only.md`](reference/docs/README.md) |  | Decision (amended): Linux only. |
| [`adr/0006-cost-model.md`](reference/docs/README.md) |  | Decision: cost is counted in page reads. |
| [`adr/0007-posix-both-platforms.md`](reference/docs/README.md) |  | Decision: one POSIX file layer for Linux and macOS. |
| [`design/01-architecture.md`](reference/docs/README.md) |  | Plan: layers, error model, conventions. |
| [`design/02-storage-engine.md`](reference/docs/README.md) |  | Plan: file format, buffer pool, heap, B+ tree. |
| [`design/03-query-engine.md`](reference/docs/README.md) |  | Plan: parser, binder, optimiser, executor. |
| [`design/04-transactions-and-recovery.md`](reference/docs/README.md) |  | Plan: transactions, locks, log, ARIES (and MVCC, which was not built). |
| [`design/05-api-testing-performance.md`](reference/docs/README.md) |  | Plan: API, testing strategy, performance targets. |
| [`design/06-roadmap-and-reading.md`](reference/docs/README.md) |  | Plan: phases and reading list. |
| [`design/README.md`](reference/docs/README.md) |  | Index of the original plan. Says itself that parts were never built. |
| [`history/BUG-multirow-varchar.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “FIXED: multi-row INSERT corrupted the first VARCHAR column”. |
| [`history/PHASE10-STATUS.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Phase 10: the executor — SQL in, rows out”. |
| [`history/PHASE11-RANGES.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Range scans”. |
| [`history/PHASE11-STATUS.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Phase 11: indexes are actually used”. |
| [`history/PHASE5-PROVENANCE.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Phase 5 provenance note”. |
| [`history/PHASE7-STATUS.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Phase 7: COMPLETE — ARIES recovery, verified against real crashes”. |
| [`history/PHASE8-CONCURRENT-BTREE.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Concurrent B+ tree: steps one and two of three”. |
| [`history/PHASE8-STATUS.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Phase 8: concurrency control — lock manager landed”. |
| [`history/PHASE9-STATUS.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Phase 9: SQL front end — lexer, parser, binder”. |
| [`history/README.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “History”. |
| [`history/REVIEW-btree.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Review: B+ tree”. |
| [`history/REVIEW-lock-wiring.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Review: lock wiring in TableHeap”. |
| [`history/REVIEW-transaction-lifetime.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “A use-after-free that a passing test was hiding”. |
| [`history/SESSION-NOTE.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Note on provenance, 2026-08-01”. |
| [`history/audit-and-fixes.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Audit findings and fixes, up to 2026-12-28”. |
| [`history/benchmarks-phase2.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Buffer pool replacement policy comparison”. |
| [`history/benchmarks-phase3.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “Table heap throughput”. |
| [`history/benchmarks-phase5.md`](reference/docs/README.md) |  | Old note, kept as written and possibly out of date: “B+ tree benchmarks”. |

### `.idea`

| File | Included by | Purpose |
|---|--:|---|
| [`codeStyles/Project.xml`](reference/.idea/README.md) |  | IDE formatting settings (CLion). Not part of the build. |
| [`codeStyles/codeStyleConfig.xml`](reference/.idea/README.md) |  | Tells CLion to use the project style. Not part of the build. |
| [`editor.xml`](reference/.idea/README.md) |  | CLion inspection settings. Not part of the build. |
| [`misc.xml`](reference/.idea/README.md) |  | CLion project settings. Not part of the build. |
| [`modules.xml`](reference/.idea/README.md) |  | CLion module list. Not part of the build. |
| [`slate.iml`](reference/.idea/README.md) |  | CLion module file. Not part of the build. |
| [`vcs.xml`](reference/.idea/README.md) |  | CLion version-control mapping. Not part of the build. |

### `top level`

| File | Included by | Purpose |
|---|--:|---|
| [`.clang-format`](reference/.clang-format.md) |  | Formatting rules: Google style, 100 columns, `IncludeBlocks: Regroup`. |
| [`.gitignore`](reference/.gitignore.md) |  | Keeps build trees, `*.slate` databases, `.DS_Store` and per-user IDE state out of git. |
| [`CHANGELOG.md`](reference/README.md) |  | What changed in 1.0.0, 1.1.0, 1.2.0 and 1.2.1; primary evidence for why fixes were made. |
| [`CMakeLists.txt`](reference/CMakeLists.txt.md) |  | Top-level build: reads the version out of `config.h`, declares every option, adds the subdirectories. |
| [`CMakePresets.json`](reference/CMakePresets.json.md) |  | Named builds: debug, relwithdebinfo, release, asan, tsan, ci. |
| [`LICENSE`](reference/LICENSE.md) |  | MIT licence. |
| [`README.md`](reference/README.md) |  | Public introduction, component table, measured claims. |
