# `src/buffer/buffer_pool_manager.h`

**Why it exists.** The disk is about a thousand times slower than memory. The pool keeps the pages in use in memory, decides which ones may go, and ensures that no change reaches the disk before the log. **Used by** heap, tree, catalog, recovery and engine. **Implemented in** [`buffer_pool_manager.cpp`](buffer_pool_manager.cpp.md); [chapter 7](../../../07_buffer_pool.md) gives the theory and full traces.

**Why not leave it to the operating system?** Its cache knows nothing about the order "log first", may write a changed page at any time, and cannot tell a scan from a lookup.

### `BufferPoolOptions`

<!--facts-->**Where** [buffer_pool_manager.h:34–40](../../../../../src/buffer/buffer_pool_manager.h#L34)<!--/facts-->

| Member | Default | |
|---|---|---|
| `pool_bytes` | 64 MiB | 8,192 pages |
| `num_shards` | 0 | By cores and frames, see `Create` |
| `policy` | LRU-K | |
| `lru_k`, `correlated_period` | 2, 8 | See [`lru_k_replacer.h`](replacer/lru_k_replacer.h.md) |

### `BufferPoolStats`

<!--facts-->**Where** [buffer_pool_manager.h:42–52](../../../../../src/buffer/buffer_pool_manager.h#L42)<!--/facts-->

Counters. `hit_rate` = hits / (hits + misses). Reads without a pin are **not counted**, so with an index the real rate is higher than reported.

### `AlignedSlab`

<!--facts-->**Where** [buffer_pool_manager.h:58–72](../../../../../src/buffer/buffer_pool_manager.h#L58)<!--/facts-->

One large piece of memory for all pages, aligned to 4,096 bytes. One allocation instead of thousands, and the address of a frame is a multiplication. Move-only; freed in the destructor. `std::unique_ptr` with its own deleter would do the same in two lines.

### `BufferPoolShard`

<!--facts-->**Where** [buffer_pool_manager.h:74–111](../../../../../src/buffer/buffer_pool_manager.h#L74)<!--/facts-->

**Purpose.** A complete small pool of its own. A page always belongs to the same shard, by a hash of its number.

| Member | Purpose |
|---|---|
| `latch_` | Protects everything below and the bookkeeping in the frames |
| `load_cv_` | Waiting for the end of an input or output |
| `frames_` | Fixed number; never moves, as others hold pointers |
| `page_table_` | Page → frame |
| `free_list_` | Frames never used or given back |
| `replacer_` | Whom to evict |
| counters | On a cache line apart |

**Invariants.** (1) A page is in *at most one* frame; two copies would mean lost changes (`b9ea0f2`). (2) A pinned frame is never evicted. (3) A frame is in the page table, on the free list, or both hands are on it. (4) `latch_` is never held during disk access.

**Why shards.** With one latch for all, every page access of every thread would queue there. The drawback: a shard can be full of pinned pages while others have room, and the fetch then fails with `kBufferPoolFull`. The smaller the pool, the likelier.

### `BufferPoolManager`

<!--facts-->**Where** [buffer_pool_manager.h:113–215](../../../../../src/buffer/buffer_pool_manager.h#L113)<!--/facts-->

| Member | Purpose |
|---|---|
| `slab_`, `shards_`, `shard_mask_`, `num_frames_` | |
| `unpinned_` | A table of hints: which frame holds a page that may be read without a pin |
| `log_flush_` | The log; must outlive the pool, as the destructor flushes |
| `pending_frees_` | Pages that may be freed once the log is far enough |

### `BufferPoolManager::TryReadUnpinned`

<!--facts-->**Where** [buffer_pool_manager.h:133–154](../../../../../src/buffer/buffer_pool_manager.h#L133) · **Called by** `BPlusTree::StepDown` · **Calls** `BufferPoolManager::UnpinnedBucket`, `ReadMarks::Mine`, `StepDown::operator()` · **Runs in the tests** 1,783,512<!--/facts-->

Reads a page without pin and latch, or says that it cannot be done now.

The reader's and the writer's steps side by side:

| Reader | Writer (or evictor) |
|---|---|
| 1. mark := frame | 1. `readable_as` := nothing |
| 2. is `readable_as` still my page? | 2. does any mark name the frame? |
| yes → read; no → give up | yes → wait; no → change it |
| 3. mark := nothing | |

Both write first and look second. In any order of the four steps, at least one sees the other's write. For that, all four must be `seq_cst`: with weaker orders, a processor may carry out the look *before* its own write has become visible, and both would see nothing. This is Dekker's pattern; [chapter 5](../../../05_concurrency_and_synchronisation.md) goes through all orders.

**A template**, so that the function given can be inlined. It must be short and must not wait for anything, since a writer is spinning meanwhile. It must not read the page's header either, because a flush writes the checksum there without stopping the readers.

| Function | Defined | What it does |
|---|---|---|
| `BufferPoolStats::hit_rate` | [buffer_pool_manager.h:48–51](../../../../../src/buffer/buffer_pool_manager.h#L48) | See above; 0 if nothing was fetched. |
| `AlignedSlab::AlignedSlab` | [buffer_pool_manager.h:60](../../../../../src/buffer/buffer_pool_manager.h#L60), [buffer_pool_manager.h:64](../../../../../src/buffer/buffer_pool_manager.h#L64) | Empty; movable; not copyable. |
| `AlignedSlab::~AlignedSlab` | [buffer_pool_manager.h:61](../../../../../src/buffer/buffer_pool_manager.h#L61) | Declared here. |
| `AlignedSlab::bytes` | [buffer_pool_manager.h:67](../../../../../src/buffer/buffer_pool_manager.h#L67) | The memory. |
| `BufferPoolShard::set_log` | [buffer_pool_manager.h:86](../../../../../src/buffer/buffer_pool_manager.h#L86) | Attaches the log. |
| `BufferPoolManager::BufferPoolManager` | [buffer_pool_manager.h:118](../../../../../src/buffer/buffer_pool_manager.h#L118), [buffer_pool_manager.h:192](../../../../../src/buffer/buffer_pool_manager.h#L192) | Private; no copying. |
| `BufferPoolManager::~BufferPoolManager` | [buffer_pool_manager.h:117](../../../../../src/buffer/buffer_pool_manager.h#L117) | Declared here. |
| `BufferPoolManager::operator=` | [buffer_pool_manager.h:119](../../../../../src/buffer/buffer_pool_manager.h#L119) | No copying. |
| `BufferPoolManager::num_shards`, `BufferPoolManager::num_frames` | [buffer_pool_manager.h:184](../../../../../src/buffer/buffer_pool_manager.h#L184), [buffer_pool_manager.h:185](../../../../../src/buffer/buffer_pool_manager.h#L185) | Sizes. |

### `BufferPoolManager::PendingFree`

<!--facts-->**Where** [buffer_pool_manager.h:209–212](../../../../../src/buffer/buffer_pool_manager.h#L209)<!--/facts-->

A page and the LSN that must be durable before it can be freed.

## Tests

`tests/unit/buffer/buffer_pool_test.cpp` (28 tests), including four that stop a write in the middle to provoke the races.
