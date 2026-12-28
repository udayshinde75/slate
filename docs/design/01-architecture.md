# 01 — High-Level Architecture

## 1. The layer cake

Slate is strictly layered. A layer may call downward and may be called from above; **sideways calls between
peer modules are forbidden**, and upward calls are forbidden except through registered callbacks. This is
enforceable mechanically (see § 7, CMake target linkage) rather than by discipline alone.

```
┌──────────────────────────────────────────────────────────────────────────┐
│  L7  INTERFACE      slate-cli · embedded API (Database/Connection) · srv │
├──────────────────────────────────────────────────────────────────────────┤
│  L6  SQL FRONT END  Lexer → Parser → AST → Binder → LogicalPlan          │
├──────────────────────────────────────────────────────────────────────────┤
│  L5  OPTIMIZER      Rewrite rules · Cost model · Statistics · PhysPlan   │
├──────────────────────────────────────────────────────────────────────────┤
│  L4  EXECUTION      Volcano operators · Expression eval · Spill manager  │
├──────────────────────────────────────────────────────────────────────────┤
│  L3  ACCESS METHODS TableHeap · B-link tree index · Catalog · Iterators  │
├──────────────────────────────────────────────────────────────────────────┤
│  L2  TRANSACTIONS   TxnManager · LockManager · MVCC · LogManager/ARIES   │
├──────────────────────────────────────────────────────────────────────────┤
│  L1  BUFFER POOL    Page table · Replacer (LRU-K) · Latching · Flusher   │
├──────────────────────────────────────────────────────────────────────────┤
│  L0  PERSISTENCE    DiskManager · FileManager · Page · FSM · Checksums   │
├──────────────────────────────────────────────────────────────────────────┤
│  L-  COMMON         Status/Result · Types · Value · Arena · Config · Log │
└──────────────────────────────────────────────────────────────────────────┘
```

**The one deliberate layering violation** is L2↔L1 and L2↔L3: recovery and concurrency are inherently
cross-cutting. The buffer pool must consult the log manager before evicting a dirty page (WAL rule), and
access methods must call the transaction manager to acquire locks and write log records. This is handled
with **narrow, injected interfaces** rather than by relaxing the rule:

- `BufferPoolManager` holds a `LogManager*` and calls exactly one method on it: `GetFlushedLsn()`, plus
  `Flush(lsn)`. It knows nothing else about logging.
- `TableHeap`/`BPlusTree` hold a `TransactionContext*` and call `AcquireLock()`, `AppendLogRecord()`,
  `IsVisible()`. They know nothing about lock queues or log formats.

Write these dependency rules into `docs/adr/0002-layering.md` and back them with a CI check that greps
include graphs (`scripts/check_layering.py`).

---

## 2. Component diagram

```mermaid
graph TD
    subgraph L7[Interface]
        CLI[slate-cli]
        API["Embedded API<br/>Database · Connection · Statement"]
    end
    subgraph L6[SQL Front End]
        LEX[Lexer]
        PAR[Parser]
        AST[AST + Arena]
        BIND[Binder / Semantic Analyzer]
    end
    subgraph L5[Optimizer]
        LP[Logical Plan]
        RW[Rewrite Rules]
        COST[Cost Model + Stats]
        PP[Physical Plan]
    end
    subgraph L4[Execution]
        EXEC[ExecutionEngine]
        OPS[Operators]
        EXPR[Expression Evaluator]
    end
    subgraph L3[Access Methods]
        HEAP[TableHeap]
        IDX[BPlusTreeIndex]
        CAT[Catalog]
    end
    subgraph L2[Transactions]
        TM[TransactionManager]
        LM[LockManager]
        MVCC[VersionStore / VisibilityCheck]
        LOG[LogManager · WAL]
        REC[RecoveryManager · ARIES]
    end
    subgraph L1[Buffer]
        BPM[BufferPoolManager<br/>sharded]
        REP[Replacer: LRU / CLOCK / LRU-K]
    end
    subgraph L0[Persistence]
        DM[DiskManager]
        FSM[FreeSpaceMap]
        PG[Page + Checksum]
    end

    CLI --> API
    API --> LEX --> PAR --> AST --> BIND --> LP
    BIND -.reads schema.-> CAT
    LP --> RW --> COST --> PP --> EXEC
    COST -.reads stats.-> CAT
    EXEC --> OPS --> EXPR
    OPS --> HEAP
    OPS --> IDX
    OPS -.-> CAT
    HEAP --> BPM
    IDX --> BPM
    CAT --> HEAP
    HEAP -.locks + log.-> TM
    IDX -.latches + log.-> TM
    TM --> LM
    TM --> MVCC
    TM --> LOG
    REC --> LOG
    REC --> BPM
    LOG --> DM
    BPM --> REP
    BPM --> DM
    BPM -.WAL rule.-> LOG
    HEAP --> FSM
    FSM --> BPM
    DM --> PG
```

