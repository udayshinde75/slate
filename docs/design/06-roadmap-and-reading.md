# 06 — Roadmap, Patterns, Risks, Reading

---

## 1. Sequencing principle

The phases are ordered so that **every phase ends with something you can run, benchmark, and demo.** Not
"the buffer pool compiles" — "here is a benchmark showing LRU-K beating LRU by 34% on a Zipfian trace with a
scan interleaved." This matters for two reasons: motivation over an 18-month project, and the fact that a
half-finished project with impressive artifacts at each layer beats a "complete" one with nothing to show.

LOC estimates are implementation only (headers + sources), excluding tests. **Tests will roughly equal
implementation LOC** — budget for it. Effort assumes you're learning the material as you go, which is the
point.

---

## 2. Phases

### Phase 0 — Foundations
**Goal:** a repository that builds, tests, formats, and CIs on three platforms before any database code exists.

| | |
|---|---|
| **Features** | CMake skeleton + presets, `Status`/`Result`, `Value`/`TypeId`, `Arena`, CRC32C (with NEON/SSE4.2 dispatch), logging via spdlog, `Options`, GoogleTest + Benchmark wired, CI matrix, clang-format/tidy, `FileHandle` (POSIX + Win32) |
| **Complexity** | Low |
| **LOC** | ~2,000 |
| **Depends on** | — |
| **Risks** | Bikeshedding the error type for two weeks. Time-box it: pick the `Status`/`Result` design in [01 § 8] and move. |
| **Testing** | Unit tests for `Status`, `Arena`, CRC32C (against known vectors + a scalar reference), `FileHandle` round-trips. CI green on Linux/macOS/Windows. |
| **Demo** | `ctest` passing on three platforms. Unglamorous, and skipping it costs a month later. |

---

### Phase 1 — Disk manager & page
**Goal:** durable, checksummed, verifiable pages on disk.

| | |
|---|---|
| **Features** | File header (dual-copy with generations), `PageHeader`, page read/write with checksum + page-id verification, page allocation with free list, chunked file extension, `Sync(SyncMode)` with `F_FULLFSYNC`, `slate-dump` v1 (hexdump + header decode) |
| **Complexity** | Low–Medium |
| **LOC** | ~1,800 |
| **Depends on** | 0 |
| **Risks** | Getting `F_FULLFSYNC` wrong and not noticing for a year. Test it explicitly. Also: not reserving enough header space — reserve aggressively now. |
| **Testing** | Write/read/verify round-trips; corrupt a byte → checksum catches it; swap two pages' contents → page-id check catches it; alloc/free/realloc invariants; 1 GB file test. |
| **Demo** | `slate-dump mydb.slate --page 3` prints a decoded header. Benchmark: sequential vs. random page write throughput, with and without `F_FULLFSYNC` — a genuinely interesting graph on your M2. |

---

### Phase 2 — Buffer pool manager
**Goal:** the caching layer, sharded and correct, with three comparable replacement policies.

| | |
|---|---|
| **Features** | `Frame`, page table, `PageGuard`/`ReadPageGuard`/`WritePageGuard`, sharding, `Replacer` interface + LRU + CLOCK + LRU-K, pin counts, dirty tracking, `Loading` state + condvar, contiguous aligned slab, bgwriter, prefetch API, metrics |
| **Complexity** | Medium |
| **LOC** | ~2,500 |
| **Depends on** | 1 |
| **Risks** | **The highest-value phase to get right.** Latch-across-I/O and pin leaks are the two classic failures; `PageGuard` and the `Loading` state prevent both by construction. Don't skip sharding — retrofitting it means re-reasoning every latch. |
| **Testing** | Replacer conformance typed-test suite across all three policies; concurrent fetch/unpin stress under TSan; leak check (all pins released at teardown); eviction correctness with a shadow model; assert no eviction of pinned frames. |
| **Demo** | **Hit rate vs. pool size for LRU / CLOCK / LRU-K on uniform, Zipfian, and scan-interleaved traces.** This graph goes in your README and it's the first thing that makes the project look serious. |

