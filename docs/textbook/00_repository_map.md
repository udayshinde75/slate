# 0. Repository map

This chapter lists every tracked file in Slate 1.2.1 (commit `5093f42`), says what each is for, and shows how the modules depend on each other. The counts were measured, not estimated: files come from `git ls-files`, and types and functions from the compiler's own syntax tree (`clang -ast-dump=json`), with a declaration and its definition counted once. Types and functions defined inside other functions, including lambdas, are not counted separately. For tests, `tests/` shows no function count because a test is a macro; the [testing chapter](15_testing_and_correctness.md) lists the tests instead.

A file name that is a link goes to that file's page in the [reference](17_file_by_file_reference.md), which has the same folder structure as the repository.

## 0.1 Summary

| Directory | Files | Lines | Types | Functions |
|---|--:|--:|--:|--:|
| `include` | 3 | 457 | 10 | 82 |
| `src/api` | 2 | 467 | 5 | 29 |
| `src/engine` | 2 | 346 | 3 | 18 |
| `src/parser` | 8 | 2,798 | 62 | 81 |
| `src/planner` | 9 | 4,795 | 66 | 122 |
| `src/execution` | 9 | 3,979 | 36 | 169 |
| `src/catalog` | 4 | 1,356 | 11 | 69 |
| `src/concurrency` | 8 | 1,378 | 15 | 80 |
| `src/recovery` | 6 | 1,743 | 11 | 67 |
| `src/index` | 6 | 2,268 | 18 | 122 |
| `src/storage` | 17 | 3,213 | 27 | 193 |
| `src/buffer` | 15 | 1,615 | 25 | 133 |
| `src/common` | 15 | 1,866 | 10 | 115 |
| `src/CMakeLists.txt` | 1 | 151 | 0 | 0 |
| `tests` | 40 | 15,032 | 0 | 0 |
| `benchmarks` | 5 | 724 | 12 | 70 |
| `tools` | 3 | 544 | 2 | 46 |
| `examples` | 2 | 114 | 1 | 5 |
| `scripts` | 11 | 1,175 | 0 | 0 |
| `cmake` | 3 | 45 | 0 | 0 |
| `.github` | 1 | 24 | 0 | 0 |
| `docs` | 33 | 6,205 | 0 | 0 |
| `.idea` | 7 | 235 | 0 | 0 |
| `(top level)` | 7 | 606 | 0 | 0 |
| **Total** | **217** | **51,136** | **314** | **1,401** |

**Project-owned code** is everything under `include`, `src`, `tests`, `benchmarks`, `tools`, `examples`, `scripts` and `cmake`, plus the CMake files, the presets and the CI workflow.

**External code** is one library, GoogleTest 1.15.2, which `tests/CMakeLists.txt` downloads while configuring. It is not in the repository and is not documented here. The engine itself uses only the C++ standard library, POSIX, and compiler intrinsics for CRC32C.

**Not documented file by file**: `.idea/` (editor settings) and `docs/history/` (old notes that say themselves that they do not describe the present). They are listed below so that nothing is left out silently. Build output, `.DS_Store` and `.idea/workspace.xml` are ignored by git and are not part of the inventory.

## 0.2 Entry points

| What | Where |
|---|---|
| Library | `slate::Database::Open`, then `Database::Connect`, then `Connection::Execute` (`src/api/database.h`) |
| CMake target for other projects | `slate::slate` (`src/CMakeLists.txt`) |
| Interactive shell | `main` in `tools/slate-cli/main.cpp` |
| File inspector | `main` in `tools/slate-dump/main.cpp` |
| Demonstration | `main` in `examples/04_catalog_persistence.cpp` |
| Build | `CMakeLists.txt` with `CMakePresets.json` |
| Tests | `ctest --preset debug`; one executable per suite, declared in `tests/CMakeLists.txt` |
| CI | `.github/workflows/ci.yml` |
| Checks that are not part of CTest | `scripts/checks/*.py`, run by hand |

## 0.3 Module dependencies

The arrows are the `target_link_libraries` calls in `src/CMakeLists.txt`. Every module also depends on `slate_common`.

```mermaid
flowchart TD
  slate["slate<br/>api/"] --> execution["slate_execution<br/>execution/"]
  slate --> engine["slate_engine<br/>engine/"]
  execution --> planner["slate_planner<br/>planner/"]
  execution --> concurrency["slate_concurrency<br/>concurrency/"]
  planner --> parser["slate_parser<br/>parser/"]
  planner --> table["slate_table<br/>storage/table, catalog.cpp"]
  engine --> table
  engine --> recovery["slate_recovery<br/>recovery/"]
  engine --> concurrency
  engine --> index["slate_index<br/>index/"]
  concurrency --> table
  concurrency --> recovery
  index --> table
  index --> recovery
  table --> recovery
  table --> buffer["slate_buffer<br/>buffer/"]
  recovery --> buffer
  buffer --> storage["slate_storage<br/>storage/disk, page, tuple, schema.cpp"]
  storage --> common["slate_common<br/>common/"]
  parser --> common
```

Four things about this graph are easy to miss.

1. **Folders and libraries do not match exactly.** `catalog/` is split: `schema.cpp` belongs to `slate_storage`, because a tuple cannot be decoded without a schema, while `catalog.cpp` belongs to `slate_table`, because the catalog is itself stored in tables.
2. **By folder there is a cycle.** `storage/table` includes `catalog/schema.h`, and `catalog/catalog.h` includes `storage/table/table_heap.h`. There is no cycle between files, and none between libraries, since `catalog.cpp` and `table_heap.cpp` are in the same one.
3. **The compiler does not enforce the layering.** The comments in `src/CMakeLists.txt` and the README say that a module "physically cannot reach" through another module's dependencies. In fact every module is linked `PUBLIC`, and `slate_common` exports the whole of `src/` as an include directory, so any file can include any header. Only the warning flags are `PRIVATE`. A wrong include may still fail at link time, but nothing guarantees it. [Chapter 20](20_weaknesses_and_future_improvements.md) returns to this.
4. **`execution` uses `index` without linking it directly.** `executor.cpp` includes `index/b_plus_tree.h`, while `slate_execution` links only the planner and concurrency. It works because `slate` also links `slate_engine`, which brings in `slate_index`.

## 0.4 Architectural boundaries