Solid arrows are ownership/primary calls; dotted arrows are the narrow cross-cutting interfaces.

---

## 3. Module dependency graph (link-time)

This is the CMake target graph. Nothing links against a target above it in this list.

```
slate-common     ← (nothing)
slate-storage    ← common
slate-buffer     ← common, storage
slate-recovery   ← common, storage, buffer
slate-concurrency← common, recovery
slate-index      ← common, storage, buffer, concurrency, recovery
slate-catalog    ← common, storage, buffer, index, concurrency
slate-execution  ← common, catalog, index, concurrency
slate-parser     ← common
slate-planner    ← common, parser, catalog
slate-optimizer  ← common, planner, catalog
slate-engine     ← everything above          (the facade / public API)
slate-cli        ← slate-engine, CLI11
```

**Why `slate-parser` depends only on `slate-common`:** the parser must be pure — text in, AST out, no catalog,
no I/O, no global state. That purity is what makes it fuzzable in isolation at 100k exec/s and what lets you
test 500 SQL strings in a millisecond. Name resolution belongs to the binder, which lives in `slate-planner`.
This split is the single most common design mistake in hobby database projects; do not merge them.

---

## 4. Data flow: the life of a query

```mermaid
sequenceDiagram
    participant U as User
    participant C as Connection
    participant P as Parser
    participant B as Binder
    participant O as Optimizer
    participant E as ExecutionEngine
    participant AM as TableHeap / Index
    participant BP as BufferPool
    participant D as DiskManager

    U->>C: Execute("SELECT name FROM t WHERE id = 42")
    C->>C: BeginTxn (implicit if not in explicit txn)
    C->>P: Parse(sql)
    P-->>C: SelectStatement (AST, arena-allocated)
    C->>B: Bind(ast, catalog)
    B->>B: resolve names, type-check, fold constants
    B-->>C: LogicalPlan(Projection→Filter→Get(t))
    C->>O: Optimize(logical)
    O->>O: predicate pushdown, index matching
    O->>O: cost alternatives via catalog statistics
    O-->>C: PhysicalPlan(Projection→IndexScan(t.pk_idx, id=42))
    C->>E: Execute(plan, txn)
    E->>AM: Init()
    E->>AM: Next()
    AM->>BP: FetchPage(root)
    BP->>D: ReadPage(root)   %% only on miss
    D-->>BP: bytes + checksum verify
    BP-->>AM: pinned Page*
    AM->>AM: descend B-link tree → leaf → RID
    AM->>BP: FetchPage(rid.page_id)
    AM->>AM: visibility check (MVCC snapshot)
    AM->>BP: UnpinPage(...)
    AM-->>E: Tuple
    E-->>C: ResultSet row
    C->>C: CommitTxn → LogManager.Commit → fsync (group commit)
    C-->>U: rows
```

