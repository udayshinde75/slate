# 7. The buffer pool

Which pages stay in memory. **Files:** `src/buffer/`. **Before this:** [storage](06_storage_engine.md). **After this:** [indexes](08_indexing_and_bplus_trees.md).

## 7.1 The problem

A page from the disk costs about 100 µs, one from memory 0.1 µs. The database is larger than memory. So some pages are in memory and some are not, and *which* decides over a factor of a thousand.

**Intuition.** Your desk and the archive in the cellar. The desk holds twenty files. Whoever keeps the right twenty there seldom goes down.

**How much does the hit rate matter?** With hit rate *h*:

> mean time = *h* × 0.1 µs + (1 − *h*) × 100 µs

| Hit rate | Mean | Compared with 100% |
|---|---|---|
| 99.9% | 0.2 µs | 2× |
| 99% | 1.1 µs | 11× |
| 97% | 3.1 µs | 31× |
| 90% | 10.1 µs | 101× |

From 99 to 97 percent sounds like little. It is three times as slow. Think in *misses*, not in hits.

## 7.2 Why not let the operating system do it?

It already has a cache for files, and with `mmap` a file even looks like memory. Many have tried this for databases, and most turned back. The reasons (Crotty, Leis and Pavlo, CIDR 2022, collect them):

| | The system's cache | One's own pool |
|---|---|---|
| Write order | may write a changed page *at any time*, before its log record | the pool checks the log first |
| Errors | a failed read is a signal, `SIGBUS` | a return value |
| Which page goes | does not know a scan from a lookup | the pool is told |
| Checksums | no place to check | on every read |

The first point alone decides it for a system with a write-ahead log.

**The price:** pages may be in memory *twice*, once in the pool and once in the system's cache. `O_DIRECT` avoids that; Slate does not use it. One consequence for measuring: a "read from disk" in Slate's benchmarks often comes from the system's memory.

## 7.3 The parts

```mermaid
flowchart TD
  M["BufferPoolManager"] --> S0["Shard 0"]
  M --> S1["Shard 1"]
  M --> SN["Shard n"]
  S0 --> PT["page_table_<br/>page 5 to frame 12"]
  S0 --> FL["free_list_"]
  S0 --> RP["replacer_"]
  S0 --> FR["frames_<br/>data, pin_count, is_dirty, latch"]
  FR --> SL["AlignedSlab<br/>all pages in one block of memory"]
```