| Boundary | Interface | What it keeps apart |
|---|---|---|
| Program and engine | `Database`, `Connection` | Callers never see a page, a lock or an LSN |
| SQL text and meaning | `ParseResult` (syntax tree) | The parser knows no catalog |
| Meaning and execution | `LogicalPlan`, `BoundExpression` | The executor resolves no names |
| Rows and pages | `TableHeap`, `BPlusTree` | Operators never touch page bytes |
| Pages and memory | `BufferPoolManager` and its guards | Access methods never read the file |
| Memory and the log | `LogFlushInterface` | The pool can honour the write-ahead rule without knowing the log |
| Heap and locks | `LockInterface` | The heap can ask for locks without knowing transactions |
| Page numbers and bytes | `DiskManager` | Nothing above it knows file offsets |
| Engine and operating system | `FileHandle` | One file makes the system calls for file I/O |

## 0.5 File inventory


### `include`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`include/slate/config.h`](reference/include/slate/config.h.md) | 74 |  |  | Version, page size, identifier types and invalid values. |
| [`include/slate/status.h`](reference/include/slate/status.h.md) | 181 | 4 | 47 | `Status`, `StatusCode`, `Result<T>`: the error model. |
| [`include/slate/value.h`](reference/include/slate/value.h.md) | 202 | 6 | 35 | `TypeId` and the 24-byte `Value`. |

### `src/api`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/api/database.cpp`](reference/src/api/database.cpp.md) | 318 |  | 20 | `Database` and `Connection`: open, connect, run a statement, commit, abort. |
| [`src/api/database.h`](reference/src/api/database.h.md) | 149 | 5 | 9 | The public API. |

### `src/engine`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/engine/engine.cpp`](reference/src/engine/engine.cpp.md) | 231 |  | 8 | Opens the stack, runs recovery, upgrades old files, closes. |
| [`src/engine/engine.h`](reference/src/engine/engine.h.md) | 115 | 3 | 10 | `Engine`: lifetime and start-up. |

### `src/parser`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/parser/ast/ast.h`](reference/src/parser/ast/ast.h.md) | 375 | 54 |  | Syntax tree nodes, allocated in an arena. |
| [`src/parser/ast_printer.cpp`](reference/src/parser/ast_printer.cpp.md) | 469 |  | 6 | Prints a syntax tree as S-expressions, for tests. |
| [`src/parser/lexer.cpp`](reference/src/parser/lexer.cpp.md) | 333 | 1 | 15 | Characters to tokens. |
| [`src/parser/lexer.h`](reference/src/parser/lexer.h.md) | 53 | 1 | 2 | `Lexer`. |
| [`src/parser/parse_expression.cpp`](reference/src/parser/parse_expression.cpp.md) | 531 | 1 | 12 | Pratt expression parser. |
| [`src/parser/parser.cpp`](reference/src/parser/parser.cpp.md) | 804 |  | 35 | Recursive-descent statement parser. |
| [`src/parser/parser.h`](reference/src/parser/parser.h.md) | 172 | 3 | 10 | `Parser` and `ParseResult`. |
| [`src/parser/token.h`](reference/src/parser/token.h.md) | 61 | 2 | 1 | `TokenType` and `Token`. |

### `src/planner`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/planner/binder.cpp`](reference/src/planner/binder.cpp.md) | 2604 |  | 55 | Names to columns, types, plan shape, access-path and join choice. |
| [`src/planner/binder.h`](reference/src/planner/binder.h.md) | 357 | 11 | 3 | `Binder`. |
| [`src/planner/binder_constraints.cpp`](reference/src/planner/binder_constraints.cpp.md) | 476 |  | 18 | Binding of CHECK, foreign keys and `ALTER TABLE` constraints. |
| [`src/planner/binder_window.cpp`](reference/src/planner/binder_window.cpp.md) | 208 | 1 | 6 | Binding of window functions. |
| [`src/planner/bound_expression.h`](reference/src/planner/bound_expression.h.md) | 151 | 19 |  | Expressions whose names and types are resolved. |
| [`src/planner/cost_model.cpp`](reference/src/planner/cost_model.cpp.md) | 116 |  | 5 | Page-read cost estimates. |
| [`src/planner/cost_model.h`](reference/src/planner/cost_model.h.md) | 99 | 3 | 2 | `CostModel`, `TableStats` and the constants. |
| [`src/planner/logical_plan.h`](reference/src/planner/logical_plan.h.md) | 331 | 32 | 28 | Plan nodes. |
| [`src/planner/plan_printer.cpp`](reference/src/planner/plan_printer.cpp.md) | 453 |  | 5 | `EXPLAIN` text. |

### `src/execution`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/execution/aggregate_state.h`](reference/src/execution/aggregate_state.h.md) | 128 | 1 | 6 | The running state of one aggregate function. |
| [`src/execution/executor.cpp`](reference/src/execution/executor.cpp.md) | 2469 | 22 | 114 | Every operator, `INSERT`/`UPDATE`/`DELETE`, constraint checks, DDL. |
| [`src/execution/executor.h`](reference/src/execution/executor.h.md) | 152 | 5 | 11 | `Executor`, `QueryResult`, `DdlChanges`, and the entry point for a plan. |
| [`src/execution/expression_evaluator.cpp`](reference/src/execution/expression_evaluator.cpp.md) | 493 |  | 14 | Evaluates a bound expression against a row. |
| [`src/execution/expression_evaluator.h`](reference/src/execution/expression_evaluator.h.md) | 116 | 5 | 3 | Interface of the evaluator. |
| [`src/execution/scalar_function.cpp`](reference/src/execution/scalar_function.cpp.md) | 253 |  | 8 | `UPPER`, `SUBSTR`, `ROUND` and the other scalar functions. |
| [`src/execution/scalar_function.h`](reference/src/execution/scalar_function.h.md) | 12 |  |  | Interface of the scalar functions. |
| [`src/execution/window_executor.cpp`](reference/src/execution/window_executor.cpp.md) | 341 | 3 | 13 | Window functions. |
| [`src/execution/window_executor.h`](reference/src/execution/window_executor.h.md) | 15 |  |  | Factory of the window operator. |