### The life of an INSERT (the durability path)

```mermaid
sequenceDiagram
    participant E as InsertExecutor
    participant H as TableHeap
    participant F as FreeSpaceMap
    participant BP as BufferPool
    participant LM as LockManager
    participant LOG as LogManager
    participant D as DiskManager

    E->>H: InsertTuple(tuple, txn)
    H->>F: FindPageWithSpace(len)
    F-->>H: page_id (or ALLOCATE new)
    H->>BP: FetchPage(page_id) → pin
    H->>LM: AcquireExclusive(page/RID)
    H->>H: WLatch page
    H->>LOG: AppendRecord(INSERT, txn_id, rid, after-image)
    LOG-->>H: lsn
    Note over H,LOG: WAL discipline: log record is<br/>created BEFORE page mutation
    H->>H: write slot + tuple bytes; page.lsn = lsn; dirty = true
    H->>H: WUnlatch
    H->>F: UpdateFreeSpace(page_id, remaining)
    H->>BP: UnpinPage(page_id, dirty=true)
    Note over BP,D: page is NOT written yet (no-force)
    E->>LOG: on COMMIT → append COMMIT record, flush log up to commit lsn
    LOG->>D: write + F_FULLFSYNC / fdatasync / FlushFileBuffers
    Note over BP,D: dirty page written later by bgwriter,<br/>and only if page.lsn <= flushed_lsn (WAL rule)
```

Two invariants are visible here and they are the heart of ARIES:

- **WAL rule (steal):** a dirty page may be written to disk before the transaction commits, but *only* after
  the log record describing the change is on stable storage. Enforced by the buffer pool checking
  `page->lsn <= log_manager->GetFlushedLsn()` before every write.
- **Force-log-at-commit (no-force):** a transaction is durable once its COMMIT record is fsynced, even if its
  data pages are still only in memory. The data pages are recovered by REDO.

---

## 5. Folder structure

