# Slate — A Relational Database Engine in C++20

> **Design & Implementation Plan**
> Codename `slate` throughout (namespace `slate::`, library `libslate`). Rename freely — it appears only in
> namespaces, CMake target names, and the file magic number.

This document set is the complete architecture and development plan for a from-scratch,
production-grade relational database engine: storage, indexing, transactions, recovery, and a
full SQL front end.

**This is the plan, written before the code.** Parts of it were built differently or not at all: there
is no MVCC, for example, and no server. For what Slate does today, see
[COMPLETENESS.md](../COMPLETENESS.md).

---

## The one-paragraph summary

Slate is a **single-node, disk-oriented, page-based relational engine** with a pluggable access-method
layer. It uses **slotted heap pages** for base storage, **B-link trees** for indexes, a **sharded buffer
pool with LRU-K replacement**, **ARIES-style write-ahead logging** for durability, and **snapshot-isolation
MVCC** layered over a hierarchical lock manager for concurrency. The SQL front end is a hand-written
lexer + recursive-descent/Pratt parser producing an AST, which a binder resolves against the catalog into
a logical plan, which a cost-based optimizer turns into a Volcano-model physical plan. It ships as both an
**embeddable library** (SQLite-shaped: `slate::Database` opens a file) and a **standalone server** (later
phase). Everything is testable in isolation, and every layer below SQL is usable without the layer above it.

---

## Reading order

| # | Document | What it covers |
|---|---|---|
| 0 | **README.md** (this file) | Index, design philosophy, non-goals, how to use these docs |
| 1 | [01-architecture.md](01-architecture.md) | Layers, components, dependency graph, data flow, sequence diagrams, folder structure, build system, coding conventions, error model |
| 2 | [02-storage-engine.md](02-storage-engine.md) | File format, page layout, slotted pages, records, heap files, disk manager, free-space map, buffer pool, B+/B-link tree, catalog |
| 3 | [03-query-engine.md](03-query-engine.md) | Lexer, parser, AST, binder, logical plan, optimizer, statistics, cost model, execution engine, operators |
| 4 | [04-transactions-and-recovery.md](04-transactions-and-recovery.md) | ACID, lock manager, 2PL, deadlock detection, MVCC, isolation levels, WAL, ARIES, checkpointing, threading model |
| 5 | [05-api-testing-performance.md](05-api-testing-performance.md) | Public C++ API, SOLID interfaces, testing strategy, fault injection, fuzzing, differential testing, performance work |
| 6 | [06-roadmap-and-reading.md](06-roadmap-and-reading.md) | 16-phase roadmap with LOC/risk/test gates, design patterns used, risks and trade-offs, scaling, reading list mapped to phases |

If you read only two things before writing code: **01** (so the module boundaries are right from commit one)
and **§ Phase plan** in **06** (so you build in an order where every phase is independently demonstrable).

---

## Design philosophy

These are the rules that resolve arguments later. Write them in `docs/PHILOSOPHY.md` and hold yourself to them.

**1. Every layer is independently testable and independently demonstrable.**
The buffer pool must be usable and benchmarkable with no heap files, no B-tree, no SQL. This is what
separates a project that gets finished from one that gets abandoned in month four — you always have
something that works and something you can show.

**2. Interfaces at the seams, concrete types everywhere else.**
`Replacer`, `AccessMethod`, `DiskManager`, `LogManager` are abstract because you will genuinely swap
implementations (LRU vs. CLOCK vs. LRU-K; POSIX vs. Win32 vs. in-memory-for-tests). `Tuple`, `RID`,
`PageId` are concrete, trivially copyable, and never virtual. Virtual dispatch in a per-tuple hot path is
a design defect, not a style choice.

**3. Correctness is proven by testing, not by inspection.**
A storage engine that is "probably" crash-safe is worthless. Recovery correctness comes from a fault
injector that kills the process at write *N* for every *N*, plus invariant checks after restart. Isolation
correctness comes from differential testing against SQLite and from checking histories for anomalies.

**4. Design for the future feature, implement the present one.**
Concretely: put `xmin`/`xmax` in the tuple header in Phase 3 even though MVCC lands in Phase 12. Make the
executor interface `Next(Batch*)`-shaped even though the first implementation yields one tuple. Retrofitting
these is a rewrite; reserving space for them is eight bytes and an afternoon.

**5. No undefined behavior, ever, including on the error path.**
Sanitizers (ASan/UBSan/TSan) run in CI on every commit. A test that passes only without TSan is a failing test.

**6. Measure before optimizing, but design for measurement.**
Google Benchmark from Phase 1. A perf regression that CI catches at 5% is a bug; one you discover at
Phase 14 is an archaeology project.

---

## Explicit non-goals

Stating these makes the project finishable, and stating them in a README is itself a senior-engineer signal.

- **Not distributed.** No replication, sharding, or consensus in the core. (Physical replication via
  log shipping is a plausible Phase 16+ extension — the WAL design accommodates it.)
- **Not a column store.** Row-oriented slotted pages, tuned for OLTP. Vectorized execution is a
  performance phase, not a storage-format change.
- **Not SQL-standard-complete.** A well-defined, well-tested subset beats a broad, buggy surface. Window
  functions, CTEs, recursive queries, triggers, and stored procedures are out until the core is solid.
- **No JIT in the core.** LLVM stays optional and behind a feature flag; the interpreted expression
  evaluator is the reference implementation and must stay correct on its own.
- **No network protocol compatibility.** Not speaking the PostgreSQL wire protocol. (If you later want
  free tooling — psql, DBeaver, every driver on earth — that becomes the highest-leverage single feature
  you could add. Noted in 06 as a stretch goal.)

---

## Platform notes that shape the design

You're developing on an **Apple M2**, which is the least forgiving of the three target platforms in two ways
that matter enormously for a database. Both are covered in detail in the relevant documents; flagging them
here because they are correctness issues, not portability annoyances:

- **`fsync()` on macOS does not make data durable.** It flushes to the drive, and returns before the drive's
  own write cache is flushed. Real durability requires `fcntl(fd, F_FULLFSYNC, 0)`. A WAL built on `fsync()`
  will pass every test you write and still lose committed transactions on power loss. See
  [04 § Durability primitives](04-transactions-and-recovery.md).
- **AArch64 has a weak memory model.** Lock-free code with sloppy `std::memory_order` works on x86-64 by
  accident and breaks on Apple Silicon. This is good news — your dev machine catches races that an x86 CI
  machine would hide — but it means TSan is mandatory, not optional. See
  [05 § Concurrency testing](05-api-testing-performance.md).

Two further Apple Silicon specifics: the cache line for false-sharing purposes is **128 bytes**, not 64;
and `O_DIRECT` doesn't exist — the equivalent is `fcntl(fd, F_NOCACHE, 1)`.

---

## How to use these documents

1. **Don't implement from them linearly.** Follow the phase plan in 06. Each phase names the sections of
   these documents you need for it.
2. **Copy them into the repo as `docs/design/`.** They become the design record; amend them with an
   `## Revisions` section as decisions change. An architecture doc that visibly evolved with the code is
   more impressive in an interview than one that reads as if written after the fact.
3. **Turn each major decision into an ADR.** `docs/adr/0001-page-size-8kib.md` etc. Format in
   [05 § Documentation strategy](05-api-testing-performance.md). Interviewers read ADRs. They are the
   cheapest possible evidence of engineering judgment.