### `src/catalog`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/catalog/catalog.cpp`](reference/src/catalog/catalog.cpp.md) | 894 | 1 | 47 | Tables, columns, indexes, constraints and views, kept in system tables. |
| [`src/catalog/catalog.h`](reference/src/catalog/catalog.h.md) | 277 | 8 | 5 | `Catalog` and the structures describing tables, indexes, constraints, views. |
| [`src/catalog/schema.cpp`](reference/src/catalog/schema.cpp.md) | 99 |  | 4 | Column offsets and schema helpers. |
| [`src/catalog/schema.h`](reference/src/catalog/schema.h.md) | 86 | 2 | 13 | `Column` and `Schema`. |

### `src/concurrency`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/concurrency/lock_manager.cpp`](reference/src/concurrency/lock_manager.cpp.md) | 478 |  | 26 | Table locks, reader slots, deadlock detection. |
| [`src/concurrency/lock_manager.h`](reference/src/concurrency/lock_manager.h.md) | 198 | 5 | 4 | `LockManager`, lock modes, compatibility matrix. |
| [`src/concurrency/transaction.cpp`](reference/src/concurrency/transaction.cpp.md) | 87 |  | 6 | Transaction state helpers. |
| [`src/concurrency/transaction.h`](reference/src/concurrency/transaction.h.md) | 159 | 6 | 20 | `Transaction`, `IsolationLevel`, `TransactionState`. |
| [`src/concurrency/transaction_manager.cpp`](reference/src/concurrency/transaction_manager.cpp.md) | 224 |  | 9 | Begin, commit, abort, undo to a savepoint. |
| [`src/concurrency/transaction_manager.h`](reference/src/concurrency/transaction_manager.h.md) | 115 | 3 | 5 | `TransactionManager`. |
| [`src/concurrency/txn_lock_adapter.cpp`](reference/src/concurrency/txn_lock_adapter.cpp.md) | 65 |  | 7 | Turns the heap's lock requests into `LockManager` calls. |
| [`src/concurrency/txn_lock_adapter.h`](reference/src/concurrency/txn_lock_adapter.h.md) | 52 | 1 | 3 | `TxnLockAdapter`. |

### `src/recovery`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/recovery/log_manager.cpp`](reference/src/recovery/log_manager.cpp.md) | 371 |  | 16 | Append, group commit, flush, torn-tail trimming, reset. |
| [`src/recovery/log_manager.h`](reference/src/recovery/log_manager.h.md) | 168 | 3 | 9 | `LogManager`. |
| [`src/recovery/log_record.cpp`](reference/src/recovery/log_record.cpp.md) | 358 |  | 28 | Encoding, checksum and decoding of log records. |
| [`src/recovery/log_record.h`](reference/src/recovery/log_record.h.md) | 195 | 2 | 1 | `LogRecord`, record types, payload builders. |
| [`src/recovery/recovery_manager.cpp`](reference/src/recovery/recovery_manager.cpp.md) | 469 |  | 10 | Analysis, redo, undo. |
| [`src/recovery/recovery_manager.h`](reference/src/recovery/recovery_manager.h.md) | 182 | 6 | 3 | `RecoveryManager` and its result structures. |

### `src/index`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/index/b_plus_tree.cpp`](reference/src/index/b_plus_tree.cpp.md) | 1117 | 2 | 44 | Search, insert, split, remove, borrow, merge, scan, validate. |
| [`src/index/b_plus_tree.h`](reference/src/index/b_plus_tree.h.md) | 272 | 5 | 20 | `BPlusTree` and its iterator. |
| [`src/index/b_plus_tree_page.cpp`](reference/src/index/b_plus_tree_page.cpp.md) | 293 |  | 23 | Layout of leaf and internal pages. |
| [`src/index/b_plus_tree_page.h`](reference/src/index/b_plus_tree_page.h.md) | 169 | 7 | 18 | `BPlusTreePage` view over page bytes. |
| [`src/index/key_codec.cpp`](reference/src/index/key_codec.cpp.md) | 302 |  | 13 | Order-preserving encoding of SQL values. |
| [`src/index/key_codec.h`](reference/src/index/key_codec.h.md) | 115 | 4 | 4 | Interface of the key encoding. |

### `src/storage`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/storage/disk/database_header.cpp`](reference/src/storage/disk/database_header.cpp.md) | 115 |  | 3 | Encoding of the mirrored header. |
| [`src/storage/disk/database_header.h`](reference/src/storage/disk/database_header.h.md) | 79 | 3 | 3 | `DatabaseHeader`. |
| [`src/storage/disk/disk_manager.cpp`](reference/src/storage/disk/disk_manager.cpp.md) | 432 |  | 19 | Page I/O, allocation, free list, header writes. |
| [`src/storage/disk/disk_manager.h`](reference/src/storage/disk/disk_manager.h.md) | 150 | 3 | 8 | `DiskManager`. |
| [`src/storage/disk/fault_injection.cpp`](reference/src/storage/disk/fault_injection.cpp.md) | 38 |  | 3 | Test seam that makes the n-th write fail or tear. |
| [`src/storage/disk/fault_injection.h`](reference/src/storage/disk/fault_injection.h.md) | 47 | 2 |  | Interface of the seam. |
| [`src/storage/disk/file_handle.h`](reference/src/storage/disk/file_handle.h.md) | 107 | 3 | 6 | `FileHandle`: RAII file with positional I/O. |
| [`src/storage/disk/file_handle_posix.cpp`](reference/src/storage/disk/file_handle_posix.cpp.md) | 265 |  | 17 | The only file that makes system calls for file I/O. |
| [`src/storage/page/page_layout.cpp`](reference/src/storage/page/page_layout.cpp.md) | 103 |  | 8 | Page header, checksum, verification. |
| [`src/storage/page/page_layout.h`](reference/src/storage/page/page_layout.h.md) | 121 | 2 | 6 | `PageHeader`, `PageType`, little-endian helpers. |
| [`src/storage/page/slotted_page.cpp`](reference/src/storage/page/slotted_page.cpp.md) | 462 |  | 22 | Slot directory, insert, update, delete, compaction, redo. |
| [`src/storage/page/slotted_page.h`](reference/src/storage/page/slotted_page.h.md) | 169 | 3 | 11 | `SlottedPage` view over page bytes. |
| [`src/storage/table/lock_interface.h`](reference/src/storage/table/lock_interface.h.md) | 56 | 1 | 8 | What the heap needs from locking, without depending on it. |
| [`src/storage/table/table_heap.cpp`](reference/src/storage/table/table_heap.cpp.md) | 472 |  | 22 | Rows by RID, page chain, forwarding, scans, logging. |
| [`src/storage/table/table_heap.h`](reference/src/storage/table/table_heap.h.md) | 190 | 4 | 18 | `TableHeap` and its iterator. |
| [`src/storage/tuple/tuple.cpp`](reference/src/storage/tuple/tuple.cpp.md) | 260 |  | 14 | Row encoding. |
| [`src/storage/tuple/tuple.h`](reference/src/storage/tuple/tuple.h.md) | 147 | 6 | 25 | `Tuple`, `TupleView`, `RID`. |