```
slate/
├── CMakeLists.txt                  # top-level: options, toolchain, subdirs
├── CMakePresets.json               # debug/release/asan/tsan/ubsan presets
├── README.md
├── LICENSE                          # Apache-2.0 or MIT — pick one, have one
├── .clang-format                    # enforced in CI
├── .clang-tidy
├── .github/workflows/ci.yml         # linux-gcc, linux-clang, macos-arm64, windows-msvc, + sanitizers
│
├── include/slate/                   # PUBLIC headers only — the API surface
│   ├── slate.h                      # single umbrella header for embedders
│   ├── database.h                   # Database, Options
│   ├── connection.h                 # Connection, Transaction
│   ├── statement.h                  # PreparedStatement, ResultSet, Row
│   ├── status.h                     # Status, StatusCode, Result<T>
│   ├── value.h                      # Value (tagged union), Type
│   └── config.h                     # compile-time constants, version
│
├── src/
│   ├── common/                      # L-  no dependencies
│   │   ├── status.cpp  arena.cpp  crc32c.cpp  bitmap.cpp
│   │   ├── logger.cpp  config.cpp  string_utils.cpp
│   │   └── internal/                # private headers for this module
│   ├── storage/                     # L0
│   │   ├── page/  page.h  page_guard.h  slotted_page.cpp  overflow_page.cpp
│   │   ├── disk/  disk_manager.cpp  file_handle_posix.cpp  file_handle_win32.cpp
│   │   ├── tuple/ tuple.cpp  record_layout.cpp  rid.h
│   │   └── fsm/   free_space_map.cpp
│   ├── buffer/                      # L1
│   │   ├── buffer_pool_manager.cpp  buffer_pool_shard.cpp  frame.h
│   │   └── replacer/  lru.cpp  clock.cpp  lru_k.cpp  replacer.h
│   ├── recovery/                    # L2a
│   │   ├── log_record.cpp  log_manager.cpp  log_buffer.cpp
│   │   ├── checkpoint_manager.cpp   recovery_manager.cpp
│   ├── concurrency/                 # L2b
│   │   ├── transaction.cpp  transaction_manager.cpp
│   │   ├── lock_manager.cpp  deadlock_detector.cpp
│   │   └── mvcc/  version_chain.cpp  snapshot.cpp  vacuum.cpp
│   ├── index/                       # L3a
│   │   ├── b_plus_tree.cpp  b_plus_tree_page.cpp
│   │   ├── internal_page.cpp  leaf_page.cpp  index_iterator.cpp
│   │   └── bulk_loader.cpp  key_codec.cpp
│   ├── storage/table/               # L3b
│   │   ├── table_heap.cpp  table_iterator.cpp
│   ├── catalog/                     # L3c
│   │   ├── catalog.cpp  schema.cpp  column.cpp
│   │   ├── table_info.cpp  index_info.cpp  constraint.cpp
│   │   └── statistics.cpp  histogram.cpp  hyperloglog.cpp
│   ├── parser/                      # L6a — pure
│   │   ├── lexer.cpp  token.cpp  keywords.cpp
│   │   ├── parser.cpp  parse_expression.cpp  parse_ddl.cpp  parse_dml.cpp
│   │   └── ast/  *.h  ast_printer.cpp
│   ├── planner/                     # L6b
│   │   ├── binder.cpp  bind_expression.cpp  bind_select.cpp
│   │   ├── expression/  column_ref.cpp  comparison.cpp  arithmetic.cpp  aggregate.cpp
│   │   └── logical/  logical_operator.cpp  logical_*.cpp
│   ├── optimizer/                   # L5
│   │   ├── optimizer.cpp  rule_engine.cpp
│   │   ├── rules/  predicate_pushdown.cpp  projection_pushdown.cpp
│   │   │           constant_folding.cpp  index_selection.cpp  join_reorder.cpp
│   │   ├── cost_model.cpp  cardinality_estimator.cpp
│   │   └── physical/  physical_operator.cpp  physical_*.cpp
│   ├── execution/                   # L4
│   │   ├── execution_engine.cpp  executor_context.cpp  executor_factory.cpp
│   │   ├── expressions/  expression_evaluator.cpp
│   │   └── operators/  seq_scan.cpp  index_scan.cpp  filter.cpp  projection.cpp
│   │                   nested_loop_join.cpp  hash_join.cpp  sort.cpp  external_sort.cpp
│   │                   aggregate.cpp  limit.cpp  topn.cpp  insert.cpp  update.cpp  delete.cpp
│   └── engine/                      # L7 — facade implementing include/slate/*
│       ├── database.cpp  connection.cpp  statement.cpp  result_set.cpp
│       └── background/  checkpointer.cpp  bgwriter.cpp  log_writer.cpp  vacuum_thread.cpp
│
├── tools/
│   ├── slate-cli/                   # interactive REPL (CLI11 + linenoise)
│   ├── slate-dump/                  # page/WAL inspector — invaluable for debugging
│   ├── slate-bench/                 # TPC-C-lite, YCSB-lite drivers
│   └── slate-fuzz/                  # libFuzzer entry points
│
├── tests/
│   ├── unit/          # mirrors src/ layout, one _test.cpp per source file
│   ├── integration/   # end-to-end through the public API
│   ├── sqllogic/      # sqllogictest-format .test files + runner
│   ├── recovery/      # fault-injection crash/restart matrix
│   ├── stress/        # multi-threaded torture tests
│   ├── fuzz/          # corpus + regression seeds
│   └── util/          # test fixtures, in-memory DiskManager, FaultInjector
│
├── benchmarks/
│   ├── micro/         # page ops, buffer pool, btree, latch contention
│   └── macro/         # tpcc.cpp, tpch.cpp, ycsb.cpp
│
├── examples/
│   ├── 01_embedded_hello.cpp
│   ├── 02_transactions.cpp
│   └── 03_custom_index.cpp
│
├── docs/
│   ├── design/        # ← these documents
│   ├── adr/           # architecture decision records, numbered
│   ├── internals/     # file-format spec, WAL record spec, catalog spec
│   └── diagrams/      # .mmd sources + rendered .svg
│
├── scripts/
│   ├── check_layering.py  format.sh  run_sanitizers.sh  gen_docs.sh
│   └── crash_test_loop.sh
└── third_party/       # git submodules or FetchContent: fmt, spdlog, CLI11, gtest, benchmark
```

