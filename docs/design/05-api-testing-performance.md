# 05 — API Design, Testing Strategy, Performance

---

## 1. Public API

Two audiences: **embedders** (link the library, SQLite-shaped) and **internal consumers** (your own tools).
Only the first gets a stable contract.

### 1.1 The embedded API

```cpp
namespace slate {

class Database {
 public:
  static Result<std::unique_ptr<Database>> Open(const std::filesystem::path&, const Options& = {});
  ~Database();                                   // clean shutdown: checkpoint, flush, mark clean
  Result<Connection> Connect();
  Status Checkpoint();
  Status Backup(const std::filesystem::path& dst);         // online, consistent
  Statistics GetStatistics() const;
  Database(const Database&) = delete;
 private:
  std::unique_ptr<DatabaseImpl> impl_;           // pimpl: ABI stability + build-time insulation
};

class Connection {
 public:
  Result<ResultSet>         Query  (std::string_view sql);   // convenience: prepare+bind+execute
  Result<PreparedStatement> Prepare(std::string_view sql);
  Result<Transaction>       BeginTransaction(IsolationLevel = IsolationLevel::kSnapshot);
  Connection(Connection&&) noexcept;             // move-only
};

class Transaction {                              // RAII: destructor rolls back if not committed
 public:
  Status Commit();
  Status Rollback();
  ~Transaction();                                // ← rolls back on scope exit. Non-negotiable.
  Result<ResultSet> Query(std::string_view sql);
};

class PreparedStatement {
 public:
  Status Bind(int idx, const Value&);            // 1-based, matching SQL convention
  template <typename... Args> Status BindAll(Args&&...);
  Result<ResultSet> Execute();
  Status Reset();                                // rebind and re-execute without re-planning
  const Schema& ResultSchema() const;
};

class ResultSet {                                // lazy: pulls from the executor on demand
 public:
  class Iterator { /* input_iterator over Row */ };
  Iterator begin(); Iterator end();              // range-for works
  const Schema& schema() const;
  uint64_t rows_affected() const;                // for INSERT/UPDATE/DELETE
  Status status() const;                         // errors surface during iteration too
};

class Row {
 public:
  Value operator[](size_t col) const;
  Value operator[](std::string_view name) const;
  template <typename T> Result<T> Get(size_t col) const;    // typed, checked
  bool IsNull(size_t col) const;
};

}  // namespace slate
```

Usage should read like this — and if it doesn't, the API is wrong:

```cpp
auto db = slate::Database::Open("app.slate").value();
auto conn = db->Connect().value();

{
  auto txn = conn.BeginTransaction().value();
  auto stmt = conn.Prepare("INSERT INTO users (name, age) VALUES (?, ?)").value();
  stmt.BindAll("Ada", 36);
  SLATE_RETURN_IF_ERROR(stmt.Execute().status());
  SLATE_RETURN_IF_ERROR(txn.Commit());
}   // if Commit() wasn't called, the destructor rolls back

for (const auto& row : conn.Query("SELECT name, age FROM users WHERE age > 30").value()) {
  fmt::print("{} {}\n", row["name"].AsString(), row["age"].AsInt());
}
```

**Design decisions to defend:**
- **`Transaction`'s destructor rolls back.** The failure mode of "forgot to commit" should be a lost
  transaction, never a silently committed one. This is the C++ version of the RAII lock guard and it's the
  right default.
- **Pimpl on `Database` only.** It's the one type an embedder holds across a library version boundary. Pimpl
  on hot internal types would add an indirection for nothing.
- **`Result<T>` everywhere, never exceptions.** Lets embedders build with `-fno-exceptions` — which matters
  for the "embedded systems" goal in your requirements.
- **`ResultSet` is lazy and single-pass.** Materializing every result row defeats pipelining and makes
  `LIMIT 10` on a billion-row table allocate a billion rows. Provide `Materialize()` for callers who want a
  snapshot.

### 1.2 SOLID, concretely

Abstract, principled claims are cheap; here's where each principle actually earns its place:

- **Single responsibility.** `DiskManager` does bytes↔pages and nothing else — it doesn't know what a tuple is.
  `BufferPoolManager` caches pages and doesn't know what's in them. The test for this: can you unit-test the
  class with a mock of exactly one collaborator? If it needs four mocks, it has four responsibilities.
- **Open/closed.** New index types (hash index, later maybe LSM) implement `AccessMethod`; nothing in the
  executor changes. New optimizer rules implement `Rule` and get registered; `RuleEngine` doesn't change.
- **Liskov.** Every `Replacer` must satisfy the same contract, including edge cases: `Evict()` on an empty
  replacer returns `nullopt`, never a pinned frame. Enforce with a **shared typed test suite**
  (`TYPED_TEST_SUITE(ReplacerConformance, AllReplacers)`) so every implementation runs identical tests. This
  is how you make Liskov a compile-and-run check rather than a slogan.