### `src/buffer`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/buffer/buffer_pool_manager.cpp`](reference/src/buffer/buffer_pool_manager.cpp.md) | 535 |  | 35 | Fetch, load, evict, flush, unpinned reads, delayed frees. |
| [`src/buffer/buffer_pool_manager.h`](reference/src/buffer/buffer_pool_manager.h.md) | 217 | 6 | 13 | `BufferPoolManager`, `BufferPoolShard`, `AlignedSlab`, options and statistics. |
| [`src/buffer/frame.h`](reference/src/buffer/frame.h.md) | 66 | 2 | 4 | `Frame`: one slot of the pool, and its two locks. |
| [`src/buffer/log_flush_interface.h`](reference/src/buffer/log_flush_interface.h.md) | 26 | 1 | 3 | The two log operations the pool needs for the write-ahead rule. |
| [`src/buffer/page_guard.h`](reference/src/buffer/page_guard.h.md) | 153 | 3 | 38 | RAII pins and latches: `PageGuard`, `ReadPageGuard`, `WritePageGuard`. |
| [`src/buffer/read_marks.cpp`](reference/src/buffer/read_marks.cpp.md) | 65 | 2 | 4 | Per-thread marks naming the frame a thread reads without a pin. |
| [`src/buffer/read_marks.h`](reference/src/buffer/read_marks.h.md) | 27 | 1 | 1 | Interface of the marks. |
| [`src/buffer/replacer/clock_replacer.cpp`](reference/src/buffer/replacer/clock_replacer.cpp.md) | 56 |  | 5 | CLOCK (second chance). |
| [`src/buffer/replacer/clock_replacer.h`](reference/src/buffer/replacer/clock_replacer.h.md) | 41 | 2 | 2 | Interface of CLOCK. |
| [`src/buffer/replacer/lru_k_replacer.cpp`](reference/src/buffer/replacer/lru_k_replacer.cpp.md) | 141 |  | 7 | LRU-K with an ordered list of cold frames. |
| [`src/buffer/replacer/lru_k_replacer.h`](reference/src/buffer/replacer/lru_k_replacer.h.md) | 80 | 2 | 3 | Interface of LRU-K. |
| [`src/buffer/replacer/lru_replacer.cpp`](reference/src/buffer/replacer/lru_replacer.cpp.md) | 66 |  | 7 | LRU with an intrusive list. |
| [`src/buffer/replacer/lru_replacer.h`](reference/src/buffer/replacer/lru_replacer.h.md) | 49 | 2 | 2 | Interface of LRU. |
| [`src/buffer/replacer/replacer.cpp`](reference/src/buffer/replacer/replacer.cpp.md) | 30 |  | 2 | Policy names and the factory. |
| [`src/buffer/replacer/replacer.h`](reference/src/buffer/replacer/replacer.h.md) | 63 | 4 | 7 | `Replacer` interface, `AccessType`, `ReplacerPolicy`. |

### `src/common`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/common/arena.cpp`](reference/src/common/arena.cpp.md) | 76 |  | 5 | Bump allocator. |
| [`src/common/arena.h`](reference/src/common/arena.h.md) | 88 | 2 | 10 | `Arena` and its STL adaptor. |
| [`src/common/crc32c.cpp`](reference/src/common/crc32c.cpp.md) | 144 |  | 7 | CRC32C: scalar, SSE4.2 and ARMv8, chosen at run time. |
| [`src/common/crc32c.h`](reference/src/common/crc32c.h.md) | 41 | 1 | 2 | Interface of CRC32C. |
| [`src/common/decimal.cpp`](reference/src/common/decimal.cpp.md) | 438 | 2 | 38 | Exact decimal arithmetic on 128-bit integers. |
| [`src/common/decimal.h`](reference/src/common/decimal.h.md) | 72 | 1 | 3 | Interface of the decimal arithmetic. |
| [`src/common/foreign_key_action.h`](reference/src/common/foreign_key_action.h.md) | 11 | 1 |  | `ForeignKeyAction`, whose numbers are stored on disk. |
| [`src/common/macros.h`](reference/src/common/macros.h.md) | 81 |  |  | Three assertion tiers and the error-propagation macros. |
| [`src/common/stack_guard.cpp`](reference/src/common/stack_guard.cpp.md) | 54 | 1 | 5 | Finds out how much stack the current thread has left. |
| [`src/common/stack_guard.h`](reference/src/common/stack_guard.h.md) | 18 |  | 1 | Interface of the stack check. |
| [`src/common/status.cpp`](reference/src/common/status.cpp.md) | 95 |  | 8 | `Status` out-of-line parts, and the two functions that abort. |
| [`src/common/utf8.h`](reference/src/common/utf8.h.md) | 42 |  | 3 | Counting characters in UTF-8. |
| [`src/common/value.cpp`](reference/src/common/value.cpp.md) | 201 |  | 11 | Type names, comparison and printing of values. |
| [`src/common/value_cast.cpp`](reference/src/common/value_cast.cpp.md) | 439 |  | 22 | Conversions between SQL types, dates and number parsing. |
| [`src/common/value_cast.h`](reference/src/common/value_cast.h.md) | 66 | 2 |  | Interface of the conversions. |

### `src/CMakeLists.txt`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`src/CMakeLists.txt`](reference/src/CMakeLists.txt.md) | 151 |  |  | One static library per module; the link graph is the declared layering. |