**Notes on the structure that matter:**

- `include/slate/` contains *only* what an embedder needs. Everything else is in `src/` with headers next to
  sources. This makes the public API surface literally visible as a directory listing, and prevents the
  gradual leak of internals into the public contract.
- `tests/unit/` mirrors `src/` exactly. `src/index/b_plus_tree.cpp` ↔ `tests/unit/index/b_plus_tree_test.cpp`.
  No arguments about where a test goes.
- **`tools/slate-dump` is not optional.** A tool that pretty-prints a page's slot array, or decodes the WAL
  into human-readable records, will save you literal weeks. Build it in Phase 1 and extend it every phase.

---

## 6. Build system

### Top-level `CMakeLists.txt` skeleton

```cmake
cmake_minimum_required(VERSION 3.24)
project(slate VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)                 # -std=c++20, never -std=gnu++20
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)         # clangd / CLion

option(SLATE_BUILD_TESTS      "Build tests"       ON)
option(SLATE_BUILD_BENCHMARKS "Build benchmarks"  ON)
option(SLATE_BUILD_TOOLS      "Build CLI + tools" ON)
option(SLATE_ENABLE_ASAN      "AddressSanitizer"  OFF)
option(SLATE_ENABLE_TSAN      "ThreadSanitizer"   OFF)
option(SLATE_ENABLE_UBSAN     "UBSanitizer"       OFF)
option(SLATE_PAGE_SIZE        "Page size bytes"   8192)
option(SLATE_ENABLE_LLVM_JIT  "Experimental JIT"  OFF)

add_library(slate_warnings INTERFACE)
target_compile_options(slate_warnings INTERFACE
  $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Wall -Wextra -Wpedantic -Wshadow
     -Wnon-virtual-dtor -Wold-style-cast -Wcast-align -Woverloaded-virtual
     -Wconversion -Wsign-conversion -Wnull-dereference -Wdouble-promotion>
  $<$<CXX_COMPILER_ID:MSVC>:/W4 /permissive- /Zc:__cplusplus /EHsc>)
# Treat warnings as errors in CI only, so local exploration isn't miserable:
if(SLATE_CI)
  target_compile_options(slate_warnings INTERFACE
    $<$<CXX_COMPILER_ID:GNU,Clang,AppleClang>:-Werror> $<$<CXX_COMPILER_ID:MSVC>:/WX>)
endif()

include(FetchContent)
FetchContent_Declare(fmt GIT_REPOSITORY https://github.com/fmtlib/fmt.git GIT_TAG 10.2.1)
# ... spdlog, CLI11, googletest, benchmark
FetchContent_MakeAvailable(fmt spdlog CLI11 googletest benchmark)

add_subdirectory(src)
if(SLATE_BUILD_TESTS)      enable_testing(); add_subdirectory(tests)      endif()
if(SLATE_BUILD_BENCHMARKS) add_subdirectory(benchmarks)                   endif()
if(SLATE_BUILD_TOOLS)      add_subdirectory(tools)                        endif()
```

Each module is an `OBJECT` or `STATIC` library with explicit `target_link_libraries(... PUBLIC/PRIVATE ...)`.
**Use `PRIVATE` aggressively** — if `slate-buffer` links `slate-storage` as `PRIVATE`, then a source file in
`slate-index` physically cannot `#include` a storage header transitively. That's your layering check enforced
by the compiler, which beats a lint script.