- **Interface segregation.** The buffer pool needs `GetFlushedLsn()`/`Flush()` from the log manager, not the
  whole `LogManager`. Give it a two-method `LogFlushInterface`. Narrow interfaces are also trivially mockable.
- **Dependency inversion.** Everything takes its collaborators by interface pointer in the constructor. This
  is what makes `InMemoryDiskManager` and `FaultInjectingDiskManager` possible, which is what makes the entire
  test strategy below possible. **Constructor injection is not ceremony here; it is the single decision that
  makes the project testable.**

---

## 2. Testing strategy

Testing *is* the deliverable for a storage engine. Budget 40–50% of total effort. The layers:

### 2.1 Unit tests (GoogleTest)

Mirror `src/` one-to-one. Every module gets tested against mocks of the layer below.

Non-obvious ones that pay for themselves:
- **Page layout:** `static_assert` sizes; round-trip every type through encode/decode including boundary values
  (`INT64_MIN`, empty string, string with embedded nulls, NaN, ±0.0, ±inf).
- **Key codec:** for 10,000 random value pairs, assert `memcmp(encode(a), encode(b))` has the same sign as
  `Compare(a, b)`. This one property test validates the entire composite-index design.
- **Replacer conformance:** the typed suite above, run against LRU, CLOCK, and LRU-K.

### 2.2 Property-based / model-based tests

The highest bug-per-line-of-test-code ratio in the whole plan.

```cpp
// B+ tree vs. std::map — run 1e6 random ops, assert agreement after every one.
TEST(BPlusTree, ShadowModel) {
  std::map<int64_t, RID> model; BPlusTree tree(...);
  std::mt19937_64 rng(seed);   // ← print the seed on failure; reproducibility is everything
  for (int i = 0; i < 1'000'000; ++i) {
    switch (rng() % 4) {
      case 0: /* insert */  case 1: /* delete */  case 2: /* lookup */  case 3: /* range scan */
    }
    ASSERT_EQ(tree.ToVector(), ToVector(model));
    if (kDebugInvariants) ASSERT_TRUE(tree.Validate());
  }
}
```

Do the same for: slotted page vs. `vector<string>`, buffer pool vs. `map<PageId, Page>`, lock manager vs. a
simple serial model.

### 2.3 SQL logic tests

Adopt **sqllogictest format** — SQLite's, also used by DuckDB and CockroachDB. Text files of statements and
expected results:

```
statement ok
CREATE TABLE t (a INTEGER, b VARCHAR(32))

statement ok
INSERT INTO t VALUES (1, 'x'), (2, 'y'), (3, NULL)

query IT rowsort
SELECT a, b FROM t WHERE a > 1
----
2  y
3  NULL
```

Benefits: hundreds of tests with no C++ recompilation, and **you can import test suites written by others**
(SQLite ships tens of thousands of these). Write the runner in Phase 9 (~300 LOC).

### 2.4 Differential testing against SQLite

This is the technique that will find your subtle wrong-answer bugs, and it's cheap:

```
loop:
  generate a random schema + random data + a random SELECT (grammar-directed)
  run it against Slate AND against SQLite (in-memory, as a test-only dependency)
  normalize (sort rows, canonicalize floats/NULLs) and compare
  on mismatch: shrink the query to a minimal reproducer, save to tests/regression/
```

NULL handling, three-valued logic, type coercion, `ORDER BY` with NULLs, integer division, and aggregate
edge cases (`SUM` of an empty set is NULL, `COUNT(*)` is 0) are all places where your intuition will be wrong
and SQLite will be right. Automating the comparison finds these in minutes rather than months.

### 2.5 Fuzzing (libFuzzer)

| Target | Input | Assertion |
|---|---|---|
| `fuzz_lexer` / `fuzz_parser` | arbitrary bytes as SQL | never crashes, never hangs, never UB |
| `fuzz_page_decode` | arbitrary 8 KiB buffer | never crashes; either rejects or returns a consistent view |
| `fuzz_wal_decode` | arbitrary bytes as a WAL | recovery either rejects or produces a valid DB |
| `fuzz_key_codec` | arbitrary bytes | decode(encode(x)) == x; order preserved |
| `fuzz_sql_grammar` | structured (grammar-aware) | end-to-end execution doesn't crash |

The page and WAL decoders matter because **they parse untrusted input** — a corrupted or malicious file must
not turn into RCE. Handling that explicitly is a real security-engineering signal.

Run continuously; keep a corpus in the repo; add every crash as a regression seed.

### 2.6 Concurrency and stress testing

- **TSan build in CI**, running a dedicated concurrent test suite. Note again: on your M2 you also get real
  weak-memory-model failures, so run stress tests natively on ARM *and* on x86 CI.