### `tests`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| `tests/CMakeLists.txt` | 78 |  |  | Fetches GoogleTest 1.15.2 and declares one executable per suite. |
| `tests/data/format-version-2.db` | binary |  |  | A real database file of format 2, for the upgrade test. Binary. |
| [`tests/recovery/auto_recovery_test.cpp`](reference/tests/recovery/auto_recovery_test.cpp.md) | 235 |  |  | Kill a process, reopen, find the committed rows. |
| [`tests/recovery/crash_matrix_test.cpp`](reference/tests/recovery/crash_matrix_test.cpp.md) | 416 |  |  | Kill at many points; surviving state must be coherent. |
| [`tests/recovery/index_crash_test.cpp`](reference/tests/recovery/index_crash_test.cpp.md) | 461 |  |  | After a crash, heap and indexes must agree. |
| [`tests/stress/btree_concurrency_test.cpp`](reference/tests/stress/btree_concurrency_test.cpp.md) | 185 |  |  | Several threads on one tree. |
| [`tests/stress/crash_connections_test.cpp`](reference/tests/stress/crash_connections_test.cpp.md) | 699 |  |  | Thirteen connections, small cache, random kills. |
| [`tests/unit/api/constraints_test.cpp`](reference/tests/unit/api/constraints_test.cpp.md) | 474 |  |  | CHECK, foreign keys, views, format upgrade. |
| [`tests/unit/api/rollback_test.cpp`](reference/tests/unit/api/rollback_test.cpp.md) | 941 |  |  | After a rollback, table and indexes are as before. |
| [`tests/unit/api/sql_correctness_test.cpp`](reference/tests/unit/api/sql_correctness_test.cpp.md) | 1071 |  |  | Statements that used to be answered wrongly. |
| `tests/unit/api/sql_fixture.h` | 75 |  |  | Shared fixture: a database in its own directory. |
| [`tests/unit/api/window_test.cpp`](reference/tests/unit/api/window_test.cpp.md) | 149 |  |  | Window functions through SQL. |
| [`tests/unit/buffer/buffer_pool_test.cpp`](reference/tests/unit/buffer/buffer_pool_test.cpp.md) | 669 |  |  | Pool behaviour, including races while a page is written. |
| [`tests/unit/buffer/replacer_test.cpp`](reference/tests/unit/buffer/replacer_test.cpp.md) | 340 |  |  | One contract for all three policies, plus policy specifics. |
| [`tests/unit/catalog/catalog_test.cpp`](reference/tests/unit/catalog/catalog_test.cpp.md) | 454 |  |  | Bootstrap, persistence, DDL. |
| [`tests/unit/common/arena_test.cpp`](reference/tests/unit/common/arena_test.cpp.md) | 156 |  |  | Arena alignment, growth, reset. |
| [`tests/unit/common/crc32c_test.cpp`](reference/tests/unit/common/crc32c_test.cpp.md) | 119 |  |  | Published vectors; hardware against scalar. |
| [`tests/unit/common/status_test.cpp`](reference/tests/unit/common/status_test.cpp.md) | 172 |  |  | Status, Result and the macros. |
| [`tests/unit/concurrency/deadlock_test.cpp`](reference/tests/unit/concurrency/deadlock_test.cpp.md) | 201 |  |  | Deadlock detection and victims. |
| [`tests/unit/concurrency/isolation_test.cpp`](reference/tests/unit/concurrency/isolation_test.cpp.md) | 327 |  |  | Locks taken by the heap at each isolation level. |
| [`tests/unit/concurrency/lock_manager_test.cpp`](reference/tests/unit/concurrency/lock_manager_test.cpp.md) | 499 |  |  | Compatibility, upgrades, waiting, reader slots. |
| [`tests/unit/concurrency/transaction_manager_test.cpp`](reference/tests/unit/concurrency/transaction_manager_test.cpp.md) | 285 |  |  | Begin, commit, rollback against a real heap. |
| [`tests/unit/execution/executor_test.cpp`](reference/tests/unit/execution/executor_test.cpp.md) | 1568 |  |  | SQL in, rows out. |
| [`tests/unit/index/b_plus_tree_test.cpp`](reference/tests/unit/index/b_plus_tree_test.cpp.md) | 651 |  |  | Structure, splits, merges, scans, randomised model. |
| [`tests/unit/index/key_codec_test.cpp`](reference/tests/unit/index/key_codec_test.cpp.md) | 228 |  |  | Byte order equals SQL order. |
| [`tests/unit/parser/lexer_test.cpp`](reference/tests/unit/parser/lexer_test.cpp.md) | 224 |  |  | Tokens and their errors. |
| [`tests/unit/parser/parser_test.cpp`](reference/tests/unit/parser/parser_test.cpp.md) | 292 |  |  | Precedence and statement shapes as S-expressions. |
| [`tests/unit/planner/binder_test.cpp`](reference/tests/unit/planner/binder_test.cpp.md) | 399 |  |  | Binding errors and plan shapes. |
| [`tests/unit/planner/cost_model_test.cpp`](reference/tests/unit/planner/cost_model_test.cpp.md) | 114 |  |  | Plan decisions at several scales. |
| [`tests/unit/recovery/analysis_test.cpp`](reference/tests/unit/recovery/analysis_test.cpp.md) | 254 |  |  | Analysis on synthetic logs. |
| [`tests/unit/recovery/log_manager_test.cpp`](reference/tests/unit/recovery/log_manager_test.cpp.md) | 552 |  |  | Record codec, group commit, torn tails. |
| [`tests/unit/recovery/recovery_e2e_test.cpp`](reference/tests/unit/recovery/recovery_e2e_test.cpp.md) | 232 |  |  | Real heap, crash, analysis and redo. |
| [`tests/unit/recovery/redo_test.cpp`](reference/tests/unit/recovery/redo_test.cpp.md) | 247 |  |  | Redo on synthetic logs. |
| [`tests/unit/recovery/undo_test.cpp`](reference/tests/unit/recovery/undo_test.cpp.md) | 271 |  |  | Undo and compensation records. |
| [`tests/unit/storage/disk_manager_test.cpp`](reference/tests/unit/storage/disk_manager_test.cpp.md) | 518 |  |  | Allocation, free list, header mirroring, corruption. |
| [`tests/unit/storage/file_handle_test.cpp`](reference/tests/unit/storage/file_handle_test.cpp.md) | 238 |  |  | Positional I/O, short reads, locking. |
| [`tests/unit/storage/page_layout_test.cpp`](reference/tests/unit/storage/page_layout_test.cpp.md) | 141 |  |  | Header layout, sealing, verification. |
| [`tests/unit/storage/slotted_page_test.cpp`](reference/tests/unit/storage/slotted_page_test.cpp.md) | 342 |  |  | Slots, compaction, randomised model. |
| [`tests/unit/storage/table_heap_test.cpp`](reference/tests/unit/storage/table_heap_test.cpp.md) | 486 |  |  | Stable RIDs, forwarding, scans. |
| [`tests/unit/storage/tuple_test.cpp`](reference/tests/unit/storage/tuple_test.cpp.md) | 269 |  |  | Row encoding round trips. |