### `CMakePresets.json` — the presets that matter

| Preset | Use |
|---|---|
| `debug` | `-O0 -g`, all assertions, `SLATE_DEBUG_INVARIANTS=ON` (expensive B-tree/page structure validation after every mutation) |
| `relwithdebinfo` | `-O2 -g` — the one you profile |
| `release` | `-O3 -DNDEBUG -flto` |
| `asan` / `ubsan` | debug + sanitizer, single-threaded tests |
| `tsan` | `-O1 -g -fsanitize=thread` — concurrency tests only |
| `fuzz` | clang + `-fsanitize=fuzzer,address` |

### Cross-platform file I/O

Abstract at exactly one place: `class FileHandle` in `src/storage/disk/`, with `file_handle_posix.cpp` and
`file_handle_win32.cpp`. Do **not** `#ifdef` inside `disk_manager.cpp`. The interface:

```cpp
class FileHandle {  // RAII; move-only; no copy
 public:
  static Result<FileHandle> Open(const std::filesystem::path&, OpenFlags);
  Status ReadAt (uint64_t offset, std::span<std::byte> dst) const;   // pread / ReadFile+OVERLAPPED
  Status WriteAt(uint64_t offset, std::span<const std::byte> src);   // pwrite / WriteFile+OVERLAPPED
  Status Sync(SyncMode);          // see below — this is the durability-critical one
  Status Preallocate(uint64_t size);
  Result<uint64_t> Size() const;
  ~FileHandle();                  // closes, never throws
};
```

Per-platform behaviours you must get right (details and rationale in
[04 § Durability primitives](04-transactions-and-recovery.md)):

| Concern | Linux | macOS (your dev box) | Windows |
|---|---|---|---|
| Positional read/write | `pread`/`pwrite` | `pread`/`pwrite` | `ReadFile`/`WriteFile` + `OVERLAPPED` offset |
| Durable sync | `fdatasync` | **`fcntl(fd, F_FULLFSYNC)`** — `fsync` is *not* sufficient | `FlushFileBuffers` |
| Cheap ordering barrier | — | `F_BARRIERFSYNC` | — |
| Bypass page cache | `O_DIRECT` (alignment rules) | `fcntl(fd, F_NOCACHE, 1)` | `FILE_FLAG_NO_BUFFERING` |
| Preallocate | `fallocate` | `F_PREALLOCATE` + `ftruncate` | `SetFileValidData` |
| Max path | — | — | use `std::filesystem::path` + `\\?\` prefix |

---

## 7. Coding conventions

Full version goes in `docs/CODING_GUIDELINES.md`. The load-bearing ones:

**Naming.** Google-ish: `PascalCase` types and functions, `snake_case` variables, `member_` trailing
underscore, `kConstant`, `SLATE_MACRO`. Files `snake_case.cpp`. Enforced by `.clang-format` and
`.clang-tidy` (`readability-identifier-naming`).

**Headers.** `#pragma once`. Include what you use. Forward-declare in headers; include in sources. No
`using namespace` at namespace scope in a header, ever.

**Ownership.** `std::unique_ptr` by default. `shared_ptr` only where lifetime is genuinely shared and
concurrent (`TableInfo` handed to executors). **Raw pointers mean non-owning observer** and are fine — a
codebase where every pointer is smart is a codebase paying atomic refcount traffic in its hot loop.

**RAII for everything with a paired operation.** This is the single highest-value convention in this project:

