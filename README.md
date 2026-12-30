# Slate

A relational database engine built from scratch in C++20 — storage engine, B+ tree indexes,
ACID transactions, ARIES recovery, and a SQL front end.

Runs on Linux and macOS. [docs/COMPLETENESS.md](docs/COMPLETENESS.md) is the current status: what is
supported, how it is tested, and what is missing. [CHANGELOG.md](CHANGELOG.md) lists what changed in
each version.

## Try it

```bash
cmake --preset release && cmake --build build/release -j
./build/release/tools/slate-cli shop.slate
```

```sql
CREATE TABLE customers (id INTEGER PRIMARY KEY, name VARCHAR(40) NOT NULL, joined DATE);
CREATE TABLE orders (id INTEGER PRIMARY KEY, customer INTEGER NOT NULL REFERENCES customers,
                     total DECIMAL(10, 2) CHECK (total >= 0));
CREATE INDEX orders_customer ON orders (customer);

INSERT INTO customers VALUES (1, 'Ada', '2026-01-15'), (2, 'Grace', '2026-03-02'), (3, 'Edgar', NULL);
INSERT INTO orders VALUES (10, 1, 99.50), (11, 1, 20), (12, 2, 45.25);

SELECT c.name, COUNT(o.id) AS orders, COALESCE(SUM(o.total), 0) AS spent
FROM customers c LEFT JOIN orders o ON o.customer = c.id
GROUP BY c.name ORDER BY spent DESC;
```

```
+-------+--------+--------+
| name  | orders | spent  |
+-------+--------+--------+
| Ada   | 2      | 119.50 |
| Grace | 1      | 45.25  |
| Edgar | 0      | 0      |
+-------+--------+--------+
```

`.help` lists the shell's own commands. From C++:

```cpp
#include "api/database.h"

auto database = slate::Database::Open("shop.slate");
if (!database.ok()) return 1;                        // database.status() says why
auto connection = database.value()->Connect().value();
auto result = connection->Execute("SELECT name FROM customers WHERE id = ?",
                                  {slate::Value::Integer(1)});
```

In your own CMake project:

```cmake
add_subdirectory(slate)
target_link_libraries(my_program PRIVATE slate::slate)
```

A database can be open once at a time; a second attempt, from this program or another, is refused.
To work from several threads, give each its own connection.

## Build

```bash
cmake --preset debug && cmake --build build/debug -j
ctest --preset debug
```

Presets: `debug` (assertions and expensive invariants), `relwithdebinfo` (profiling), `release`,
`asan` (ASan+UBSan), `tsan`, `ci` (warnings are errors).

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
| Transactions | `src/concurrency/` | Table-level two-phase locking with deadlock detection; rollback writes the same log records recovery does |
| Recovery | `src/recovery/recovery_manager.h` | ARIES: analysis, redo, undo, run on every unclean open |
| SQL | `src/parser/`, `src/planner/` | Pratt parser, binder, cost-based choice of index and join method |
| Executor | `src/execution/executor.cpp` | One row at a time; hash and nested-loop joins, correlated subqueries, set operations, constraints; window functions are in `window_executor.cpp` |
| Public API | `src/api/database.h` | `Database` and `Connection` |
| Shell | `tools/slate-cli` | Interactive SQL |

## The catalog describes itself

Metadata lives in ordinary system tables, not a bespoke format — so durability, checksums, crash
recovery and transactional DDL all come from machinery that already exists. See
[ADR-0003](docs/adr/0003-catalog-in-system-tables.md).

Two processes, one file. The second knows nothing but the path:

```
$ catalog_demo write /tmp/demo.slate
wrote 4 rows into 'employees'
schema declared here, in this process, and now discarded.

$ catalog_demo read /tmp/demo.slate
tables discovered in the file:
  employees        oid=100  first_page=7    (id BIGINT NOT NULL, name VARCHAR(128) NOT NULL,
                                             department VARCHAR(64), salary DOUBLE, hired DATE NOT NULL)
  slate_columns    oid=2    first_page=3    (table_oid INTEGER NOT NULL, ordinal INTEGER NOT NULL, ...)
  slate_constraints oid=4    first_page=5    (table_oid INTEGER NOT NULL, name VARCHAR NOT NULL, ...)
  slate_indexes    oid=3    first_page=4    (index_oid INTEGER NOT NULL, table_oid INTEGER NOT NULL, ...)
  slate_tables     oid=1    first_page=2    (table_oid INTEGER NOT NULL, name VARCHAR NOT NULL, ...)
  slate_views      oid=5    first_page=6    (view_oid INTEGER NOT NULL, name VARCHAR NOT NULL, ...)

rows in 'employees', decoded using the recovered schema:
  (1, Ada Lovelace, Research, 185000, 2022-01-08)
  (2, Grace Hopper, Compilers, 192500, 2019-12-20)
  (3, Edgar Codd, Databases, 178000, 2018-09-26)
  (4, Jim Gray, Transactions, 205000, 2021-09-30)
```

`slate_tables` contains a row for `slate_tables`. That self-reference is what makes a single header
field enough to bootstrap the whole database.

## Throughput

Full stack, 2M rows of ~73 bytes (`benchmarks/micro/table_heap_bench.cpp`):

| | table fits in pool | pool 12x smaller than table |
|---|---|---|
| insert | 1.9 M rows/s | 1.9 M rows/s |
| **scan** | **82 M rows/s** (5.6 GiB/s) | **27 M rows/s** (1.8 GiB/s) |

A scan copies each page once and reads its rows from the copy. With a pool that holds only 8% of the
table, it also has to read every page from the file, here out of the operating system's cache. Tagging
scan reads as `AccessType::kScan` stops them evicting the working set (see the replacement policy
section below). Through SQL a scan is slower: about 11 M rows/s with a filter and a `SUM`.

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
behaviour. The only safe response is to poison the database. See `file_handle_posix.cpp`.

**A short read is corruption, not an edge case.** `ReadAt` returns `kCorruption` rather than
succeeding with a partially-filled buffer. Silently accepting short reads is how a truncated file
becomes wrong query results instead of a loud failure.

## Layout

```
include/slate/   status, value and configuration types
src/api/         the public API: Database and Connection
src/common/      no dependencies
src/storage/     disk, page and table primitives
src/             buffer, index, recovery, concurrency, catalog, parser, planner, execution, engine, api
tests/unit/      mirrors src/ one-to-one
tests/stress/    many threads at once, and kills at random moments
cmake/           warning and sanitizer policy as INTERFACE targets
docs/design/     the original plan; docs/adr/ holds the decisions, docs/history/ old notes
```

Module dependency rules are enforced by the compiler: warnings and internal headers are linked
`PRIVATE`, so a module physically cannot reach through another module's dependencies.

## Licence

[MIT](LICENSE).
