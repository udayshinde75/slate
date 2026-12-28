# 02 — Storage Engine, Buffer Pool, B+ Tree, Catalog

---

## 1. Database file format

### 1.1 Physical organisation

A Slate database is **two files** (three counting the optional temp file):

```
mydb.slate       — the main data file: pages 0..N, all tables, all indexes, the catalog
mydb.slate.wal   — the write-ahead log: an append-only record stream
mydb.slate.tmp   — spill file for external sort / hash join (created on demand, deleted on clean close)
```

**Why two files instead of one?** The WAL is written sequentially with a very different access pattern
(append-only, fsync-heavy, never random-read except during recovery) and a different durability requirement
than data pages. Separating them lets you put the WAL on a different device, keeps the sequential write
stream unpolluted, and makes truncation-after-checkpoint trivial. Every serious engine does this. SQLite's
single-file rollback-journal mode is the counterexample, and it's why SQLite added WAL mode.

**Why not a file per table** (MySQL/InnoDB `innodb_file_per_table`, PostgreSQL's one-file-per-relation)?
For an embedded-capable engine, a single file is a decisive UX win — "the database is a file you can copy."
The cost is that `DROP TABLE` returns space to a free list rather than to the filesystem. Accept it, and
provide `VACUUM FULL` to compact. Record this in `docs/adr/0003-single-file.md`; it's exactly the kind of
trade-off an interviewer will probe.

### 1.2 The file header (page 0)

```
Page 0 — DatabaseHeaderPage (8192 bytes, mostly reserved)
┌────────┬──────┬────────────────────────────────────────────────────────────┐
│ Offset │ Size │ Field                                                       │
├────────┼──────┼────────────────────────────────────────────────────────────┤
│   0    │  16  │ magic[16]      "SLATE_DB_FMT\0\0\0\0"                       │
│  16    │   4  │ format_version u32   — bump on incompatible change          │
│  20    │   4  │ page_size      u32   — authoritative; 4096/8192/16384/32768 │
│  24    │  16  │ database_uuid  — identifies this DB; WAL carries a copy     │
│  40    │   8  │ creation_unix_nanos u64                                     │
│  48    │   4  │ checksum_algo  u32   (0=none, 1=CRC32C, 2=xxHash3)          │
│  52    │   4  │ flags          u32   (bit0 = clean_shutdown)                │
│  56    │   4  │ catalog_root_page_id u32                                    │
│  60    │   4  │ fsm_root_page_id     u32                                    │
│  64    │   4  │ first_free_page_id   u32   — head of the free-page list     │
│  68    │   4  │ page_count           u32   — high-water mark                │
│  72    │   8  │ last_checkpoint_lsn  u64                                    │
│  80    │   8  │ next_txn_id          u64   — persisted at checkpoint        │
│  88    │   8  │ next_page_id_hint    u64                                    │
│  96    │  32  │ reserved_stats[32]                                          │
│ 128    │ 8060 │ reserved (zeroed) — room for 10 years of new fields         │
│ 8188   │   4  │ header_checksum u32 (CRC32C of bytes 0..8187)               │
└────────┴──────┴────────────────────────────────────────────────────────────┘
```

Two disciplines make this survivable long-term:

- **Reserve generously and zero-fill.** New fields come out of the reserved region, and a reader that
  doesn't know a field sees zero. Combined with `format_version`, this gives you forward compatibility for
  additive changes without a file rewrite.
- **Write page 0 with a double-write or atomic-rename discipline** at checkpoint time. A torn header page is
  an unopenable database. The cheapest safe scheme: keep *two* header pages (page 0 and page 1), each with a
  monotonically increasing `header_generation` and its own checksum; on open, pick the one with the higher
  generation and a valid checksum; write them alternately. This is essentially what SQLite does with its
  two-copy WAL index header, and it costs you one page.

### 1.3 The common page header

Every page except page 0 begins with the same 24-byte header. **Keep it 24 bytes and keep it aligned**;
this struct is read billions of times.

```
Common PageHeader (24 bytes)
┌────────┬──────┬───────────────────────────────────────────────────────────┐
│   0    │  4   │ checksum   u32  CRC32C over bytes [4 .. page_size)         │
│   4    │  4   │ page_id    u32  self-identification — catches misdirected  │
│        │      │                 writes, a real and terrifying failure mode │
│   8    │  8   │ lsn        u64  LSN of last log record that changed page   │
│  16    │  2   │ page_type  u16  HEAP | BTREE_LEAF | BTREE_INTERNAL |       │
│        │      │                 OVERFLOW | FSM | CATALOG | FREE            │
│  18    │  2   │ flags      u16                                             │
│  20    │  4   │ reserved   u32                                             │
└────────┴──────┴───────────────────────────────────────────────────────────┘
```

`static_assert(sizeof(PageHeader) == 24)` and `static_assert(std::is_trivially_copyable_v<PageHeader>)`.

**Why `page_id` is stored inside the page:** if a firmware or driver bug writes page 500's contents to page
700's offset, a checksum will *not* catch it — the data is internally consistent, just in the wrong place.
Comparing the stored `page_id` to the one you asked for does catch it. PostgreSQL learned this the hard way.
Costs 4 bytes; catches a class of corruption that otherwise silently returns wrong query results.

**Checksums:** CRC32C, hardware-accelerated on both your targets — `__crc32cd` (ARMv8 CRC extension, present
on all Apple Silicon) and `_mm_crc32_u64` (SSE4.2). Runtime-dispatch to a portable table-driven fallback.
Verify on read, recompute on write. At ~20 GB/s on M2 this is free relative to any I/O.

---

## 2. Page abstractions

```mermaid
classDiagram
    class Page {
        -page_id_ : PageId
        -pin_count_ : atomic~int32~
        -is_dirty_ : bool
        -latch_ : shared_mutex
        -data_ : aligned byte buffer
        +GetData() bytePtr
        +RLatch() RUnlatch()
        +WLatch() WUnlatch()
    }
    class SlottedPage {
        +Insert(payload) ResultSlotId
        +Get(SlotId) ByteSpan
        +Update(SlotId, payload) Status
        +Delete(SlotId) Status
        +Compact()
        +FreeSpace() uint16
    }
    class BPlusTreePage {
        +GetPageType()
        +GetSize() GetMaxSize()
        +IsLeaf() IsRoot()
    }
    class LeafPage { +next_page_id, +high_key }
    class InternalPage { }
    class OverflowPage { +next_page_id, +payload_len }
    class FsmPage { }

    Page <|-- SlottedPage
    Page <|-- BPlusTreePage
    Page <|-- OverflowPage
    Page <|-- FsmPage
    BPlusTreePage <|-- LeafPage
    BPlusTreePage <|-- InternalPage
```

**Implementation note that matters:** these are *not* C++ inheritance hierarchies with vtables. A page on
disk cannot contain a vtable pointer. The pattern is:

```cpp
// Page owns aligned raw bytes. Views are reinterpret_cast over those bytes.
class Page { alignas(kCacheLineSize) std::byte data_[kPageSize]; /* ... */ };

// Views are trivially-copyable, standard-layout structs with no virtuals:
struct SlottedPageView {              // sizeof == kPageSize, standard layout
  PageHeader header;
  uint16_t   slot_count;
  uint16_t   free_ptr;                // offset where tuple data currently starts
  uint16_t   free_space;              // cached, for the FSM
  uint16_t   flags;
  Slot       slots[];                 // flexible array — the slot directory
};
static_assert(std::is_standard_layout_v<SlottedPageView>);

// Access via guard:  auto* p = guard.AsMut<SlottedPageView>();
```

The "inheritance" in the diagram is conceptual: distinct view structs over the same byte buffer, discriminated
by `header.page_type`. Always check `page_type` before casting, in a `SLATE_CHECK` that stays on in release.

---

## 3. Slotted pages

### 3.1 Layout

The classic design, and the right one: a header at the front, a **slot directory growing forward**, and
**tuple data growing backward from the end**, with free space in the middle.

```
        0                                                              8191
        ┌──────────┬────────┬────────┬────────┬─────────┬──────┬──────┬─────┐
        │ PageHdr  │ Slot 0 │ Slot 1 │ Slot 2 │  FREE   │ Tup2 │ Tup1 │Tup0 │
        │ 24 bytes │        │        │        │  SPACE  │      │      │     │
        └──────────┴────────┴────────┴────────┴─────────┴──────┴──────┴─────┘
                   └── slot dir grows →      ←── free_ptr    ← tuples grow ──┘

        Slot (4 bytes):
        ┌───────────────┬──────────────────┐
        │ offset u16    │ length u16       │      offset==0 → slot is unused/tombstoned
        │  (14 bits +   │                  │      length high bits reused for flags:
        │   2 flag bits)│                  │        kNormal | kTombstone | kForwarded
        └───────────────┴──────────────────┘
```

`free_space = free_ptr - (sizeof(header) + slot_count * sizeof(Slot))`.

**Why data grows backward:** it lets both regions grow toward each other without ever needing to relocate
either one, so a single `free_space` number tells you whether an insert fits. The alternative (data forward,
directory at the end) is equivalent but makes the arithmetic slightly worse.

**Why fixed-size 4-byte slots:** the slot index *is* the identity of the tuple. `RID = {page_id, slot_id}` and
slot lookup is one array index — critical, because every secondary index entry points at a RID and every
index scan does exactly this lookup.

### 3.2 RIDs must be stable

This is the single most important invariant in the storage layer:

> **Once a RID is handed out, it refers to that logical row until the row is deleted — even if the row moves.**

Because secondary indexes store RIDs. If a row moves and RIDs aren't stable, every secondary index entry for
that row becomes wrong, and finding them all requires reading every index. Two mechanisms:

- **In-page compaction (`Compact()`):** when an update grows a tuple and there's enough *total* free space but
  it's fragmented, slide all tuples toward the end and rewrite slot offsets. Slot *indices* don't change, so
  RIDs survive. This must be logged (it's a physical page change) — log it as a full-page redo record, which
  is simplest and correct.
- **Forwarding pointers:** when an update no longer fits on the page at all, write the new version on another
  page and turn the original slot into a `kForwarded` slot whose payload is the new `RID` (8 bytes). Readers
  following a RID check the flag and chase one hop. **Never chain forwards more than one hop** — when
  updating an already-forwarded tuple, update the target in place or re-forward the *original* slot, so the
  chain stays length 1. (MySQL/InnoDB avoids this via a clustered index; PostgreSQL uses HOT chains + new
  index entries. One-hop forwarding is the simplest correct scheme for a heap-organised table.)

Once MVCC arrives (Phase 12), forwarding is replaced by version chains — but the one-hop rule and the
stable-RID invariant are exactly what makes that migration tractable, so build them now.

### 3.3 Record (tuple) layout

```
Tuple on disk
┌───────────┬──────────┬──────────┬───────────────┬──────────────────────────┐
│ TupleHdr  │ Null     │ Fixed-   │ Var-len       │ Var-len data             │
│ 24 bytes  │ bitmap   │ length   │ offset array  │ (strings, blobs)         │
│           │ ⌈n/8⌉ B  │ columns  │ u16 × n_var   │                          │
└───────────┴──────────┴──────────┴───────────────┴──────────────────────────┘

TupleHdr (24 bytes) — reserve these NOW even though MVCC is Phase 12:
┌────┬───┬────────────────────────────────────────────────────────┐
│  0 │ 8 │ xmin      u64  txn that created this version            │
│  8 │ 8 │ xmax      u64  txn that deleted it (0 = live)           │
│ 16 │ 4 │ next_ver  u32  page_id of next version (chain)          │
│ 20 │ 2 │ next_slot u16                                           │
│ 22 │ 2 │ flags     u16  (has_nulls, is_updated, ...)             │
└────┴───┴────────────────────────────────────────────────────────┘
```

**Reserving `xmin`/`xmax`/version-pointer in Phase 3 is the highest-leverage decision in this document.**
Adding 24 bytes to the tuple header in Phase 12 means rewriting every page format, every log record, every
test fixture, and every on-disk file. Paying 24 bytes/row now costs you ~2% space on a 1 KB row and saves a
month later. In Phase 3 you simply write `xmin = txn_id, xmax = 0` and never read them.

**Column ordering:** store fixed-length columns first, in *declaration* order, then variable-length. Keep a
`Schema` that maps logical column index → physical offset, computed once at schema creation:

```cpp
class Schema {
  std::vector<Column> columns_;
  std::vector<uint16_t> fixed_offsets_;   // for fixed cols: byte offset within fixed region
  std::vector<uint16_t> var_indices_;     // logical index → position in var-offset array
  uint16_t fixed_size_, null_bitmap_bytes_;
  bool is_inlined_;                       // fast path: no varlen at all
};
```

Reading column *i* of a fixed-length-only tuple then costs one add and one load. That fast path covers most
OLTP schemas and is worth the branch.

**Type encodings** (all little-endian on disk; you are on ARM and x86, both LE — but *state* the endianness
in the format spec and add a `static_assert(std::endian::native == std::endian::little)` with a clear message,
so a future big-endian port is a known task rather than a silent corruption):

| SQL type | On-disk | Notes |
|---|---|---|
| `BOOLEAN` | 1 byte | null tracked separately in bitmap |
| `INTEGER` | 4 bytes i32 | |
| `BIGINT` | 8 bytes i64 | |
| `FLOAT`/`DOUBLE` | IEEE-754 4/8 | **normalize NaN**; and note total ordering ≠ IEEE compare — needed for index keys |
| `DATE` | 4 bytes i32 | days since 1970-01-01 |
| `TIMESTAMP` | 8 bytes i64 | microseconds since epoch, UTC |
| `VARCHAR(n)`/`TEXT` | var: u32 len + bytes | inline if ≤ threshold, else overflow |
| `BLOB` | var: u32 len + bytes | same |
| `DECIMAL` (later) | 16 bytes | fixed-point i128 with scale in schema — **do not use double for money** |

### 3.4 Overflow pages (the "large value" problem)

A tuple must fit in one page. A 100 KB BLOB cannot. Rule: **if a tuple exceeds `kMaxInlineTupleSize`
(≈ page_size/4, so at least 4 tuples fit per page), move its largest variable-length columns to an overflow
chain** until it fits.

```
Heap page slot →  [ ... col3: OverflowRef{first_page_id, total_len} ... ]
                                    │
                                    ▼
       OverflowPage ── next ──► OverflowPage ── next ──► OverflowPage(next=0)
       [hdr][payload...]        [hdr][payload...]        [hdr][payload]
```

`page_size/4` is the same reasoning PostgreSQL's TOAST uses (it targets 4 tuples/page). Keep overflow pages
in the same file, allocated from the same free list. Compression of overflow payloads (LZ4) is an easy,
high-value Phase 14 addition — declare the compression algorithm in the `OverflowRef` header so it's
per-value and upgradable.

---

## 4. Disk manager & space allocation

```cpp
class DiskManager {                        // L0, knows nothing about page contents
 public:
  static Result<std::unique_ptr<DiskManager>> Open(const Options&, const fs::path&);
  Status ReadPage (PageId, std::span<std::byte> dst);      // verifies checksum + page_id
  Status WritePage(PageId, std::span<const std::byte> src);// computes checksum
  Result<PageId> AllocatePage();                            // free list, then extend
  Status DeallocatePage(PageId);
  Status Sync(SyncMode);
  Status Truncate(uint32_t page_count);                     // for VACUUM FULL
  // instrumentation — wire to metrics from day one
  uint64_t reads() const; uint64_t writes() const; uint64_t bytes_read() const;
 private:
  FileHandle file_;
  std::mutex alloc_latch_;      // guards free-list head + high-water mark only
};
```

**Extension policy:** don't grow one page at a time. Grow in **chunks of 64 pages (512 KiB)**, preallocated
with `fallocate`/`F_PREALLOCATE`. This dramatically reduces filesystem fragmentation and metadata syscalls,
and makes sequential scans actually sequential. Track `page_count` (high-water) separately from allocated
file size.

**Free page list:** freed pages form a singly linked list, head in the file header, `next` stored in the freed
page's body. O(1) alloc and free, zero extra structures. The classic downside — the list is a random-access
chain — doesn't bite because you only touch the head. (SQLite uses a trunk-page variant that batches 500+
free page numbers per trunk page; adopt it in Phase 14 if free-list traversal ever shows up in a profile.)

**Free space map (FSM):** for `INSERT`, you need "give me a page with ≥ N bytes free" quickly. Don't scan.

```
FSM: 1 byte per heap page, quantized:  category = free_bytes * 255 / page_size
     One FSM page holds (8192 - 24) = 8168 categories → covers 8168 heap pages ≈ 64 MiB of heap.
     FSM pages are themselves regular pages, found via a small array in the file header.

     Lookup: linear scan of the FSM page with SIMD (NEON/AVX: compare 16/32 bytes at a time
     against the required category) — 8 KiB scan is ~500ns, and it's cache-resident.
```

PostgreSQL uses a hierarchical binary-tree-in-a-page FSM for O(log n); the flat SIMD scan is simpler, and for
databases under ~64 GB it's fast enough. Note the trade-off in an ADR, and revisit if profiling says so.
Critically, the FSM is a **hint, not a source of truth** — it may be stale after a crash; the inserter
re-checks actual free space on the page and falls through to the next candidate if the hint was wrong. This
means the FSM does not need to be WAL-logged, which removes a large amount of complexity. Rebuild it lazily
or during `VACUUM`.

---

## 5. Table heap

```cpp
class TableHeap {
 public:
  Result<RID> InsertTuple (const Tuple&, TransactionContext*);
  Status      UpdateTuple (RID, const Tuple&, TransactionContext*);
  Status      DeleteTuple (RID, TransactionContext*);
  Result<Tuple> GetTuple  (RID, TransactionContext*) const;
  TableIterator Begin(TransactionContext*) const;   // forward iterator over live tuples
  TableIterator End() const;
 private:
  BufferPoolManager* bpm_; FreeSpaceMap* fsm_; LogManager* log_; PageId first_page_id_;
};
```

Heap file organisation: a doubly linked list of pages via the page header would be the textbook answer, but
**don't do it** — it makes sequential scan a pointer chase, defeating prefetch. Instead, a table owns a set of
**page ranges (extents)** recorded in the catalog, so a sequential scan iterates page IDs numerically and can
issue readahead. Store the extent list in the table's catalog entry:

```
TableInfo { table_oid, name, schema, first_page_id, vector<Extent{start_page_id, count}> }
```

`TableIterator` then prefetches: when it moves to page *k*, it calls `bpm_->Prefetch({k+1 .. k+8})`, which
issues asynchronous reads. Sequential scan throughput is the single most visible benchmark number you'll
report; this is where it comes from.

---

## 6. Buffer pool manager

### 6.1 Structure

```mermaid
classDiagram
    class BufferPoolManager {
        -shards_ : vector~BufferPoolShard~
        +FetchPage(PageId) PageGuard
        +NewPage() PageGuard
        +UnpinPage(PageId, dirty) 
        +FlushPage(PageId) FlushAll()
        +DeletePage(PageId)
        +Prefetch(pageIds)
    }
    class BufferPoolShard {
        -latch_ : mutex
        -page_table_ : unordered_map~PageId,FrameId~
        -frames_ : Frame[]
        -free_list_ : vector~FrameId~
        -replacer_ : unique_ptr~Replacer~
    }
    class Frame {
        +page : Page
        +pin_count : atomic~int32~
        +is_dirty : bool
        +state : Free|Loading|Valid|Flushing
        +load_cv : condition_variable
    }
    class Replacer {
        <<interface>>
        +RecordAccess(FrameId)
        +SetEvictable(FrameId, bool)
        +Evict() FrameId
        +Size() size_t
    }
    class LruReplacer
    class ClockReplacer
    class LruKReplacer

    BufferPoolManager *-- BufferPoolShard
    BufferPoolShard *-- Frame
    BufferPoolShard *-- Replacer
    Replacer <|.. LruReplacer
    Replacer <|.. ClockReplacer
    Replacer <|.. LruKReplacer
```

**Sharding is not premature optimization here.** A single global latch on the buffer pool is *the* classic
scalability wall — it serializes every page access in the system. With `N = next_pow2(hw_concurrency)` shards
selected by `hash(page_id) & (N-1)`, contention drops by roughly N. Do it in Phase 2; retrofitting it means
re-reasoning about every latch in the system. Each shard is fully independent: its own page table, frames,
free list, and replacer.

### 6.2 The `FetchPage` algorithm, with the I/O trap

```
FetchPage(pid):
  shard = shards[hash(pid) & mask]
  lock(shard.latch)
  if pid in shard.page_table:
      f = frame; f.pin_count++
      if f.state == Loading:                       // someone else is reading it
          wait on f.load_cv until state == Valid   // (releases shard.latch while waiting)
      shard.replacer.RecordAccess(f); shard.replacer.SetEvictable(f, false)
      unlock; return PageGuard(f)
  // miss
  f = shard.free_list.pop()  or  shard.replacer.Evict()
  if none: unlock; return Status::Error(kBufferPoolFull)
  if f.is_dirty:
      victim_lsn = f.page.lsn
      f.state = Flushing; old_pid = f.page_id
      unlock                                       // ★ DO NOT hold the shard latch across I/O
      log_manager.EnsureFlushed(victim_lsn)        // ★ WAL RULE
      disk.WritePage(old_pid, f.data)
      lock(shard.latch)
  shard.page_table.erase(old_pid); shard.page_table[pid] = f
  f.state = Loading; f.pin_count = 1; f.is_dirty = false
  unlock                                           // ★ again: no latch across I/O
  disk.ReadPage(pid, f.data)                       // verifies checksum + page_id
  lock(shard.latch); f.state = Valid; f.load_cv.notify_all(); unlock
  return PageGuard(f)
```

The three starred lines are where hobby implementations go wrong:

1. **Holding the shard latch across a disk read** turns your buffer pool into a global serialization point
   with millisecond hold times. The `Loading` state + condition variable is what lets other threads make
   progress and prevents two threads from reading the same page twice.
2. **Evicting a dirty page without flushing its log first** breaks the WAL rule and makes crash recovery
   unsound. This one line is the entire connection between the buffer pool and durability.
3. Frame states must be an explicit enum. "Dirty" and "loading" are not the same axis, and conflating them
   produces heisenbugs.

### 6.3 Replacement policies — what to build and why

Implement all three behind `Replacer`, benchmark them, **and put the graph in your README.** "I implemented
LRU-K and measured a 34% hit-rate improvement over LRU on a Zipfian workload with a scan interleaved" is a
far stronger portfolio statement than "I implemented a buffer pool."

| Policy | Mechanism | Cost | Weakness |
|---|---|---|---|
| **LRU** | intrusive doubly linked list + hash map, move-to-front on access | O(1), but every *hit* mutates shared state → latch contention | **Sequential flooding**: one full table scan evicts your entire working set |
| **CLOCK** | circular buffer of reference bits; sweep hand clears and evicts | O(1) amortized, hits only set a bit (can be relaxed atomic → no latch) | approximates LRU, so inherits sequential flooding, just more cheaply |
| **LRU-K** (K=2) | track last K access timestamps; evict largest *backward K-distance*; frames with < K accesses evicted first (or by FIFO among them) | O(log n) with a heap, or O(n) scan for small n | more memory, more complexity |

**Recommendation: LRU-K with K=2 as the default**, CLOCK as the low-contention alternative, LRU as the
baseline you compare against. LRU-K's key property is exactly the fix for the killer workload: a page touched
*once* by a sequential scan has an infinite backward-2-distance and is evicted immediately, so scans stop
destroying the cache. Add the **correlated reference period** from the original O'Neil paper (accesses within
a short window count as one) or a scan will still promote pages it touches twice.