```cpp
// Pinning is paired with unpinning. Never write Unpin() by hand.
class PageGuard {                        // move-only
 public:
  PageGuard(BufferPoolManager* bpm, Page* page);
  ~PageGuard() { if (page_) bpm_->UnpinPage(page_->GetPageId(), is_dirty_); }
  PageGuard(PageGuard&&) noexcept;  PageGuard& operator=(PageGuard&&) noexcept;
  PageGuard(const PageGuard&) = delete;
  void MarkDirty() { is_dirty_ = true; }
  template <typename T> const T* As()   const { return reinterpret_cast<const T*>(page_->GetData()); }
  template <typename T> T*       AsMut()       { MarkDirty(); return reinterpret_cast<T*>(page_->GetData()); }
 private: BufferPoolManager* bpm_; Page* page_; bool is_dirty_ = false;
};
class ReadPageGuard  : public PageGuard { /* takes RLatch in ctor, releases in dtor */ };
class WritePageGuard : public PageGuard { /* takes WLatch in ctor, releases in dtor */ };
```

A leaked pin is a bug that manifests three hours later as "buffer pool exhausted, no evictable frame" with
no stack trace pointing at the culprit. `PageGuard` eliminates the entire bug class. Write it in Phase 2 and
never call `FetchPage`/`UnpinPage` directly again outside the buffer pool's own tests.

**No exceptions across module boundaries.** See § 8. Exceptions are reserved for `bad_alloc` and
programming errors; expected failures are `Status`.

**Concurrency vocabulary — be strict about it, because the literature is:**
- **Latch** = short-duration, protects an in-memory physical structure (a page, a hash bucket). Not
  transactional, not logged, not deadlock-detected (avoided by ordering).
- **Lock** = long-duration, protects a logical database object (a row, a table), held to end-of-transaction,
  deadlock-*detected*, managed by `LockManager`.
Naming a mutex `lock_` when it's a latch will confuse you at 2am. Use `latch_`.

**Latch ordering.** Document a global partial order and never violate it:
```
catalog_latch → table_latch → buffer_pool_shard_latch → page_latch → replacer_latch
log_manager_latch is a leaf: never acquire anything while holding it.
```
Never hold a buffer-pool latch across an I/O syscall (use an "in-flight" frame state + condvar instead).

**Assertions.** Three tiers:
- `SLATE_ASSERT(cond, msg)` — debug-only, cheap invariants.
- `SLATE_DEBUG_INVARIANT(...)` — expensive structural checks (full B-tree validation), only under
  `SLATE_DEBUG_INVARIANTS`.
- `SLATE_CHECK(cond, msg)` — **always on, even in release**. Use for corruption detection: bad checksum,
  impossible slot offset, LSN going backwards. A database must fail loudly on corruption rather than
  serving wrong data.

**C++20 features to actually use** (and the ones to avoid):
- ✅ `std::span` — everywhere a pointer+length is passed (page buffers, tuple data). Huge safety win.
- ✅ Concepts — constrain templates like `template <Comparable K> class BPlusTree`. Error messages become
  readable, which matters when the tree is templated on key type.
- ✅ `std::atomic_ref`, `std::latch`, `std::barrier`, `std::jthread` + `std::stop_token` — background threads
  become trivially cancellable, which fixes the classic "database won't shut down" bug.
- ✅ Designated initializers for the many option structs.
- ✅ `[[likely]]`/`[[unlikely]]`, `[[nodiscard]]` on every `Status`-returning function.
- ✅ `constexpr` page-layout arithmetic and `static_assert` on struct sizes.
- ⚠️ Ranges — fine in the planner/optimizer, avoid in per-tuple hot paths until you've benchmarked.
- ⚠️ Coroutines — genuinely interesting for async I/O and for the Volcano model, but they will complicate
  debugging enormously. Defer to Phase 15+, behind a flag.
- ❌ Modules — toolchain support across GCC/Clang/MSVC + CLion is still not worth the pain in 2026 for a
  project this size. Revisit later; note the decision in an ADR so it reads as a judgment, not an omission.

---

## 8. Error model

Get this right in Phase 0; changing it later touches every file.