- A **frame** is a place for a page, 8 KiB, with its bookkeeping ([`Frame`](../../src/buffer/frame.h#L36)).
- The **page table** says in which frame a page is.
- The **replacer** says which page may go.
- A **pin** says: somebody is using this, do not take it away.
- **Dirty** means: changed, must be written back before it goes.

**Pin and latch.** Two different protections, often mixed up.

| | Pin | Latch |
|---|---|---|
| Says | "the page must stay" | "the contents must not change now" |
| Is | a counter | a `std::shared_mutex` |
| Several at once | always | only readers |
| One without the other | pin without latch: allowed | latch without pin: never |

## 7.4 Fetching a page

[`BufferPoolShard::FetchPage`](../../src/buffer/buffer_pool_manager.cpp#L144), in words:

1. Latch the shard. In the page table? Pin it. Done: a *hit*.
2. Take a free frame, or a victim from the replacer.
3. Is the victim dirty? Release the latch, flush the log up to its LSN, write it, latch again, and **look again at everything**.
4. Enter the new page as *loading*, pinned. Release the latch. Read. Check.
5. Latch, mark as valid, wake whoever waits.

**Why release the latch while reading?** 100 µs are an eternity. With the latch held, everybody who wants *any* page of this shard would wait.

**Why the state "loading"?** Two threads want page 9, which is not there. Without it both would read it, into two frames. With it, the second finds the entry and waits for the first.

### Case study: a page in memory twice

*Commit `b9ea0f2`.* In step 3 the latch is released. Imagine what can happen meanwhile:

| Thread A | Thread B |
|---|---|
| wants page 7; not there | |
| chooses frame 3, dirty; releases the latch; writes | |
| | wants page 7; not there |
| | takes a free frame 8, loads page 7 |
| | changes page 7 in frame 8 |
| latch again; **does not look**; loads page 7 into frame 3 | |

Now page 7 exists twice. The page table points to frame 3, with the old contents. B's change will be lost.

**The lesson,** valid far beyond databases: *after you have given up a lock, everything you knew is a guess.* Look again.

A test for it stops thread A in the middle of the write by a hook, and lets B run. Without such a hook, the fault would need a coincidence of microseconds.

## 7.5 Whom to evict

**The best possible** would be Belady's rule: evict the page that will be used *furthest in the future*. Nobody knows the future, but afterwards one can compute how good one might have been. All real rules guess the future from the past.

### LRU: least recently used

*What has not been used for longest will not be needed soon.* A list; a used page moves to the front; the one at the back goes. O(1) for each step.

**Its weakness: a scan.** Reading a table once from front to back uses each page once. LRU takes them all for the most recent and throws out what everybody needs. This is called *sequential flooding*.

### CLOCK

LRU with less to do. All frames stand in a circle, each with a bit. Using a page sets the bit; nothing is moved. A hand goes round: bit set → clear it, go on; bit not set → this one. An approximation of LRU, with the same weakness.

### LRU-K

*O'Neil, O'Neil and Weikum, 1993.* Do not ask when a page was last used, ask when it was used *the K-th time from the end*. With K = 2: a page used twice within a short time is important; a page used once has proven nothing.

> backward K-distance of page *p* = now − (time of its K-th most recent use), and ∞ with fewer than K uses

Evict the greatest distance. Among several with ∞, the one unused for longest.

### Worked trace

Four frames. Pages A and B are used twice, then a scan reads 1 to 5, then A and B are wanted again. This is the output of a small program that drives Slate's real classes (correlated period 0).

| Reference | LRU | CLOCK | LRU-K |
|---|---|---|---|
| A | A - - - | A - - - | A - - - |
| B | A B - - | A B - - | A B - - |
| A | hit | hit | hit |
| B | hit | hit | hit |
| 1 (scan) | A B 1 - | A B 1 - | A B 1 - |
| 2 (scan) | A B 1 2 | A B 1 2 | A B 1 2 |
| 3 (scan) | **3** B 1 2, A evicted | A B **3** 2, 1 evicted | A B **3** 2, 1 evicted |
| 4 (scan) | 3 **4** 1 2, B evicted | A B 3 **4**, 2 evicted | A B 3 **4**, 2 evicted |
| 5 (scan) | 3 4 **5** 2, 1 evicted | **5** B 3 4, A evicted | A B **5** 4, 3 evicted |
| A | miss, 2 evicted | miss, B evicted | **hit** |
| B | miss, 3 evicted | miss, 3 evicted | **hit** |
| **Hits** | 2 | 2 | **4** |

With LRU-K the scan throws out only its own pages. CLOCK held on for one round, then A went.

> **Why did CLOCK spare A and B at first?** Slate's version does not set the bit for scans, only for lookups. So 1 and 2 went before A. That is an addition of Slate's; a textbook CLOCK would behave like LRU here.

### Correlated references

A thread that reads a page and changes it at once uses it twice, but for *one* purpose. Counted naively, every page would soon have two uses. So uses in quick succession count as one. The *correlated period* says what is quick; in Slate, 8 accesses to the shard.

### How the victim is found quickly

The obvious way looks at every frame and computes its distance: O(n) for each eviction. With 2,000 frames, that cost 500 ns when I rebuilt it for comparison.

**The observation.** As long as any page has fewer than K uses, it comes before all others; and among those, the *oldest* is wanted. So a linked list of "cold" pages in order of use gives the victim in O(1). Only if there is no cold page must all be searched, and since the pool is divided into shards of about 64 frames, even that is short.

Same victims, 18 ns in place of 500 at 2,000 frames. [Chapter 16](16_performance_engineering.md) has the measurements, and says which of the project's own figures can be checked.

### Where Slate differs from the paper

| Paper | Slate | Consequence |
|---|---|---|
| Keeps the history of evicted pages for a while | Forgets it with the frame | A page that returns now and then never becomes "hot" |
| The period is time | The period is accesses to the shard | Depends on the load |
| All uses count | Scans never do | Safer against flooding |

### Which one is right?

| Pattern | LRU | CLOCK | LRU-K | Reason |
|---|---|---|---|---|
| Some pages far more popular | good | good | better | frequency counts |
| Scans between lookups | bad | bad | good | see the trace |
| One loop slightly larger than memory | worst possible | same | same | always evicts what comes next |
| A working set that changes | good | good | slower to adapt | old merit counts |

The third line is a good interview question. With 4 frames and pages 1 to 5 in a circle, LRU *never* hits. Evicting the *most* recently used one would hit 3 of 4 times.

## 7.6 Shards

If one latch protected the page table, every page access of every thread would queue there. Slate divides the pool: page *p* always belongs to shard hash(*p*) mod *n*. Each shard is a complete small pool.

[`BufferPoolManager::Create`](../../src/buffer/buffer_pool_manager.cpp#L344) chooses *n*: one shard per 64 frames, but between 1 and 16 per core, rounded down to a power of two. For 64 MiB on 8 cores: 128 shards of 64 frames.

**A power of two,** since then "modulo" is a single `and`.

**The price.** Balance. A shard may be full of pinned pages while its neighbour is empty; the fetch then fails with `kBufferPoolFull`. And each shard chooses its victim among 64 pages instead of 8,192, so the choice is a little less good. How much less was not measured.

## 7.7 Reading without a pin

A tree's root is read by every lookup of every thread. To pin it, one increments a counter, that is, *writes*. The processor core that writes needs the memory line for itself, so it travels from core to core, some 50 to 100 ns each time. Reading 8 KiB in parallel is no trouble at all; counting the readers is.

[`BufferPoolManager::TryReadUnpinned`](../../src/buffer/buffer_pool_manager.h#L133) avoids it. Each thread has a mark *of its own*, where it writes which frame it is reading.

| Reader | Writer or evictor |
|---|---|
| 1. my mark := this frame | 1. `readable_as` := nothing |
| 2. does the frame still hold my page? | 2. does any mark name the frame? |
| no → give up, take the ordinary way | yes → wait |
| yes → read | no → go ahead |
| 3. my mark := nothing | |

Both *write first, then look*. Whatever the order of these four steps, at least one of them sees the other. [Chapter 5](05_concurrency_and_synchronisation.md) goes through all the orders, and explains why each step must be `memory_order_seq_cst`.

The idea is known as *hazard pointers* (Michael, 2004). It moves the work from the reader to the writer, which is right for pages that are read a million times for each change.

## 7.8 Log first

[`BufferPoolShard::FlushFrameLocked`](../../src/buffer/buffer_pool_manager.cpp#L86) calls `EnsureFlushed(page LSN)` before it writes. These three lines carry the whole of recovery.

**What if they were missing?** Transaction 5 changes page 7, not committed. The pool evicts page 7 and writes it. The power fails. On the disk there is a change of an unfinished transaction, and *no record* that says how to undo it.

In the same function there is another order to notice: the page is marked clean *before* it is written. Someone may change it during the write and mark it dirty again; the mark then survives. Cleared afterwards, that change would be forgotten.

## 7.9 The guards

Every fetch must be followed by exactly one release, on every path, also those that return early because of an error. By hand, someone forgets it, and the failure appears hours later as "buffer pool full" somewhere else.

[`PageGuard`](../../src/buffer/page_guard.h#L26), [`ReadPageGuard`](../../src/buffer/page_guard.h#L78) and [`WritePageGuard`](../../src/buffer/page_guard.h#L115) release in their destructors. That is RAII, [chapter 4](04_memory_and_object_lifetime.md). Two details:

- The latch is released *before* the pin. Otherwise the frame could be given to another page while still latched.
- `mutable_data()` marks the page as dirty. You cannot get writable bytes and forget to say so.

## 7.10 What could go wrong next

**R-33.** `FlushAll` writes pinned pages without taking their latch. Nobody may be changing them at that moment. Today this holds, since the engine flushes only when no transaction is open. Whoever adds a checkpoint beside running transactions must change this first.

**R-37.** A *new* page goes to the file twice and is read back once, before anyone has put anything in it.

## 7.11 Build your own

1. **One latch, no reading outside it.** A hash map, a vector of frames, LRU by `std::list`. 80 lines. Test: a random sequence against a `std::map` of pages.
2. **Guards.** Make the pin count private.
3. **Release the latch during I/O.** Now you need `kLoading` and a condition variable. Write the test of section 7.4 *first*, and see it fail.
4. **LRU-K behind an interface.** Check the trace of section 7.5.
5. **Shards.** Measure before and after, with 1 and 8 threads.

Steps 1 and 2 take an evening. Step 3 is where the interviews are won.

## 7.12 Common mistakes

1. *"Pinned means locked."* No, see 7.3.
2. *"The dirty page of an open transaction must not be written."* It may, if its log is on the disk: *steal*.
3. *"Commit writes the changed pages."* It writes the log: *no force*.
4. *"LRU is optimal if the past is like the future."* For a loop it is the worst possible.
5. *"A read lock on the page table is enough for a hit."* The pin count and the replacer change too.

## 7.13 Questions

1. *What happens if all frames of a shard are pinned?* `kBufferPoolFull`, the statement fails and is undone. A thread pins at most a few pages, so with 64 frames per shard it takes many threads.
2. *Why does the disk manager compute the checksum and not the pool?* So that no way to the disk avoids it.
3. *How would you find a pin leak?* In tests, assert at the end that all pin counts are zero. In production, write down for each pin where it was taken.
4. *Would a pool of 90% of the memory be good?* Sorting and hashing also need memory, and in Slate those have no limit.
