# Slate

A relational database engine built from scratch in C++20 — storage engine, B+ tree indexes,
ACID transactions, ARIES recovery, and a SQL front end.

**Targets Linux and macOS** via one POSIX file layer; see [ADR-0007](docs/adr/0007-posix-both-platforms.md).

**Note for macOS:** See [ADR-0005](docs/adr/0005-linux-only.md) -- and note that it supersedes an
earlier decision to target macOS, which was abandoned because the macOS file layer was never once
compiled. Supporting what you actually test is the principle; this is the correction.

**Status: Phases 0–7 complete; phase 8 (concurrency) in progress — lock manager landed.**
Next: the concurrent B+ tree, then range locking for SERIALIZABLE. See [docs/PHASE7-STATUS.md](docs/PHASE7-STATUS.md). Phase 5 carries a provenance caveat — see
[docs/PHASE5-PROVENANCE.md](docs/PHASE5-PROVENANCE.md). See `docs/design/06-roadmap-and-reading.md` for the
full 16-phase plan.

## Build

```bash
cmake --preset debug && cmake --build build/debug -j
ctest --preset debug
```

Presets: `debug` (assertions, expensive invariants, fault injection), `relwithdebinfo`, `release`,
`asan` (ASan+UBSan), `tsan`, `ci` (warnings are errors).

Presets: `debug` (assertions + expensive invariants), `relwithdebinfo` (profiling), `release`,
`asan` (ASan+UBSan), `tsan`, `ci` (warnings are errors).

CI-only presets, which do **not** validate durability: `hosttest` (x86 Linux) and `arm64-hosttest`
(aarch64 cross-build, runs under qemu — exercises the ARMv8 CRC path and the weak memory model on
real ARM instructions).

## What exists today

| Component | File | Notes |
|---|---|---|
| Error model | `include/slate/status.h` | `Status` (nullptr == OK, zero-alloc happy path) and `Result<T>`, shaped like `std::expected` for a later C++23 migration |
| Assertion tiers | `src/common/macros.h` | `SLATE_ASSERT` (debug), `SLATE_DEBUG_INVARIANT` (opt-in), `SLATE_CHECK` (always on, even in release — corruption must fail loudly) |
| Arena allocator | `src/common/arena.h` | Bump allocation for ASTs and query plans; enforces trivially-destructible at compile time |
| CRC32C | `src/common/crc32c.h` | Castagnoli, slice-by-8 scalar reference + SSE4.2 + ARMv8 CRC, runtime dispatched |
| File I/O | `src/storage/disk/file_handle.h` | RAII, positional read/write with short-I/O retry, `SyncMode` backed by `F_FULLFSYNC` / `F_BARRIERFSYNC`, plus `F_NOCACHE`, `F_RDAHEAD`, `F_PREALLOCATE` |
| Page format | `src/storage/page/page_layout.h` | 24-byte header, CRC32C over `[4,end)`, self-identifying page id, explicit little-endian codec (no struct casts, no alignment assumptions) |
| Database header | `src/storage/disk/database_header.h` | Mirrored across pages 0 and 1 with alternating generations |
| Disk manager | `src/storage/disk/disk_manager.h` | Page read/write with verification, free-list allocation, 64-page chunked extension, checkpointing, stats |
| Forensics | `tools/slate-dump` | Read-only inspector: header slots, page table, free list, whole-file verify, hexdump |
| Buffer pool | `src/buffer/buffer_pool_manager.h` | Sharded page cache, `PageGuard` RAII pinning, `kLoading` state to deduplicate concurrent reads, write-ahead hook, aligned slab |
| Replacement | `src/buffer/replacer/` | LRU, CLOCK, LRU-K behind one interface, held to one contract by a typed conformance suite |
| Types | `include/slate/value.h` | 11 SQL types, 24-byte trivially-copyable `Value`, three-valued comparison |
| Schema | `src/catalog/schema.h` | Column definitions with physical offsets precomputed once |
| Tuples | `src/storage/tuple/tuple.h` | Null bitmap, fixed region, variable-length offset array, MVCC fields reserved for phase 12 |
| Slotted pages | `src/storage/page/slotted_page.h` | Insert/update/delete/compact with **stable RIDs**, tombstones, one-hop forward pointers |
| Table heap | `src/storage/table/table_heap.h` | Row access by RID, page chaining, forward-aware scan |
| Catalog | `src/catalog/catalog.h` | Schemas persisted in self-describing system tables; DDL bumps a version for plan invalidation |
| Key codec | `src/index/key_codec.h` | Order-preserving byte encoding: `memcmp` order == SQL order, so composite/mixed-direction/NULL-placement keys need no type-aware comparison |
| WAL | `src/recovery/log_manager.h` | LSN == byte offset, double-buffered, group commit, `prev_lsn` undo chains; the buffer pool's write-ahead rule is now enforced against it |
| B+ tree | `src/index/b_plus_tree.h` | Split with 90/10 rightmost heuristic, borrow/merge on delete, leaf sibling chain, range scans, full structural `Validate()` |