### `benchmarks`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| `benchmarks/CMakeLists.txt` | 11 |  |  | Four benchmark executables; built only with `SLATE_BUILD_BENCHMARKS`. |
| [`benchmarks/micro/btree_bench.cpp`](reference/benchmarks/micro/btree_bench.cpp.md) | 162 | 2 | 19 | B+ tree lookup latency against `std::map`; cost and benefit of the 90/10 rightmost split. |
| [`benchmarks/micro/btree_concurrency_bench.cpp`](reference/benchmarks/micro/btree_concurrency_bench.cpp.md) | 205 | 2 | 21 | Readers-only, writers-only and mixed throughput of one tree by thread count. |
| [`benchmarks/micro/replacer_bench.cpp`](reference/benchmarks/micro/replacer_bench.cpp.md) | 205 | 6 | 19 | Trace-driven hit rate and time per reference of LRU, CLOCK and LRU-K. |
| [`benchmarks/micro/table_heap_bench.cpp`](reference/benchmarks/micro/table_heap_bench.cpp.md) | 141 | 2 | 11 | Insert and scan throughput through heap, pool and disk manager. |

### `tools`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| `tools/CMakeLists.txt` | 5 |  |  | Builds `slate-dump` and `slate-cli`. |
| [`tools/slate-cli/main.cpp`](reference/tools/slate-cli/main.cpp.md) | 251 |  | 13 | Interactive SQL shell. |
| [`tools/slate-dump/main.cpp`](reference/tools/slate-dump/main.cpp.md) | 288 | 2 | 33 | Read-only inspector for database files. |

### `examples`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`examples/04_catalog_persistence.cpp`](reference/examples/04_catalog_persistence.cpp.md) | 112 | 1 | 5 | Two-process demonstration that a file describes itself. |
| `examples/CMakeLists.txt` | 2 |  |  | Builds `catalog_demo`. |

### `scripts`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| `scripts/checks/compare_decimals.py` | 63 |  |  | Differential test: DECIMAL arithmetic against Python's `decimal`. |
| `scripts/checks/compare_foreign_keys.py` | 103 |  |  | Differential test: foreign keys and CHECK against SQLite. |
| `scripts/checks/compare_queries.py` | 153 |  |  | Differential test: random SELECTs against SQLite. |
| `scripts/checks/compare_windows.py` | 134 |  |  | Differential test: window functions against SQLite. |
| `scripts/checks/compare_writes.py` | 135 |  |  | Differential test: random changes, rollbacks and reopens against SQLite. |
| `scripts/checks/crash_repeat.py` | 173 |  |  | Kills the same databases again and again; compares with what was committed. |
| `scripts/checks/crash_sweep.py` | 65 |  |  | Cuts the log of a killed process at many points; compares indexes with tables. |
| `scripts/checks/crash_sweep_alter.py` | 55 |  |  | The same around `ALTER TABLE`. |
| `scripts/checks/crash_sweep_constraints.py` | 120 |  |  | The same around constraints and views. |
| `scripts/checks/lock_protocol.py` | 88 |  |  | Exhaustive model of the reader-slot protocol in the lock manager. |
| `scripts/checks/unpinned_read_protocol.py` | 86 |  |  | Exhaustive model of reading a page without a pin or a latch. |

### `cmake`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`cmake/SlateSanitizers.cmake`](reference/cmake/SlateSanitizers.cmake.md) | 23 |  |  | `slate_sanitizers` interface target: ASan, UBSan, TSan flags. |
| [`cmake/SlateWarnings.cmake`](reference/cmake/SlateWarnings.cmake.md) | 14 |  |  | `slate_warnings` interface target; `-Werror` only with `SLATE_CI`. |
| [`cmake/tsan.supp`](reference/cmake/tsan.supp.md) | 8 |  |  | One TSan suppression: lock-order reports inside `BPlusTree::StructureChange`. |

### `.github`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`.github/workflows/ci.yml`](reference/.github/workflows/ci.yml.md) | 24 |  |  | CI on Linux: a matrix of four presets, plus a separate ThreadSanitizer job. |