```cpp
enum class StatusCode : uint16_t {
  kOk = 0,
  // user errors — expected, never exceptional
  kSyntaxError, kBindError, kTypeMismatch, kConstraintViolation, kNotFound, kAlreadyExists,
  kOutOfRange, kDivideByZero,
  // transactional — expected
  kTxnAborted, kDeadlock, kSerializationFailure, kLockTimeout,
  // resource — expected
  kBufferPoolFull, kOutOfMemory, kDiskFull, kTooManyConnections,
  // fatal — the database is not trustworthy
  kCorruption, kIoError, kNotImplemented, kInternalError,
};

class [[nodiscard]] Status {
 public:
  Status() = default;                                    // OK, and cheap: nullptr state
  static Status Ok();
  template <typename... Args>
  static Status Error(StatusCode, fmt::format_string<Args...>, Args&&...);
  bool ok() const noexcept { return state_ == nullptr; }
  StatusCode code() const noexcept;
  std::string_view message() const noexcept;
  bool IsFatal() const noexcept;                         // corruption/IO → shut the DB down
 private:
  std::unique_ptr<State> state_;   // nullptr == OK: zero allocation on the happy path
};

template <typename T> class [[nodiscard]] Result { /* Status-or-T; std::expected shape */ };
```

Use `std::expected` if you move to C++23 later; the `Result` API should be a drop-in match so the migration is
a typedef.

**Rules:**
1. `Status` for anything the *user* can cause. A syntax error is a normal Tuesday, not an exception.
2. Exceptions only for: `std::bad_alloc`, and `SLATE_CHECK` failures which throw `slate::FatalError` (or abort
   in embedded builds — make it a build option, since embedded users may compile with `-fno-exceptions`).
3. The **public API never lets an exception escape**. `Database::Execute` catches everything at the boundary
   and converts to `Status`. This is what lets you offer a stable C ABI later.
4. Macro for propagation, because you will write this 2,000 times:
   ```cpp
   #define SLATE_RETURN_IF_ERROR(expr) \
     do { if (::slate::Status s__ = (expr); !s__.ok()) return s__; } while (0)
   #define SLATE_ASSIGN_OR_RETURN(lhs, expr) /* ... */
   ```
5. **Fatal errors poison the `Database` object.** After a `kCorruption` or `kIoError`, every subsequent call
   returns the same status until reopen. Half-working databases corrupt data; dead ones don't.

---

## 9. Configuration

One `Options` struct, designated-initializer friendly, validated at `Database::Open`:

```cpp
struct Options {
  // storage
  uint32_t page_size          = 8192;         // compile-time default; file header wins on open
  uint64_t max_file_size      = 0;            // 0 = unlimited
  // buffer pool
  size_t   buffer_pool_bytes  = 256ull << 20;
  uint32_t buffer_pool_shards = 0;            // 0 = auto: next_pow2(hardware_concurrency)
  ReplacerPolicy replacer     = ReplacerPolicy::kLruK;
  uint32_t lru_k              = 2;
  // wal
  uint64_t log_buffer_bytes   = 16ull << 20;
  SyncMode sync_mode          = SyncMode::kFull;   // kFull | kBarrier | kNone(tests only)
  uint32_t group_commit_us    = 500;
  uint64_t checkpoint_interval_bytes = 64ull << 20;
  // concurrency
  IsolationLevel default_isolation = IsolationLevel::kSnapshot;
  uint32_t deadlock_detect_ms = 100;
  uint32_t lock_timeout_ms    = 10'000;
  // query
  uint64_t query_memory_bytes = 64ull << 20;   // per-query, before spilling
  bool     enable_optimizer   = true;          // off = trivial plans; invaluable for differential testing
};
```

That last flag is worth calling out: **being able to disable the optimizer** turns "my query returns wrong
rows" from a whole-system mystery into a two-line bisection — if the unoptimized plan is right and the
optimized one is wrong, the bug is in a rewrite rule. Build the flag on day one of Phase 9.