---

### Phase 3 — Slotted pages, tuples, table heap
**Goal:** store and retrieve actual rows.

| | |
|---|---|
| **Features** | Slotted page (insert/get/update/delete/compact), `Slot` flags, `RID`, tuple encoding/decoding for all types, `Schema` with precomputed offsets, null bitmap, **`TupleHeader` with `xmin`/`xmax`/`next_ver` reserved**, forwarding pointers, overflow pages for large values, free space map, `TableHeap` + `TableIterator` with extents and prefetch |
| **Complexity** | Medium |
| **LOC** | ~3,200 |
| **Depends on** | 2 |
| **Risks** | Not reserving MVCC fields (costs a month in Phase 12). Multi-hop forwarding chains (enforce one hop). Off-by-ones in slot arithmetic — this is where fuzzing the page decoder earns its keep immediately. |
| **Testing** | Page fuzzing; slotted page vs. `vector<string>` shadow model; every type round-trip incl. boundary values; RID stability across update/compaction (the critical invariant); overflow chains up to 100 MB values; FSM accuracy after churn. |
| **Demo** | Insert 10M rows, sequentially scan them. Report rows/sec and MB/sec. Compare against a raw `fread` of the same file to see how much overhead you've added. |

---

### Phase 4 — Catalog
**Goal:** persistent schemas, and DDL that survives restart.

| | |
|---|---|
| **Features** | System tables (`slate_tables`/`columns`/`indexes`/`constraints`/`stats`), bootstrap of the system-table schemas, `Catalog` with name→oid maps, `TableInfo`/`IndexInfo`, `version_` counter, `CreateTable`/`DropTable` |
| **Complexity** | Medium |
| **LOC** | ~1,800 |
| **Depends on** | 3 |
| **Risks** | The bootstrap chicken-and-egg. Solve it by hard-coding the five system-table schemas as constants and putting their root page IDs in the file header. |
| **Testing** | Create tables, close, reopen, verify schemas identical; 1,000 tables; long names, unicode names; concurrent catalog reads under TSan. |
| **Demo** | Create a schema, close the process, reopen, and read it back. The first moment it feels like a database. |

---

### Phase 5 — B+ tree (single-threaded)
**Goal:** a correct index. No concurrency yet — correctness first.

| | |
|---|---|
| **Features** | Leaf/internal page layouts (**with `high_key` and `right_link` reserved**), binary search, insert with split, delete with borrow/merge, sibling chain, `IndexIterator` for range scans, `Validate()`, key codec (memcmp-comparable encoding for all types, composite, DESC, NULLs), unique enforcement, RID-suffix trick for non-unique, bulk loader, 90/10 split for sequential keys, suffix truncation |
| **Complexity** | **High** — the hardest single algorithm in the project |
| **LOC** | ~4,000 |
| **Depends on** | 2, 3 |
| **Risks** | Delete/merge is where everyone's tree breaks. Budget 2–3× your estimate. The leaf-copies-up / internal-pushes-up distinction is the #1 bug. |
| **Testing** | **The `std::map` shadow model with 1e6 random ops is non-negotiable** — it will find bugs nothing else does. `Validate()` after every mutation in debug. Key-codec order-preservation property test. Adversarial patterns: sequential asc, sequential desc, all-duplicates, delete-everything, insert-delete-insert. |
| **Demo** | Point lookup latency vs. `std::map` and `std::unordered_map`; index build time (one-at-a-time vs. bulk load); measured index density with and without the 90/10 split. |

---

### Phase 6 — Write-ahead logging
**Goal:** every change is logged before it's applied.