### `docs`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| `docs/COMPLETENESS.md` | 85 |  |  | Current status: what is supported, how it is checked, known limits. |
| `docs/adr/0001-macos-only.md` | 68 |  |  | Decision (superseded): macOS only. |
| `docs/adr/0002-lru-k-default-replacement.md` | 74 |  |  | Decision: LRU-K with K=2 by default; holds the before/after figures for the LRU-K optimisation. |
| `docs/adr/0003-catalog-in-system-tables.md` | 58 |  |  | Decision: the catalog is stored in ordinary tables. |
| `docs/adr/0004-wal-lsn-conventions.md` | 66 |  |  | Decision: start offsets and end offsets in the log, and the one predicate that waits. |
| `docs/adr/0005-linux-only.md` | 61 |  |  | Decision (amended): Linux only. |
| `docs/adr/0006-cost-model.md` | 68 |  |  | Decision: cost is counted in page reads. |
| `docs/adr/0007-posix-both-platforms.md` | 68 |  |  | Decision: one POSIX file layer for Linux and macOS. |
| `docs/design/01-architecture.md` | 617 |  |  | Plan: layers, error model, conventions. |
| `docs/design/02-storage-engine.md` | 820 |  |  | Plan: file format, buffer pool, heap, B+ tree. |
| `docs/design/03-query-engine.md` | 553 |  |  | Plan: parser, binder, optimiser, executor. |
| `docs/design/04-transactions-and-recovery.md` | 549 |  |  | Plan: transactions, locks, log, ARIES (and MVCC, which was not built). |
| `docs/design/05-api-testing-performance.md` | 386 |  |  | Plan: API, testing strategy, performance targets. |
| `docs/design/06-roadmap-and-reading.md` | 430 |  |  | Plan: phases and reading list. |
| `docs/design/README.md` | 128 |  |  | Index of the original plan. Says itself that parts were never built. |
| `docs/history/BUG-multirow-varchar.md` | 95 |  |  | Old note, kept as written and possibly out of date: “FIXED: multi-row INSERT corrupted the first VARCHAR column”. |
| `docs/history/PHASE10-STATUS.md` | 166 |  |  | Old note, kept as written and possibly out of date: “Phase 10: the executor — SQL in, rows out”. |
| `docs/history/PHASE11-RANGES.md` | 66 |  |  | Old note, kept as written and possibly out of date: “Range scans”. |
| `docs/history/PHASE11-STATUS.md` | 183 |  |  | Old note, kept as written and possibly out of date: “Phase 11: indexes are actually used”. |
| `docs/history/PHASE5-PROVENANCE.md` | 75 |  |  | Old note, kept as written and possibly out of date: “Phase 5 provenance note”. |
| `docs/history/PHASE7-STATUS.md` | 268 |  |  | Old note, kept as written and possibly out of date: “Phase 7: COMPLETE — ARIES recovery, verified against real crashes”. |
| `docs/history/PHASE8-CONCURRENT-BTREE.md` | 152 |  |  | Old note, kept as written and possibly out of date: “Concurrent B+ tree: steps one and two of three”. |
| `docs/history/PHASE8-STATUS.md` | 127 |  |  | Old note, kept as written and possibly out of date: “Phase 8: concurrency control — lock manager landed”. |
| `docs/history/PHASE9-STATUS.md` | 168 |  |  | Old note, kept as written and possibly out of date: “Phase 9: SQL front end — lexer, parser, binder”. |
| `docs/history/README.md` | 13 |  |  | Old note, kept as written and possibly out of date: “History”. |
| `docs/history/REVIEW-btree.md` | 226 |  |  | Old note, kept as written and possibly out of date: “Review: B+ tree”. |
| `docs/history/REVIEW-lock-wiring.md` | 135 |  |  | Old note, kept as written and possibly out of date: “Review: lock wiring in TableHeap”. |
| `docs/history/REVIEW-transaction-lifetime.md` | 58 |  |  | Old note, kept as written and possibly out of date: “A use-after-free that a passing test was hiding”. |
| `docs/history/SESSION-NOTE.md` | 130 |  |  | Old note, kept as written and possibly out of date: “Note on provenance, 2026-08-01”. |
| `docs/history/audit-and-fixes.md` | 215 |  |  | Old note, kept as written and possibly out of date: “Audit findings and fixes, up to 2026-12-28”. |
| `docs/history/benchmarks-phase2.md` | 41 |  |  | Old note, kept as written and possibly out of date: “Buffer pool replacement policy comparison”. |
| `docs/history/benchmarks-phase3.md` | 32 |  |  | Old note, kept as written and possibly out of date: “Table heap throughput”. |
| `docs/history/benchmarks-phase5.md` | 24 |  |  | Old note, kept as written and possibly out of date: “B+ tree benchmarks”. |

### `.idea`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| `.idea/codeStyles/Project.xml` | 105 |  |  | IDE formatting settings (CLion). Not part of the build. |
| `.idea/codeStyles/codeStyleConfig.xml` | 5 |  |  | Tells CLion to use the project style. Not part of the build. |
| `.idea/editor.xml` | 101 |  |  | CLion inspection settings. Not part of the build. |
| `.idea/misc.xml` | 7 |  |  | CLion project settings. Not part of the build. |
| `.idea/modules.xml` | 8 |  |  | CLion module list. Not part of the build. |
| `.idea/slate.iml` | 2 |  |  | CLion module file. Not part of the build. |
| `.idea/vcs.xml` | 7 |  |  | CLion version-control mapping. Not part of the build. |

### `(top level)`

| File | Lines | Types | Functions | Purpose |
|---|--:|--:|--:|---|
| [`.clang-format`](reference/.clang-format.md) | 17 |  |  | Formatting rules: Google style, 100 columns, `IncludeBlocks: Regroup`. |
| [`.gitignore`](reference/.gitignore.md) | 9 |  |  | Keeps build trees, `*.slate` databases, `.DS_Store` and per-user IDE state out of git. |
| `CHANGELOG.md` | 116 |  |  | What changed in 1.0.0, 1.1.0, 1.2.0 and 1.2.1; primary evidence for why fixes were made. |
| [`CMakeLists.txt`](reference/CMakeLists.txt.md) | 64 |  |  | Top-level build: reads the version out of `config.h`, declares every option, adds the subdirectories. |
| [`CMakePresets.json`](reference/CMakePresets.json.md) | 134 |  |  | Named builds: debug, relwithdebinfo, release, asan, tsan, ci. |
| [`LICENSE`](reference/LICENSE.md) | 21 |  |  | MIT licence. |
| `README.md` | 245 |  |  | Public introduction, component table, measured claims. |

## 0.6 Directory tree