- **Deterministic interleaving:** for the highest-value races (B+ tree split vs. concurrent read, lock upgrade
  vs. deadlock detection), inject `std::this_thread::yield()` at named points controlled by a test-only
  scheduler, so specific interleavings are reproducible rather than hoped-for.
- **Torture tests:** N threads doing random inserts/updates/deletes/scans for M minutes, then verify all
  invariants and that the data matches a shadow model.
- **Isolation-level checking:** record transaction histories and verify them against the isolation level's
  definition — either roll your own anomaly checker or use the ideas from **Elle** (Jepsen's checker). Being
  able to say "I verified snapshot isolation by checking for cycles in the dependency graph of recorded
  histories" is a standout claim.

### 2.7 Recovery testing

Covered in [04 § 7.3](04-transactions-and-recovery.md) — the exhaustive crash matrix. Also:
- Torn-page injection (write half a page, verify the checksum catches it).
- `fsync` failure injection (verify the database poisons itself rather than continuing).
- Kill -9 loop (`scripts/crash_test_loop.sh`): run a real workload, `kill -9` at random intervals, restart,
  verify. Run it for hours before every release tag.

### 2.8 Benchmarks (Google Benchmark)

**Micro** (`benchmarks/micro/`): page insert/scan, buffer pool hit/miss, replacer policies under a Zipfian
trace, B+ tree point lookup vs. `std::map` vs. `unordered_map`, latch contention vs. thread count, WAL append
throughput, key encoding.

**Macro** (`benchmarks/macro/`): TPC-C-lite (5 transaction types — the standard OLTP benchmark),
TPC-H-lite (a few analytic queries — exercises joins/aggregates/sorts), YCSB (read/write mixes at varying
Zipfian skew).

**Track them over time.** A CI job that stores results and fails on a >5% regression turns performance from a
vibe into an engineering property. Publishing a graph of throughput vs. thread count in your README is worth
more than any paragraph of prose about how fast it is.

### 2.9 Coverage & CI matrix

Target: >85% line coverage on `src/`, >95% on storage and recovery. Coverage is a floor, not a goal — 100%
coverage of untested *concurrency* is meaningless.

| Job | Platform | Config |
|---|---|---|
| linux-gcc / linux-clang | ubuntu-latest | Release + Debug, all tests |
| macos-arm64 | macos-14 (M-series) | Debug + Release — **your primary platform, and the weak-memory canary** |
| windows-msvc | windows-latest | Release |
| asan+ubsan | ubuntu | all tests |
| tsan | ubuntu + macos-arm64 | concurrency suite |
| coverage | ubuntu | llvm-cov → report |
| fuzz-smoke | ubuntu | 5 min per target |
| bench | ubuntu, pinned runner | regression check |

---

## 3. Performance

**Rule zero: no optimization without a profile and a benchmark that proves the win.** Every item below should
land as "measured X before, Y after."

### 3.1 Where the time actually goes

For a disk-oriented OLTP engine, in rough order:
1. I/O waits (fixed by the buffer pool, prefetching, group commit)
2. Latch contention (fixed by sharding and optimistic descent)
3. Cache misses (fixed by layout)
4. Virtual dispatch + allocation in the tuple path (fixed by batching and arenas)
5. Everything else

Profile before believing this ordering for *your* workload. On macOS use **Xcode Instruments** (Time Profiler,
and the System Trace instrument for I/O and locks); on Linux, `perf record`/`perf stat` for cache and branch
counters. `perf stat -e cache-misses,LLC-load-misses,branch-misses` on a scan benchmark tells you immediately
whether you're memory-bound.

### 3.2 Cache locality

- **Hot/cold splitting:** keep frame *metadata* in a separate array from frame *data*. An eviction scan then
  touches ~16 bytes/frame instead of pulling 8 KiB pages through L2.
- **Struct-of-arrays inside pages** where it helps: keeping the slot directory contiguous means a scan
  touching only slot metadata reads 4 bytes/tuple rather than a full tuple.
- **Prefetch** explicitly in B+ tree binary search (`__builtin_prefetch` both possible midpoints) and in
  sequential scans (issue reads for pages k+1..k+8).
- **Align** page buffers to the page size, frame metadata to `kCacheLineSize` (128 on Apple Silicon).
- **Branchless binary search** in nodes — conditional moves instead of unpredictable branches.

### 3.3 Memory management

- **Arena allocators** for AST, logical plan, physical plan, and per-query scratch. Allocate many, free once.
- **Slab/pool allocator** for fixed-size hot objects (`Tuple` headers, `LockRequest`, log records).
- **Small-string optimization** for `VARCHAR` values: inline ≤ 22 bytes in the `Value` union, heap otherwise.
  Most real string columns are short; this eliminates the majority of allocations in a string-heavy scan.
- **Reserve** every `vector` whose size you can estimate. Reallocation in a per-tuple loop is a top-5 profile
  entry in naive implementations.
- **Huge pages** for the buffer pool slab (`madvise(MADV_HUGEPAGE)`) — measurable TLB win at ≥256 MB.

### 3.4 Zero-copy

- Lexer tokens are `string_view` into the SQL buffer.
- `Value` for `VARCHAR` can be a `string_view` into a **pinned** page — very fast, and dangerous: the view
  dies when the page is unpinned. Rule: **a `Value` may borrow only within the lifetime of the executor's
  current `Next()` call**; anything stored beyond that (hash table keys, sort buffers) must copy. Encode this
  in the type system with a `BorrowedValue` vs. `OwnedValue` distinction rather than in a comment, or you will
  eventually chase a use-after-free through a hash join.
- `std::span` at every buffer boundary.
- Scatter/gather I/O (`preadv`/`pwritev`) to write multiple pages in one syscall.

### 3.5 SIMD

Genuinely useful in four places, and you have NEON on the M2:
1. **CRC32C** — hardware instruction on both ARM (`__crc32cd`) and x86 (`_mm_crc32_u64`).
2. **FSM scan** — compare 16 bytes at a time for "free space ≥ N."
3. **Vectorized filters** (Phase 14, with batched execution) — evaluate `col > const` over 1024 values into a
   bitmask.
4. **Memory comparison** for encoded keys — `memcmp` is already SIMD-optimized in libc; don't reinvent it.

Abstract behind `src/common/simd.h` with NEON/AVX2/scalar implementations selected at compile time and a
runtime dispatch on x86. **Always keep a scalar reference implementation and test the two against each other**
— SIMD bugs are miserable to find otherwise.

### 3.6 Batching

The single biggest structural win available after the basics: move from tuple-at-a-time to batch-at-a-time
(1024 tuples) in the executor. Amortizes virtual calls, enables SIMD, improves cache behaviour. Because the
`NextBatch` interface exists from Phase 10 (see 03 § 5.1), this is an incremental override per operator rather
than a rewrite — and each operator conversion is its own before/after benchmark.

### 3.7 The optimization catalogue, ordered by value/effort

| # | Optimization | Est. win | Effort |
|---|---|---|---|
| 1 | Buffer pool sharding | 3–8× multithreaded | S |
| 2 | Group commit | 10–100× write TPS | S |
| 3 | Optimistic B+ tree descent | 5–10× concurrent insert | M |
| 4 | Sequential prefetching | 2–4× scan | S |
| 5 | Index-only scans | 2–10× on covered queries | S |
| 6 | Batched (vectorized) execution | 3–10× analytical | L |
| 7 | Suffix truncation in the B-tree | 20–40% index size | S |
| 8 | 90/10 split for sequential keys | ~2× index density | S |
| 9 | Expression bytecode VM | 2–5× expression-heavy | M |
| 10 | Lock-free page table | 10–20% multithreaded | L |
| 11 | LLVM JIT | 1.5–3× over bytecode | XL |

Do 1, 2, 4, 5, 7, 8 (all "S") early — they're a weekend each and they're most of the total win. Item 11 is
where you stop unless you're specifically targeting a query-compilation role.

---

## 4. Documentation strategy

Documentation is part of the portfolio deliverable, not overhead. Four kinds, each with a distinct job:

1. **`README.md`** — the 60 seconds someone gives you. Must contain: one-paragraph description, an
   architecture diagram, a 10-line usage example, benchmark numbers **with a graph**, build instructions that
   work, and current feature status as a checklist. Most projects fail at exactly this file.
2. **`docs/design/`** — these documents, kept current.
3. **`docs/adr/`** — one file per significant decision:
   ```
   # ADR-0007: LRU-K as the default replacement policy
   ## Status  Accepted (2026-03-14)
   ## Context  Sequential scans evict the working set under LRU; measured 34% hit-rate loss on ...
   ## Decision  LRU-K with K=2 and a 200ms correlated reference period; CLOCK retained for ...
   ## Consequences  +34% hit rate on mixed workload; +16 bytes/frame; eviction O(log n) ...
   ## Alternatives considered  LRU (baseline), CLOCK (lower overhead but not scan-resistant), 2Q ...
   ```
   **Interviewers read ADRs.** They are the cheapest, densest evidence of engineering judgment you can produce,
   and they turn "I picked LRU-K" into "I measured three policies and here's the trade-off I took."
4. **`docs/internals/`** — the file format spec, WAL record spec, and grammar. Precise enough that someone
   else could write a compatible reader. Doxygen for API reference on the public headers only.

Consider also: a `docs/JOURNAL.md` with short dated entries about hard bugs and how you found them. It costs
ten minutes a week and it is an extraordinary interview asset — "tell me about a difficult bug" becomes a
question you have thirty specific answers to.