| | |
|---|---|
| **Features** | `LogRecord` types + serialization, LSN == byte offset, `prev_lsn` chains, double-buffered `LogManager`, log writer thread, group commit, page-LSN maintenance, **buffer pool enforces the WAL rule on eviction**, `slate-dump --wal` |
| **Complexity** | Medium–High |
| **LOC** | ~2,400 |
| **Depends on** | 2, 3, 5 |
| **Risks** | Forgetting to log something. Audit: every page mutation in the codebase must be preceded by an append. Make it structurally hard — route all mutations through a `WriteGuard` that takes an LSN. |
| **Testing** | Round-trip every record type; WAL decoder fuzzing; assert log ordering; assert no dirty page is written before its LSN is flushed (instrument the disk manager to check this in tests). |
| **Demo** | Group commit: TPS vs. `group_commit_us` and vs. concurrent client count. The knee in that curve is a great graph. |

---

### Phase 7 — ARIES recovery
**Goal:** survive a crash without losing committed data or keeping uncommitted data.

| | |
|---|---|
| **Features** | Fuzzy checkpointing (ATT + DPT), WAL truncation, analysis/redo/undo phases, CLRs with `undo_next_lsn`, redo-only SMO records, `clean_shutdown` flag, `FaultInjectingDiskManager`, the crash-matrix harness |
| **Complexity** | **High** |
| **LOC** | ~2,800 |
| **Depends on** | 6 |
| **Risks** | Recovery bugs are silent. The only defence is the exhaustive crash matrix; build the harness *first*, then the recovery code. Idempotence of redo (the page-LSN check) is the subtle part. |
| **Testing** | Crash at write N for every N; crash *during* recovery; torn pages; `fsync` failure; recovery-of-recovery; assert committed-present / uncommitted-absent / invariants-hold after each. `kill -9` loop for hours. |
| **Demo** | A script that runs a workload, kills the process at a random point 1,000 times, and reports zero violations. **This is the single most credible artifact in the project.** |

---

### Phase 8 — Concurrency control
**Goal:** multiple threads, correctly.

| | |
|---|---|
| **Features** | `Transaction`/`TransactionManager`, hierarchical `LockManager` (IS/IX/S/SIX/X) with FIFO queues, rigorous 2PL, isolation levels via lock discipline, deadlock detector with deterministic victim selection, lock timeouts, **concurrent B+ tree**: latch crabbing → optimistic descent → B-link, latch-order assertion stack |
| **Complexity** | **Very High** |
| **LOC** | ~4,200 |
| **Depends on** | 5, 7 |
| **Risks** | The phase most likely to produce heisenbugs. Mitigations: TSan on every test, deterministic interleaving injection, and running stress tests natively on your M2 (weak memory model = free race detection). Lock upgrades are a deadlock factory — cap at one pending upgrade per queue. |
| **Testing** | Lock matrix exhaustively; deadlock construction and detection; starvation (readers vs. one writer); concurrent B+ tree torture with shadow model; TSan clean; anomaly tests per isolation level (dirty read, non-repeatable read, phantom). |
| **Demo** | Throughput vs. thread count, before and after optimistic descent. A 5–10× line on that chart is a genuinely strong result. |

---

### Phase 9 — SQL lexer & parser
**Goal:** text in, AST out.

| | |
|---|---|
| **Features** | Lexer with position tracking, keyword table, Pratt expression parser, recursive-descent statements (SELECT/INSERT/UPDATE/DELETE/CREATE TABLE/DROP/CREATE INDEX/BEGIN/COMMIT/ROLLBACK/EXPLAIN), AST hierarchy in an arena, `ast_printer`, error messages with carets and did-you-mean, grammar in `docs/internals/grammar.ebnf` |
| **Complexity** | Medium (a pleasant phase after 7–8) |
| **LOC** | ~4,000 |
| **Depends on** | 0 |
| **Risks** | Low. Scope creep into exotic SQL is the only real one — hold the line at the documented grammar. |
| **Testing** | Golden tests (SQL → S-expression); fuzz the lexer and parser to zero crashes; error-message quality tests; `parse(print(parse(sql))) == parse(sql)` round-trip property. |
| **Demo** | `slate-cli --explain-ast "SELECT ..."`. Fully independent of everything else, so this is a good phase to do when the concurrency work has beaten you up. |

---

### Phase 10 — Binder, planner, executor (the first end-to-end query)
**Goal:** `SELECT name FROM users WHERE age > 30` actually returns rows.