Two refinements worth adding once it works:
- **Scan-resistant bypass:** let `SeqScan` fetch pages with an `AccessHint::kSequential` that puts the frame at
  the *front* of the eviction queue. This is a ring-buffer strategy (PostgreSQL does this with its 256 KB
  ring buffers) and is simpler and even more effective than relying on LRU-K alone.
- **Pin-count awareness:** a frame with `pin_count > 0` is never evictable. Keep it out of the replacer
  entirely rather than skipping it during eviction, or your eviction scan degrades under load.

### 6.4 Background flushing (bgwriter)

A dedicated `std::jthread` that periodically:
1. Scans a bounded number of frames per round (don't sweep the whole pool — latency spikes).
2. For each dirty, unpinned frame: ensure `log.flushed_lsn >= page.lsn`, write it, clear the dirty bit.
3. Sleeps on a `stop_token`-aware condition variable, woken early if `dirty_ratio > high_watermark`.

**Why have it at all,** when eviction already flushes? Because eviction-time flushing puts a synchronous disk
write on the critical path of a user query. The bgwriter's job is to keep a supply of clean, evictable frames
so foreground threads never block on a write. Measure this: the metric is "fraction of evictions that had to
flush," and it should be near zero under steady load.

### 6.5 Memory layout

Allocate the frame data as **one contiguous, page-aligned slab** (`std::aligned_alloc(page_size, n*page_size)`),
not `n` separate allocations. Reasons: enables `O_DIRECT`/`F_NOCACHE` (which require aligned buffers), enables
huge pages (`madvise(MADV_HUGEPAGE)` on Linux — reduces TLB misses measurably at 256 MB+ pool sizes), and gives
you `frame_id → address` as a multiply instead of a pointer load. Keep frame *metadata* in a separate array so
that metadata scans (eviction) don't pull page data into cache.

Pad per-frame metadata to the cache line: **`alignas(128)` on Apple Silicon**, 64 elsewhere. Do this via a
constant, since libc++ historically didn't define `std::hardware_destructive_interference_size`:

```cpp
inline constexpr size_t kCacheLineSize =
#if defined(__APPLE__) && defined(__aarch64__)
    128;   // M-series cache line / prefetch granularity
#else
    64;
#endif
```

---

## 7. B+ tree

### 7.1 Why B+ tree and what variant

B+ tree (not B-tree): **all values live in leaves**, internal nodes hold only separator keys. This gives higher
fanout (more keys per internal page → shallower tree) and makes range scans a sibling-pointer walk instead of
an in-order traversal. Target the **B-link tree** (Lehman & Yao) variant — see § 7.6 — because its concurrency
properties are dramatically better and it's what PostgreSQL uses.

With 8 KiB pages and 8-byte keys + 8-byte child pointers, fanout ≈ 500. Three levels index 125 million rows;
the root and usually the entire second level stay resident in the buffer pool, so a point lookup is typically
**one physical I/O**.

### 7.2 Node layouts

```
InternalPage (8192 bytes)
┌──────────────┬───────┬───────┬──────────────────────────────────────────────┐
│ PageHeader   │ size  │ max   │ parent (optional) │ ...                       │
│ 24 bytes     │ u16   │ u16   │                                              │
├──────────────┴───────┴───────┴──────────────────────────────────────────────┤
│  high_key (B-link)  │  right_link page_id                                    │
├─────────────────────────────────────────────────────────────────────────────┤
│  child[0] │ key[1] │ child[1] │ key[2] │ child[2] │ ... │ key[n] │ child[n]  │
│           │        │          │        │          │     │        │           │
│  ▲ key[0] is unused — it's the classic "n+1 children, n keys" layout,        │
│    stored as pairs so the array is homogeneous and binary-searchable.        │
└─────────────────────────────────────────────────────────────────────────────┘
Invariant: keys in child[i] are in [ key[i], key[i+1] )

LeafPage (8192 bytes)
┌──────────────┬───────┬───────┬───────────────┬──────────────┬───────────────┐
│ PageHeader   │ size  │ max   │ next_page_id  │ prev_page_id │ high_key      │
├──────────────┴───────┴───────┴───────────────┴──────────────┴───────────────┤
│  (key[0], rid[0]) │ (key[1], rid[1]) │ ... │ (key[n-1], rid[n-1])            │
└─────────────────────────────────────────────────────────────────────────────┘
                            └── next_page_id ──►  (sibling chain for range scans)
```

**Variable-length keys.** A tree templated on a fixed-size key (`BPlusTree<int64_t, RID>`) is where you should
*start* — it lets you get splits, merges, and concurrency correct without also fighting layout. But `VARCHAR`
keys are mandatory eventually, so plan the migration:

- Use a **slotted layout inside the node**, exactly as for heap pages: a slot array of `{offset, len}` plus a
  data region. Binary search reads slot → offset → key bytes. Costs one indirection per comparison step
  (~9 steps at fanout 500), which is acceptable.
- **Encode keys into a memcmp-comparable byte string** (`key_codec.cpp`). This is the trick that makes
  composite indexes tractable: encode each column so that `memcmp` on the encoded bytes equals SQL ordering.
  - unsigned ints: big-endian bytes
  - signed ints: big-endian with the **sign bit flipped**
  - floats: IEEE bits, big-endian; if sign bit set, flip all bits, else flip only the sign bit
  - strings: bytes + `0x00` terminator, escaping embedded nulls as `0x00 0xFF`
  - NULLs: a leading 1-byte tag (0 = null, 1 = not null), giving you NULLS FIRST/LAST by choice of tag
  - DESC columns: bitwise-invert the encoded field
  Once keys are encoded bytes, the entire tree is `BPlusTree<std::span<const std::byte>, RID>` with `memcmp`,
  and composite/multi-type/mixed-direction indexes all fall out for free. **This is a genuinely elegant piece
  of engineering and worth calling out in your README** — it's what MySQL, CockroachDB, and FoundationDB do.
- **Suffix truncation:** when splitting a leaf on boundary keys `"Robertson"` / `"Robinson"`, the separator
  pushed to the parent need only be `"Robi"` — the shortest string that separates them. Increases internal
  fanout substantially on string keys. Cheap to implement, big win.
- **Prefix compression:** store a common prefix once per node. Do it after suffix truncation; measure first.

**Non-unique indexes:** make every key unique by appending the RID: the stored key is `(user_key, rid)`. Then
the tree has no duplicate-handling code at all, `DELETE` of a specific row is a point delete rather than a
scan of duplicates, and range scans on `user_key` are just prefix scans. This is a standard trick and it
removes an entire category of bugs.

### 7.3 Search

```
Search(key):
  page = FetchPage(root_page_id); RLatch(page)
  while page is internal:
      i = UpperBound(page.keys, key) - 1        // binary search
      child = page.child[i]
      child_page = FetchPage(child); RLatch(child_page)
      RUnlatch(page); Unpin(page)               // ← latch crabbing: release parent after child acquired
      page = child_page
  i = LowerBound(page.keys, key)
  result = (i < page.size && page.key[i] == key) ? page.rid[i] : NOT_FOUND
  RUnlatch(page); Unpin(page)
```

Use **branchless binary search** in the node (`std::lower_bound` compiles reasonably, but a hand-rolled
version with conditional moves and a prefetch of both candidate midpoints is measurably faster — a good,
honest micro-optimization to include in your benchmark story). For fanout ~500 the search is ~9 comparisons,
and the whole node is 8 KiB = 64–128 cache lines, so prefetching matters.

### 7.4 Insert & split

```
Insert(key, rid):
  leaf = FindLeaf(key, mode=Write)              // latch crabbing, see 7.6
  if leaf.Contains(key) and index is unique: return kConstraintViolation
  if leaf.size < leaf.max:
      log(INSERT_LEAF, page_id, key, rid); leaf.InsertSorted(key, rid); return OK
  // split
  new_leaf = NewPage()
  mid = leaf.size / 2
  move leaf[mid..] → new_leaf
  new_leaf.next = leaf.next;  leaf.next = new_leaf.page_id
  new_leaf.high_key = leaf.high_key;  leaf.high_key = new_leaf.key[0]     // B-link
  log(SPLIT, leaf, new_leaf, mid)               // one record; redo reconstructs both
  insert (key,rid) into whichever half it belongs
  InsertIntoParent(leaf, new_leaf.key[0], new_leaf)

InsertIntoParent(left, sep_key, right):
  if left is root:
      new_root = NewPage(); new_root.child[0]=left; new_root.key[1]=sep_key; new_root.child[1]=right
      root_page_id = new_root; log(NEW_ROOT, ...); return
  parent = left.parent (from the latch-crabbing stack)
  if parent.size < parent.max: parent.Insert(sep_key, right); return
  split parent similarly (internal split PUSHES the middle key up, does not copy it)
  InsertIntoParent(parent, middle_key, new_parent)     // recurses toward root
```

**Leaf split copies the middle key up; internal split pushes it up.** In a leaf, the key must remain in the
leaf because leaves hold all data. In an internal node, the middle key becomes the separator in the parent and
is *removed* from both halves. Getting this backwards is the most common B+ tree bug, and it produces a tree
that looks right for hundreds of inserts and then loses a key.

**Split point.** Splitting at the midpoint is right for random inserts. For **monotonically increasing keys**
(auto-increment primary keys — i.e. the single most common real workload), midpoint splitting leaves every
node 50% full forever, wasting half your index. Detect the rightmost-insert case and split **90/10** instead.
PostgreSQL and InnoDB both do this. It's ~15 lines and roughly doubles index density on the most common
schema in existence — an excellent thing to have measured and written up.

### 7.5 Delete: merge, borrow — and the case for neither

Textbook: if a node falls below `max/2` occupancy, **borrow** from a sibling if the sibling has spare entries,
else **merge** with it and recursively delete the separator from the parent.

```
        Borrow (redistribute):                     Merge (coalesce):
        parent [ ... 30 ... ]                      parent [ ... 30 ... ]
              /        \                                 /        \
        [10,20]      [30,40,50]                    [10,20]      [30]
               ↓ borrow 30 ↓                              ↓ merge ↓
        parent [ ... 40 ... ]                      parent [ ... ]
              /        \                                 |
        [10,20,30]   [40,50]                       [10,20,30]
```

**The pragmatic alternative: don't merge.** PostgreSQL's B-tree does not merge pages on delete; it only
reclaims a page when it becomes completely empty (and even then, via a deferred, careful process). The reason
is that merging requires latching a node, its sibling, *and* their parent simultaneously, which is a
deadlock-prone latching pattern and interacts badly with concurrent descents.

**Recommendation:** implement borrow/merge in the single-threaded Phase 5 version (it's the classic algorithm,
you should know it, and it's a natural interview topic), then in Phase 8, when you add concurrency, switch the
default to **lazy deletion**: mark entries deleted, reclaim a page only when fully empty, and provide a
`REINDEX`/vacuum path to rebuild bloated indexes. Document the switch in an ADR — "I implemented the textbook
algorithm, measured its latching cost under concurrency, and adopted the strategy real systems use" is a
much stronger story than either choice alone.

### 7.6 Concurrency: latch crabbing → B-link

**Level 1 — latch crabbing (coupling).** Descending: acquire child latch, then release parent. For writes,
hold parent latches until you can prove the child is "safe" (an insert into a non-full node, or a delete from
a more-than-half-full node cannot propagate upward), then release all ancestors at once.

```
     Read descent:                       Write descent:
     R[root]                             W[root]
       R[internal] → release R[root]       W[internal]  (root still latched — might split)
         R[leaf]   → release R[internal]     W[leaf] is safe (not full)
                                              → release ALL ancestor latches now
```

**Optimization that matters enormously:** most writes don't split. So do an **optimistic write descent** —
take *read* latches all the way down, take a write latch only on the leaf, and if the leaf turns out to be
unsafe (would split), restart the descent pessimistically with write latches. Since splits are rare (roughly
1 in `fanout/2` inserts), you get read-latch concurrency on the upper levels almost always. This is a 5–10×
throughput difference on a multi-threaded insert benchmark and is exactly the kind of measured result to put
in your README.

**Level 2 — B-link tree.** Add to every node: a **high key** (an upper bound on keys in the subtree) and a
**right-link** to its immediate sibling. Now a split can be done in two independent steps:

1. Create the new right sibling, move the entries, set `left.right_link = new_node`, set `left.high_key`.
   *The tree is fully searchable at this instant, even though the parent doesn't know about the new node yet.*
2. Insert the separator into the parent, later, possibly by a different thread.

A reader that descends into `left` and finds its key `> left.high_key` simply follows `right_link` sideways
until it finds the right node. **This means a split never requires holding a latch on the parent**, which
removes the deadlock-prone pattern entirely and lets splits proceed concurrently with descents.

Build the crabbing version in Phase 8 (it's simpler and you need to understand it), then migrate to B-link.
Reserve `high_key` and `right_link` in the node layout from Phase 5 — again, cheap now, painful later.

### 7.7 Persistence, WAL, and structure-modifying operations

Every tree node is a buffer-pool page, so persistence is automatic. What isn't automatic is **logging**:

- Simple insert/delete of an entry within a node: log a **logical redo/undo record** (`INSERT_LEAF, page_id,
  key, rid`). Compact.
- Splits, merges, and root creation are **structure-modification operations (SMOs)** touching multiple pages.
  Log them as a **single atomic log record** listing all affected pages, and mark them as **redo-only**
  (`nested top action` in ARIES terms). Rationale: a half-completed split leaves the tree structurally
  invalid, and *undoing* a split is far harder than just finishing it. So during recovery you always redo an
  SMO to completion, and transaction undo skips over it via `undoNextLSN`. This is precisely what ARIES's
  CLR + nested-top-action machinery exists for; see [04 § ARIES](04-transactions-and-recovery.md).

### 7.8 Bulk loading

Building an index by inserting *n* keys one at a time is O(n log n) with random I/O and leaves pages ~70% full.
Instead, for `CREATE INDEX`: external-sort the (key, RID) pairs, then build the tree **bottom-up**, filling
leaves to ~90% and constructing internal levels from the separator keys as you go. Typically 10× faster and
produces a denser, better-clustered tree. Straightforward to implement once external sort exists (Phase 10),
and an easy, impressive benchmark.

### 7.9 Test invariants

`BPlusTree::Validate()` under `SLATE_DEBUG_INVARIANTS`, called after every mutation in debug builds:

1. All leaves at the same depth.
2. Every node except root has size in `[max/2, max]` (relax if lazy deletion is on).
3. Keys sorted within every node.
4. For internal node with keys `k[i]`: every key in `child[i]` is in `[k[i], k[i+1])`.
5. Leaf sibling chain visits every leaf in ascending key order, exactly once.
6. `high_key` of every node ≥ every key in its subtree.
7. Set of RIDs in the tree equals the set inserted (checked against a `std::map` shadow model).

Point 7 — **shadow-model testing against `std::map`** — is the highest-value test in this entire project. A
randomized operation loop (insert/delete/lookup/range-scan with random keys) that asserts the B+ tree agrees
with `std::map` after every operation will find bugs no hand-written test ever would.

---

## 8. Catalog

The catalog stores schema metadata. **Store it in regular tables** (system tables), not in a bespoke format:

```
slate_tables      (table_oid, name, first_page_id, schema_blob, row_count_est, page_count_est)
slate_columns     (table_oid, col_idx, name, type, type_len, nullable, default_expr, ordinal)
slate_indexes     (index_oid, table_oid, name, type, is_unique, is_primary, root_page_id, key_cols_blob)
slate_constraints (constraint_oid, table_oid, kind, cols_blob, ref_table_oid, ref_cols_blob, check_expr)
slate_stats       (table_oid, col_idx, ndv, null_frac, mcv_blob, histogram_blob, last_analyzed)
```

**Why system tables rather than a serialized blob:** you get durability, transactionality, crash recovery, and
even queryability (`SELECT * FROM slate_tables`) for free from machinery you already built. DDL becomes
transactional almost by accident — `CREATE TABLE` inside a rolled-back transaction rolls back, which is a
feature MySQL famously lacked for years. The bootstrap problem (you need the catalog to read the catalog) is
solved by hard-coding the schema of the five system tables as constants, and storing their root page IDs in
the file header.

**In-memory representation and cache coherence:**

```cpp
class Catalog {
 public:
  Result<TableInfo*> CreateTable(TransactionContext*, string_view name, const Schema&);
  TableInfo* GetTable(string_view name);      // nullptr if absent
  TableInfo* GetTable(table_oid_t);
  Result<IndexInfo*> CreateIndex(TransactionContext*, ...);
  std::vector<IndexInfo*> GetTableIndexes(table_oid_t);
  Status DropTable(TransactionContext*, table_oid_t);
 private:
  mutable std::shared_mutex latch_;                       // read-mostly → shared_mutex is right
  std::unordered_map<std::string, table_oid_t> name_map_;
  std::unordered_map<table_oid_t, std::unique_ptr<TableInfo>> tables_;
  uint64_t version_;   // bumped on any DDL — cached plans check this and invalidate
};
```

That `version_` counter is the mechanism for **prepared-statement invalidation**: a cached physical plan
records the catalog version it was built against; if the version has moved, the plan is rebuilt. Without it,
`ALTER TABLE` plus a cached plan equals reading garbage.

`TableInfo` should be handed out as a `shared_ptr` (or refcounted handle) if you ever want concurrent DDL —
a `DROP TABLE` must not free a `TableInfo` that a running executor holds a pointer to. Simplest correct
approach for Phase 11: take a shared catalog lock for the duration of a statement's execution.

### Constraints

| Constraint | Where enforced | Notes |
|---|---|---|
| `NOT NULL` | Insert/Update executor, before writing | cheapest; pure schema check |
| `DEFAULT` | Binder, when a column is omitted from `INSERT` | store as a bound expression in the catalog |
| `CHECK` | Insert/Update executor | store the expression tree serialized; re-bind on load |
| `UNIQUE` / `PRIMARY KEY` | implicitly creates a unique index; enforcement is the index insert failing | PK also implies NOT NULL |
| `FOREIGN KEY` | Insert/Update on child (does parent exist?), Delete/Update on parent (any children?) | needs an index on the referencing column or it's O(n); enforce that at `CREATE TABLE`. Deferrable checks and `ON DELETE CASCADE` are Phase 13+. |

Foreign keys are the one constraint with real design depth — they require a lookup in *another* table inside
your transaction, which means lock acquisition ordering matters and deadlocks become possible between two
transactions touching parent and child in opposite orders. Worth a section in your docs when you get there.