### Phase 0 verification

| Check | Linux |
|---|---|
| 311 unit tests | pass |
| ASan + UBSan | pass |
| `-Werror`, full pedantic set | pass |
| CRC32C vs RFC 3720 vectors | pass |
| Hardware CRC == scalar reference | SSE4.2 |
| Corruption matrix (bit rot / misdirect / torn header) | pass |
| Allocate-free model check, 3000 random ops | pass |
| Replacer conformance suite (3 policies x 9 tests) | pass |
| 8-thread buffer pool torture, 16k ops | pass |
| Slotted page vs `std::map` shadow model, 20k ops | pass |
| Table heap vs model, 4k mixed ops | pass |
| Page/tuple decoders on 8k random byte strings | pass |
| Catalog round-trip: 300 tables, 30-column schemas, unicode names | pass |
| ThreadSanitizer (concurrency + catalog suites) | pass |
| B+ tree vs `std::map` shadow model, fixed + varlen keys | pass |
| Key codec order preservation, 20k pairs/type incl. boundaries | pass |
| WAL: write-ahead rule enforced end to end on 200 dirty evictions | pass |
| WAL: 3,200 concurrent appends tile the log contiguously | pass |
| WAL decoder on 20k random byte strings | pass |
| **Crash matrix: SIGKILL at 24 points, storage stays coherent** | pass |
| **Enumerated write faults: abort/tear at every physical write** | pass |
| ARIES analysis: transaction table, dirty page table, losers | pass |
| ARIES redo: three skip filters, verified idempotent | pass |
| **End-to-end: 300 rows lost to a crash, all recovered by redo** | pass |
| ARIES undo: CLRs, verified idempotent across repeated rollback | pass |
| **SIGKILL a live process: committed rows recovered, uncommitted rolled back** | pass |
| Lock manager: 25-cell compatibility matrix, FIFO anti-starvation, 2PL | pass |
| Deadlock detection: waits-for cycles, deterministic victim selection | pass |
| Live ROLLBACK: inserts, deletes and updates reverted via CLRs | pass |
| Isolation levels enforced: dirty / non-repeatable reads demonstrated | pass |
| `F_FULLFSYNC` durability path | n/a |

The ARM column is a real aarch64 cross-build executed under qemu: the `crc32cx` and `crc32cb`
instructions are present in the object code and produce byte-identical results to the software
reference at every length 0..300 and every unaligned offset. Those are the same instructions the M2
executes. The macOS column can only be filled in on the hardware, because
`file_handle_darwin.cpp` does not compile anywhere else.

## The catalog describes itself

Metadata lives in ordinary system tables, not a bespoke format — so durability, checksums, crash
recovery and (from phase 8) transactional DDL all come from machinery that already exists. See
[ADR-0003](docs/adr/0003-catalog-in-system-tables.md).

Two processes, one file. The second knows nothing but the path:

```
$ catalog_demo write /tmp/demo.slate
wrote 4 rows into 'employees'
schema declared here, in this process, and now discarded.

$ catalog_demo read /tmp/demo.slate
tables discovered in the file:
  employees        oid=100  first_page=5    (id BIGINT NOT NULL, name VARCHAR(128) NOT NULL,
                                             department VARCHAR(64), salary DOUBLE, hired DATE NOT NULL)
  slate_columns    oid=2    first_page=3    (table_oid INTEGER NOT NULL, ordinal INTEGER NOT NULL, ...)
  slate_indexes    oid=3    first_page=4    (index_oid INTEGER NOT NULL, table_oid INTEGER NOT NULL, ...)
  slate_tables     oid=1    first_page=2    (table_oid INTEGER NOT NULL, name VARCHAR NOT NULL, ...)

rows in 'employees', decoded using the recovered schema:
  (1, Ada Lovelace, Research, 185000.000000, 19000)
  (2, Grace Hopper, Compilers, 192500.000000, 18250)
  (3, Edgar Codd, Databases, 178000.000000, 17800)
  (4, Jim Gray, Transactions, 205000.000000, 18900)
```

`slate_tables` contains a row for `slate_tables`. That self-reference is what makes a single header
field enough to bootstrap the whole database.

## Throughput

Full stack, 2M rows of ~73 bytes (`benchmarks/micro/table_heap_bench.cpp`):