| | |
|---|---|
| **Features** | Binder (scopes, name resolution, type checking + casts, constant folding, star expansion), bound expressions with **three-valued logic**, logical operators, trivial physical planner, `Executor` interface with `Next` and default `NextBatch`, SeqScan/Filter/Projection/Limit/Values/Insert/Update/Delete, `MemoryTracker`, public API (`Database`/`Connection`/`Transaction`/`ResultSet`), `slate-cli` REPL, sqllogictest runner |
| **Complexity** | High (broad rather than deep) |
| **LOC** | ~5,000 |
| **Depends on** | 4, 8, 9 |
| **Risks** | Three-valued logic. It is subtly wrong in almost every hobby implementation. Write the truth tables once, test them exhaustively, and start differential testing against SQLite the day this phase compiles. |
| **Testing** | sqllogictest suite; NULL semantics exhaustively; differential vs. SQLite; end-to-end integration through the public API; transactional DML with rollback. |
| **Demo** | **A working SQL shell.** This is the phase where the project becomes showable to non-specialists. |

---

### Phase 11 — Joins, aggregation, sorting, index access paths
**Goal:** real queries.

| | |
|---|---|
| **Features** | IndexScan + index-only scan, NestedLoopJoin (+ block), NestedIndexJoin, HashJoin, Sort + ExternalSort (loser-tree k-way merge), TopN, HashAggregate (COUNT/SUM/MIN/MAX/AVG), SortAggregate, Distinct, GROUP BY/HAVING, ORDER BY/LIMIT/OFFSET, LEFT/RIGHT/FULL OUTER JOIN, heuristic optimizer (predicate/projection pushdown, constant folding, limit pushdown, index matching), `EXPLAIN` |
| **Complexity** | High |
| **LOC** | ~5,200 |
| **Depends on** | 10 |
| **Risks** | Outer-join NULL semantics and NULL join keys are bug farms. Memory blowup in hash join and sort if the `MemoryTracker` isn't wired in from the start. |
| **Testing** | TPC-H-lite queries; join correctness against SQLite for every join type incl. NULL-heavy data; external sort with inputs 10× the memory budget; aggregate edge cases (empty groups, all-NULL, `SUM` overflow). |
| **Demo** | Run a handful of TPC-H queries and show `EXPLAIN` output. **At this point the project is portfolio-ready** — everything after is depth, and depth is optional depending on your target roles. |

---

### Phase 12 — MVCC & snapshot isolation
**Goal:** readers don't block writers.