```text
.github/
  workflows/
    ci.yml
.idea/
  codeStyles/
    Project.xml
    codeStyleConfig.xml
  editor.xml
  misc.xml
  modules.xml
  slate.iml
  vcs.xml
benchmarks/
  micro/
    btree_bench.cpp
    btree_concurrency_bench.cpp
    replacer_bench.cpp
    table_heap_bench.cpp
  CMakeLists.txt
cmake/
  SlateSanitizers.cmake
  SlateWarnings.cmake
  tsan.supp
docs/
  adr/
    0001-macos-only.md
    0002-lru-k-default-replacement.md
    0003-catalog-in-system-tables.md
    0004-wal-lsn-conventions.md
    0005-linux-only.md
    0006-cost-model.md
    0007-posix-both-platforms.md
  design/
    01-architecture.md
    02-storage-engine.md
    03-query-engine.md
    04-transactions-and-recovery.md
    05-api-testing-performance.md
    06-roadmap-and-reading.md
    README.md
  history/
    BUG-multirow-varchar.md
    PHASE10-STATUS.md
    PHASE11-RANGES.md
    PHASE11-STATUS.md
    PHASE5-PROVENANCE.md
    PHASE7-STATUS.md
    PHASE8-CONCURRENT-BTREE.md
    PHASE8-STATUS.md
    PHASE9-STATUS.md
    README.md
    REVIEW-btree.md
    REVIEW-lock-wiring.md
    REVIEW-transaction-lifetime.md
    SESSION-NOTE.md
    audit-and-fixes.md
    benchmarks-phase2.md
    benchmarks-phase3.md
    benchmarks-phase5.md
  COMPLETENESS.md
examples/
  04_catalog_persistence.cpp
  CMakeLists.txt
include/
  slate/
    config.h
    status.h
    value.h
scripts/
  checks/
    compare_decimals.py
    compare_foreign_keys.py
    compare_queries.py
    compare_windows.py
    compare_writes.py
    crash_repeat.py
    crash_sweep.py
    crash_sweep_alter.py
    crash_sweep_constraints.py
    lock_protocol.py
    unpinned_read_protocol.py
src/
  api/
    database.cpp
    database.h
  buffer/
    replacer/
      clock_replacer.cpp
      clock_replacer.h
      lru_k_replacer.cpp
      lru_k_replacer.h
      lru_replacer.cpp
      lru_replacer.h
      replacer.cpp
      replacer.h
    buffer_pool_manager.cpp
    buffer_pool_manager.h
    frame.h
    log_flush_interface.h
    page_guard.h
    read_marks.cpp
    read_marks.h
  catalog/
    catalog.cpp
    catalog.h
    schema.cpp
    schema.h
  common/
    arena.cpp
    arena.h
    crc32c.cpp
    crc32c.h
    decimal.cpp
    decimal.h
    foreign_key_action.h
    macros.h
    stack_guard.cpp
    stack_guard.h
    status.cpp
    utf8.h
    value.cpp
    value_cast.cpp
    value_cast.h
  concurrency/
    lock_manager.cpp
    lock_manager.h
    transaction.cpp
    transaction.h
    transaction_manager.cpp
    transaction_manager.h
    txn_lock_adapter.cpp
    txn_lock_adapter.h
  engine/
    engine.cpp
    engine.h
  execution/
    aggregate_state.h
    executor.cpp
    executor.h
    expression_evaluator.cpp
    expression_evaluator.h
    scalar_function.cpp
    scalar_function.h
    window_executor.cpp
    window_executor.h
  index/
    b_plus_tree.cpp
    b_plus_tree.h
    b_plus_tree_page.cpp
    b_plus_tree_page.h
    key_codec.cpp
    key_codec.h
  parser/
    ast/
      ast.h
    ast_printer.cpp
    lexer.cpp
    lexer.h
    parse_expression.cpp
    parser.cpp
    parser.h
    token.h
  planner/
    binder.cpp
    binder.h
    binder_constraints.cpp
    binder_window.cpp
    bound_expression.h
    cost_model.cpp
    cost_model.h
    logical_plan.h
    plan_printer.cpp
  recovery/
    log_manager.cpp
    log_manager.h
    log_record.cpp
    log_record.h
    recovery_manager.cpp
    recovery_manager.h
  storage/
    disk/
      database_header.cpp
      database_header.h
      disk_manager.cpp
      disk_manager.h
      fault_injection.cpp
      fault_injection.h
      file_handle.h
      file_handle_posix.cpp
    page/
      page_layout.cpp
      page_layout.h
      slotted_page.cpp
      slotted_page.h
    table/
      lock_interface.h
      table_heap.cpp
      table_heap.h
    tuple/
      tuple.cpp
      tuple.h
  CMakeLists.txt
tests/
  data/
    format-version-2.db
  recovery/
    auto_recovery_test.cpp
    crash_matrix_test.cpp
    index_crash_test.cpp
  stress/
    btree_concurrency_test.cpp
    crash_connections_test.cpp
  unit/
    api/
      constraints_test.cpp
      rollback_test.cpp
      sql_correctness_test.cpp
      sql_fixture.h
      window_test.cpp
    buffer/
      buffer_pool_test.cpp
      replacer_test.cpp
    catalog/
      catalog_test.cpp
    common/
      arena_test.cpp
      crc32c_test.cpp
      status_test.cpp
    concurrency/
      deadlock_test.cpp
      isolation_test.cpp
      lock_manager_test.cpp
      transaction_manager_test.cpp
    execution/
      executor_test.cpp
    index/
      b_plus_tree_test.cpp
      key_codec_test.cpp
    parser/
      lexer_test.cpp
      parser_test.cpp
    planner/
      binder_test.cpp
      cost_model_test.cpp
    recovery/
      analysis_test.cpp
      log_manager_test.cpp
      recovery_e2e_test.cpp
      redo_test.cpp
      undo_test.cpp
    storage/
      disk_manager_test.cpp
      file_handle_test.cpp
      page_layout_test.cpp
      slotted_page_test.cpp
      table_heap_test.cpp
      tuple_test.cpp
  CMakeLists.txt
tools/
  slate-cli/
    main.cpp
  slate-dump/
    main.cpp
  CMakeLists.txt
.clang-format
.gitignore
CHANGELOG.md
CMakeLists.txt
CMakePresets.json
LICENSE
README.md
```

## 0.7 Areas that need the closest reading

These were chosen while making the inventory, from size, from the bug history in `CHANGELOG.md`, and from how much depends on them.

| Area | Why |
|---|---|
| `execution/executor.cpp` (2,469 lines) and `planner/binder.cpp` (2,604) | The largest files, each holding many responsibilities |
| `buffer/buffer_pool_manager.cpp` | The page-in-memory-twice bug was here; three ways to reach a page must agree |
| `concurrency/lock_manager.cpp` | Reader slots avoid the lock queue; the protocol has its own model checker |
| `index/b_plus_tree.cpp` | Structure changes, unpinned reads and logging meet here |
| `storage/page/slotted_page.cpp`, `storage/table/table_heap.cpp` | Redo needs room for rows that a rollback brings back; forwarding |
| `recovery/` | Everything else relies on it, and its failures leave a database that does not open |
| `catalog/catalog.cpp` | Read without a lock, on the strength of a rule kept elsewhere |

## 0.8 How coverage is tracked

[PROGRESS.md](PROGRESS.md) counts two things against this inventory: files that have a reference page, and functions that have an entry on one. Both are computed by `tools/check_book.py` in this folder, which also checks links and line references, so they can be repeated after the code changes.