| | table fits in pool | pool 12x smaller than table |
|---|---|---|
| insert | 1.15 M rows/s | 1.77 M rows/s |
| **scan** | **10.53 M rows/s** (728 MiB/s) | **8.57 M rows/s** (592 MiB/s) |
| pool hit rate | 99.5% | 98.6% |

Shrinking the buffer pool to 8% of the table costs only 19% of scan throughput: sequential access
has near-perfect locality, and tagging scan reads as `AccessType::kScan` stops them evicting the
working set (see the replacement policy section below).

## RID stability

The invariant the heap exists to provide:

> Once a RID is handed out it refers to that logical row until the row is deleted, **even if the row
> moves**.

Every secondary index stores RIDs. If a row could move and invalidate its RID, finding the affected
index entries would mean reading every index. Two mechanisms preserve it: `Compact()` slides
payloads within a page but never renumbers slots, and a row that outgrows its page leaves a
**forward pointer** at its original slot. Forward chains are never longer than one hop.

The subtlety this creates: a forwarded row physically exists twice, so a naive scan returns it
twice. The physical copy carries a `kFlagForwardTarget` bit and scans skip it, reaching the row only
through the stable RID that indexes hold. Getting this wrong is silent -- the row count is simply
wrong -- so there is a test for it.

## Replacement policy: measured, not asserted

Three policies were implemented and compared on a 2M-reference trace
(`benchmarks/micro/replacer_bench.cpp`). The workload that discriminates is a hot working set with
a sequential scan cutting through it:

| pool | LRU | CLOCK | LRU-K |
|---|---|---|---|
| 250 frames | 13.42% | 13.58% | **23.57%** |
| 1000 frames | 20.10% | 21.87% | **29.42%** |
| 4000 frames | 25.97% | 27.62% | **32.76%** |

Under Zipfian (θ=0.99) skew LRU-K leads by 6–9 points; under uniform random access all three land
within 0.02 points of each other, exactly as theory predicts — with no locality there is nothing to
exploit.

The benchmark also caught a problem the tests could not: LRU-K's first implementation cost
**924 ns per reference against LRU's 38 ns**, because finding a victim scanned every frame. Since a
cold frame always outranks a hot one, keeping evictable cold frames in an ordered intrusive list
makes the common eviction O(1):

| | before | after |
|---|---|---|
| ns / reference | 923.9 | **32.8** |
| hit rates | — | byte-identical |

28x faster, and now cheaper than LRU — LRU does list surgery on every hit, LRU-K only on cold
frames. Full reasoning in [ADR-0002](docs/adr/0002-lru-k-default-replacement.md).

## What corruption looks like

`slate-dump` distinguishes the three failure classes rather than lumping them into "bad page":

```
$ slate-dump demo.slate --verify
page 1:  Corruption: checksum mismatch on page 1: stored=4294967295 computed=818148173
page 4:  Corruption: checksum mismatch on page 4: stored=3975889376 computed=2853424615
page 10: Corruption: misdirected page: requested 10 but the page on disk identifies as 11
page 11: Corruption: misdirected page: requested 11 but the page on disk identifies as 10
64 page(s) checked, 4 bad
```

Pages 10 and 11 were swapped wholesale. **Their checksums are valid** — the bytes are a
perfectly good page, just at the wrong offset. Only the page id embedded in the page catches it.
That is the case a checksum alone cannot see, and it costs four bytes per page.

Page 1 is a destroyed header slot; the database still opens from its mirror.

## Two things worth knowing about this code

**An fsync failure is fatal and must never be retried.** Linux reports the error once and may then
mark the page clean, so a retry can "succeed" while the data is gone -- the PostgreSQL fsyncgate
behaviour. The only safe response is to poison the database. See `file_handle_linux.cpp`.

**A short read is corruption, not an edge case.** `ReadAt` returns `kCorruption` rather than
succeeding with a partially-filled buffer. Silently accepting short reads is how a truncated file
becomes wrong query results instead of a loud failure.

## Layout

```
include/slate/   public API surface — literally what an embedder can see
src/common/      L-  no dependencies
src/storage/     L0  disk and page primitives
tests/unit/      mirrors src/ one-to-one
cmake/           warning and sanitizer policy as INTERFACE targets
docs/design/     the architecture documents
```

Module dependency rules are enforced by the compiler: warnings and internal headers are linked
`PRIVATE`, so a module physically cannot reach through another module's dependencies.

## Not yet implemented

Phases 7–16: ARIES recovery, slotted pages, catalog, B+ tree, WAL, ARIES recovery,
lock manager, MVCC, SQL parser, binder, optimizer, executor.

`file_handle_darwin.cpp` has not been compiled yet — it needs the Apple SDK. It is the first thing
`scripts/verify-mac.sh` will exercise.