| | |
|---|---|
| **Features** | Activate `xmin`/`xmax`/version chains, `Snapshot` + visibility rules, append-only N2O version storage, write-conflict detection (first-updater-wins), READ COMMITTED + REPEATABLE READ + SNAPSHOT via snapshot timing, vacuum thread with oldest-active-`xmin` computation, `SELECT ... FOR UPDATE` |
| **Complexity** | **Very High** |
| **LOC** | ~4,000 |
| **Depends on** | 8, 11 |
| **Risks** | Version-chain bugs are subtle and data-losing. Vacuum races with readers. Long transactions blocking GC (document it; add metrics; it's a known property of every MVCC system, not a bug). |
| **Testing** | Visibility rules exhaustively (a table of snapshot × version-state cases); anomaly tests (should *not* see dirty/non-repeatable/phantom); write-skew test that **documents** SI permitting it; vacuum-under-concurrent-read stress; recovery with version chains. |
| **Demo** | Read throughput under a heavy concurrent write load, MVCC vs. 2PL. The difference is dramatic and is the entire argument for MVCC. |

---

### Phase 13 — Cost-based optimization
**Goal:** the planner picks good plans instead of obvious ones.

| | |
|---|---|
| **Features** | `ANALYZE` with reservoir sampling, HyperLogLog NDV, equi-depth histograms, MCV lists, correlation/clustering factor, cost model, selectivity/cardinality estimation, System-R DP join ordering with interesting orders, greedy fallback above ~10 relations, `EXPLAIN ANALYZE` with estimated-vs-actual rows |
| **Complexity** | High |
| **LOC** | ~4,000 |
| **Depends on** | 11 |
| **Risks** | Estimation error compounding through join trees. Don't chase perfection — instrument instead, so the errors are *visible*. Regressions where the "optimized" plan is slower: keep `enable_optimizer=false` for bisection. |
| **Testing** | Plan-shape golden tests; estimation accuracy on known distributions; assert optimized and unoptimized plans return identical results on the full sqllogictest suite (a very strong invariant); optimizer must not time out on 15-way joins. |
| **Demo** | Query runtime with the optimizer on vs. off, across a TPC-H-lite suite. Plus an honest "here's where my cardinality estimator is worst and why" section — that self-awareness reads extremely well. |

---

### Phase 14 — SQL surface & constraints
**Goal:** the feature set people expect.

| | |
|---|---|
| **Features** | Subqueries (scalar, `IN`, `EXISTS`, correlated) + decorrelation to semi/anti-joins, views, foreign keys with referential actions, CHECK/DEFAULT/NOT NULL enforcement, `CASE`, `LIKE`, `IN`, `BETWEEN`, `CAST`, string/math/date builtins, `DECIMAL`, prepared-statement plan cache with catalog-version invalidation, hash-join and aggregate spilling |
| **Complexity** | Medium–High |
| **LOC** | ~4,200 |
| **Depends on** | 13 |
| **Risks** | Decorrelation is genuinely hard; correlated subqueries executed naively are catastrophically slow but *correct* — ship correct first, decorrelate second. FK deadlocks from lock-ordering between parent and child. |
| **Testing** | Heavy differential testing vs. SQLite (this is where semantics get subtle); FK cascade tests; spill tests with tiny memory budgets; plan-cache invalidation across DDL. |
| **Demo** | Run a real application schema (e.g. a small web app's) end to end. |

---

### Phase 15 — Performance engineering
**Goal:** turn a correct engine into a fast one, with numbers.

| | |
|---|---|
| **Features** | Vectorized `NextBatch` for scan/filter/projection/hash-probe with selection vectors, SIMD predicate evaluation (NEON + AVX2 + scalar reference), expression bytecode VM, slab allocators, lock-free page table, morsel-driven intra-query parallelism, prefetch tuning, PGO build |
| **Complexity** | High |
| **LOC** | ~3,500 |
| **Depends on** | 13 |
| **Risks** | Optimizing without profiling. Every item needs a before/after. SIMD divergence from the scalar path — test them against each other on random inputs. |
| **Testing** | All existing tests must still pass (that's the point); SIMD vs. scalar equivalence; parallel execution determinism for ordered queries; benchmark regression gates in CI. |
| **Demo** | A README table: throughput per optimization, cumulative. This is the section that says "systems engineer." |

---

### Phase 16 — Production hardening
**Goal:** something someone could actually deploy.

| | |
|---|---|
| **Features** | Online backup + point-in-time restore from WAL, `VACUUM FULL`, CSV/JSON import-export, metrics endpoint, structured query/error/slow-query logs, connection pooling, a wire-protocol server (**consider PostgreSQL wire protocol** — it buys you psql, DBeaver, and every existing driver for maybe 3k LOC), SSI for true serializability, documentation site |
| **Complexity** | Medium–High |
| **LOC** | ~3,500+ |
| **Depends on** | 14 |
| **Risks** | Unbounded scope. Pick two or three items, not all of them. |
| **Testing** | Backup/restore correctness under concurrent writes; long-running soak tests (72h); resource-exhaustion behaviour (disk full, memory exhausted, too many connections). |
| **Demo** | `psql -h localhost -p 5433` connecting to your database. If you do one thing in this phase, do that one — it is a spectacular demo for about 3k LOC of work. |

---

### Totals and honest calendar estimates

| Phases | Cumulative LOC (impl) | State |
|---|---|---|
| 0–5 | ~15,300 | A storage engine with indexes. No SQL. |
| 0–8 | ~24,700 | Durable, crash-safe, concurrent storage engine. |
| 0–11 | ~38,900 | **A real database. Portfolio-ready.** |
| 0–13 | ~46,900 | With MVCC and a cost-based optimizer. Genuinely impressive. |
| 0–16 | ~58,100 | Deployable. |

Doubling for tests: **~115,000 LOC total** for the full plan.

Calendar, at ~15 focused hours/week and learning as you go: Phases 0–5 ≈ 4–6 months; 0–8 ≈ 8–11 months;
0–11 ≈ 12–16 months; 0–16 ≈ 24–30 months. These are honest numbers, and the honest advice attached to them is:
**Phase 11 is the natural stopping point for portfolio purposes.** Everything past it should be chosen
deliberately based on the roles you're targeting — MVCC and the optimizer (12–13) if you want database
companies specifically; performance (15) if you want systems/HFT-adjacent roles; the wire protocol (16) if you
want the demo that impresses generalists.

Better than finishing all 16 phases: finish 11, then go **deep and measured** on two of the later ones and
write them up properly.

---

## 3. Design patterns used

Listing patterns is only interesting if each one solves a stated problem, so:

| Pattern | Where | Problem it solves |
|---|---|---|
| **RAII / scope guard** | `PageGuard`, `Transaction`, `FileHandle`, latch guards | paired operations (pin/unpin, latch/unlatch, begin/rollback) that must not leak on the exception or early-return path |
| **Strategy** | `Replacer`, `AccessMethod`, join algorithms | swap and benchmark algorithms without touching callers |
| **Iterator** | `TableIterator`, `IndexIterator`, `Executor::Next` | uniform, lazy traversal; the Volcano model *is* this pattern |
| **Visitor** | AST traversal, plan printing, rewrite rules | add operations over a fixed node hierarchy without editing every node class |
| **Factory** | `ExecutorFactory`, `LogRecord::Deserialize` | plan node → executor, type tag → concrete type |
| **Template method** | recovery phases, external sort | fixed skeleton, varying steps |
| **Facade** | `Database`, `Connection` | one small surface over a dozen subsystems |
| **Pimpl** | `Database` | ABI stability, build-time insulation |
| **Object pool** | buffer frames, log buffers | avoid allocation in the hot path |
| **Observer** | catalog version → plan cache invalidation | decoupled invalidation |
| **Command** | log records | an operation reified so it can be stored, replayed, inverted |
| **CRTP / static polymorphism** | comparators, SIMD kernels | polymorphism without virtual calls where the call is per-tuple |
| **Copy-on-write** | catalog snapshots (later) | lock-free reads of read-mostly metadata |

The two that carry real weight in this codebase are **RAII** (it eliminates entire bug classes structurally)
and **Strategy** (it's what makes the comparative benchmarks — your best artifacts — possible at all).

---

## 4. Risks and trade-offs

### Project risks

| Risk | Likelihood | Impact | Mitigation |
|---|---|---|---|
| Abandonment around month 6 | **High** | Fatal | Every phase ends in a demo. Publish progress. The trough is Phase 7–8; know it's coming. |
| Scope creep into exotic SQL | High | High | The grammar file is the contract. New syntax requires an ADR. |
| Concurrency heisenbugs | High | High | TSan always; deterministic interleaving injection; develop on ARM. |
| Silent recovery bugs | Medium | **Fatal** | Crash matrix in CI. Build the harness before the recovery code. |
| Premature optimization eating months | Medium | Medium | Benchmark-first rule; the value/effort table in [05 § 3.7]. |
| Rewriting due to an early wrong decision | Medium | High | The three reserved-fields decisions: MVCC tuple header, B-link node fields, batch-shaped executor interface. |
| Burnout on B+ tree delete | Medium | Medium | Ship lazy deletion; merge is optional. Move on. |

### Technical trade-offs, each with the alternative and the reason

| Decision | Alternative | Why this way | What it costs |
|---|---|---|---|
| Page-based, disk-oriented | In-memory (H-Store/Hekaton style) | The classic architecture, teaches the classic material, works on data > RAM | Not competitive with in-memory engines on TPC-C |
| B+ tree | LSM tree | Better reads and range scans; the canonical structure; pairs with a page-based engine | Worse write amplification; LSM is trendier |
| Row store | Column store | OLTP focus; simpler | Analytics much slower |
| Volcano | Vectorized from day one | Simpler, composable, the textbook model | ~10× on analytics until Phase 15 |
| Single data file | File per table | "The DB is a file"; embeddable | `DROP TABLE` doesn't return space to the OS |
| Hand-written parser | Bison/ANTLR | Better errors, no build dep, explainable | More code |
| System-R DP optimizer | Cascades | Far less machinery; sufficient to ~10 relations | Less extensible; note it as the evolution path |
| MVCC + SI | Serializable-only 2PL | Readers don't block writers; what people actually want | Permits write skew (document it!) |
| Detection over prevention (deadlock) | wait-die/wound-wait | Fewer unnecessary aborts | A background thread; detection latency |
| ARIES | Shadow paging | Industry standard; better write behaviour | Substantially more complex |
| No merge on delete (after Phase 8) | Textbook merge | Avoids deadlock-prone 3-node latching; PostgreSQL's choice | Index bloat; needs REINDEX |

Every row in that table should become an ADR. The table itself, condensed, belongs in your README — being able
to articulate what you *didn't* build and why is the clearest available signal of engineering maturity.

### Scalability limits, stated honestly

Know and document where the design runs out:
- Single node, no replication.
- Buffer pool is the working-set limit; performance falls off a cliff past it.
- 32-bit `PageId` × 8 KiB = **32 TiB** max database. Fine. Say so rather than leaving it implicit.
- Lock manager contention becomes the bottleneck at high core counts on hot rows.
- The DP optimizer is exponential; the greedy fallback above ~10 relations produces worse plans.
- Single WAL stream serializes commits; group commit mitigates but doesn't remove it.

Future directions worth a paragraph each in the docs: physical replication via log shipping (the WAL design
already supports it), parallel query execution (morsel-driven), a pluggable LSM access method behind the
existing `AccessMethod` interface, columnar storage for analytics, and compression.

---

## 5. Reading list, mapped to phases

The rule: **read the specific chapter when you're about to build that thing**, not before. Reading Gray &
Reuter cover to cover in month one is how projects die.

### Continuous companions

- **CMU 15-445/645 (Andy Pavlo)** — lectures free on YouTube, slides and notes online. The best structured
  path through this entire subject, and the closest thing to a syllabus for this project. Watch the lecture
  for each phase the week before you start it.
- **BusTub** (CMU's teaching DBMS, C++) — read it when stuck on *structure*, not for answers. Its buffer pool,
  B+ tree, and executor assignments map almost one-to-one onto Phases 2, 5, 8, 10–11.
- **Database Internals**, Alex Petrov — Part I is the best modern treatment of storage and B-trees. Your most
  frequently reopened book for Phases 1–7.
- **Database System Concepts**, Silberschatz/Korth/Sudarshan — the reference you look things up in.
  Chapters 12–19 cover storage, indexing, transactions, and recovery.

### By phase

| Phase | Read |
|---|---|
| **0** | *Architecture of a Database System* (Hellerstein, Stonebraker, Hamilton, 2007) — 120 pages, free, the best single overview of how the pieces fit. Read it before writing any code and again after Phase 11; it's a different paper the second time. Plus *Effective Modern C++* skimmed for idioms. |
| **1** | Database Internals ch. 1–3. SQLite's file-format documentation — the best-specified real database format in existence, and a model for your own spec. |
| **2** | 15-445 buffer pool lecture. **LRU-K paper** (O'Neil, O'Neil, Weikum, SIGMOD 1993) — short, readable, directly implementable. Petrov ch. 4. |
| **3** | Petrov ch. 3 (slotted pages, cell layout). PostgreSQL docs on page layout and TOAST. |
| **4** | 15-445 catalog lecture. PostgreSQL system catalog docs (`pg_class`, `pg_attribute`) for what fields real systems store. |
| **5** | **Goetz Graefe, *Modern B-Tree Techniques* (2011)** — the definitive survey; dense but the single most valuable B-tree resource. Petrov ch. 2, 4, 6. PostgreSQL's `src/backend/access/nbtree/README` — genuinely excellent engineering prose. |
| **6** | Gray & Reuter, *Transaction Processing: Concepts and Techniques*, ch. 9 (logging). SQLite's WAL-mode documentation. |
| **7** | **The ARIES paper** (Mohan et al., TODS 1992). Read it three times: skim, implement, then re-read — the third pass is where CLRs and nested top actions finally click. 15-445 logging + recovery lectures alongside. |
| **8** | Gray & Reuter ch. 7–8. **Lehman & Yao (1981)** for B-link trees. *A Critique of ANSI SQL Isolation Levels* (Berenson et al., 1995) — this is where the anomaly definitions actually come from. Williams, *C++ Concurrency in Action*, ch. 3–5, 7. |
| **9** | Nystrom, ***Crafting Interpreters*** — free online; the Pratt parser chapter is the clearest explanation anywhere and directly applicable. Skim the dragon book only if you want theory. |
| **10** | 15-445 query execution lectures. Graefe, *Volcano — An Extensible and Parallel Query Evaluation System* (1994). SQLite's `sqllogictest` documentation. |
| **11** | Graefe, *Query Evaluation Techniques for Large Databases* (1993) — long, exhaustive, the reference for every operator you'll write. Petrov ch. 7. |
| **12** | Wu et al., *An Empirical Evaluation of In-Memory Multi-Version Concurrency Control* (VLDB 2017) — surveys the whole MVCC design space and will directly inform your version-storage choice. Suzuki, *The Internals of PostgreSQL* ch. 5–6 (free online, excellent diagrams). |
| **13** | **Selinger et al., *Access Path Selection in a Relational Database Management System* (1979)** — the System-R paper; still the basis of what you're building. Leis et al., ***How Good Are Query Optimizers, Really?*** (VLDB 2015) — will calibrate your expectations about cardinality estimation and save you from chasing an unattainable ideal. Graefe, *The Cascades Framework* (1995) if you go that way. |
| **14** | Neumann & Kemper, *Unnesting Arbitrary Queries* (2015) — the modern reference on decorrelation. |
| **15** | Kersten et al., *Everything You Always Wanted to Know About Compiled and Vectorized Queries* (VLDB 2018) — a fair, empirical comparison; read before choosing between a bytecode VM and JIT. Leis et al., *Morsel-Driven Parallelism* (2014). Fog's optimization manuals for the micro-architecture work. |
| **16** | **How SQLite Is Tested** (sqlite.org) — read this one early too, honestly; it will reshape how you think about testing. PostgreSQL frontend/backend protocol docs if you do the wire protocol. Kleppmann, *Designing Data-Intensive Applications* ch. 5–9 for where you'd go next. |

### Source code, and when to read it

- **SQLite** (~150k LOC, single amalgamation file, superbly commented) — the model for an *embedded* engine.
  Read `btree.c` after Phase 5 and `pager.c` after Phase 7.
- **PostgreSQL** — read the READMEs, not the code: `src/backend/access/nbtree/README`,
  `src/backend/storage/buffer/README`, `src/backend/access/transam/README`. These are among the best
  engineering documents in open source, and each maps to one of your phases.
- **LevelDB** (~20k LOC) — read it early regardless, for C++ style, interface design, and testing idioms.
  It's the cleanest systems C++ codebase of its size.
- **DuckDB** — read it for the modern vectorized execution engine before Phase 15.
- **BusTub** — the closest structural analogue to what you're building.

### One suggestion outside the list

**Sciore, *Database Design and Implementation*.** It walks through building a complete (Java, simple) database
engine with the same component decomposition you're using. Working through it in parallel during Phases 0–8
gives you a working reference implementation to compare against when your version misbehaves — which is
enormously valuable, because "is my B+ tree wrong or is my mental model wrong?" is otherwise a very expensive
question to answer.
