# 16. Performance engineering

What was measured, what the figures mean, and which claims can be checked. **Files:** `benchmarks/micro/`, `docs/history/benchmarks-*.md`.

## 16.1 How to measure

1. **A question first.** "Is LRU-K better than LRU when scans interrupt lookups?" can be answered. "Is Slate fast?" cannot.
2. **State the conditions:** computer, compiler, options, sizes.
3. **Several runs,** and give the range. One number without a range is an anecdote.
4. **Know what is in it.** Does the time contain making the data? Starting the threads?
5. **Prevent the compiler from removing it.** A loop whose result nobody uses vanishes.
6. **Compare with an expectation.** 20 ns for a hash lookup is plausible; 0.3 ns means the loop is gone.

All figures "here" come from an Apple M2 (4 fast, 4 slow cores), release build with link-time optimisation, three runs, on a computer that was also doing other things (load average 5 to 12). "Recorded" are those in the project's own files. On which computer *those* were made, the files do not say.

## 16.2 What a page costs

The unit in which to think about a database:

| | Time |
|---|---|
| Page in the pool, unpinned read | ~10 ns |
| Page in the pool, pin and latch | ~50–100 ns |
| Page in the *system's* cache | ~1–2 µs, of which nearly 1 µs is the checksum |
| Page on an SSD | ~100 µs |
| Sync | ~3,000 µs here |

*(The first two and the SSD are orders of magnitude, not measurements for this book.)*

From this one can predict nearly everything. A lookup in a tree of height 3, all in memory: three pages and some comparisons, 300 to 400 ns. A commit: one sync, so 300 per second.

## 16.3 LRU-K: the project's best-known figure

**The claim** (README, ADR-0002): finding a victim took 923.9 ns per access; a list of cold frames brought it to 32.8 ns, "28x faster", at equal hit rates.

**What can be checked?**

| Part | Verdict |
|---|---|
| Hit rates | **Confirmed,** digit for digit, in all 15 rows |
| 32.8 ns afterwards | **Confirmed in kind:** 16.6–16.8 ns here |
| LRU-K cheaper than LRU | **Confirmed:** LRU 23.5–24.4, CLOCK 26.1–26.3 here |
| 923.9 ns before | **Not directly checkable:** the slow version is not in the git history |
| "28x" | **Plausible, by reconstruction** |

For the last two I wrote the slow version again, as the ADR describes it, and compared, with the same sequence of accesses:

| Frames | All searched | With the list | Factor | Hit rate, both |
|---|---|---|---|---|
| 500 | 225 ns | 22 ns | 10 | 60.5523% |
| 2,000 | 500–509 ns | 18 ns | **28** | 74.1914% |
| 8,000 | 846–877 ns | 10.7 ns | 80 | 88.6077% |

At the size named, the factor is again 28. **What an honest sentence sounds like:** "The victim search went from O(n) to usually O(1); at 2,000 frames that is about 28 times, and I can show it."

**Read the table once more.** The factor depends on *n*. So "28x" without "at 2,000 frames" says nothing. And: since the pool was divided into shards of about 64 frames, the naive version would hurt much less today. *An optimisation can lose its importance through a later one.*

**The insight behind it** is worth more than the figure: do not search faster, but notice that *the answer is nearly always at the front of a list one can keep*.

### Are the hit rates fair?

| Pattern (pool) | LRU | CLOCK | LRU-K |
|---|---|---|---|
| Uniform (2,000 of 20,000) | 9.983% | 9.968% | 9.984% |
| Zipf (2,000 of 20,000) | 68.48% | 67.52% | **74.19%** |
| Hot set with scans (2,000) | 23.18% | 24.83% | **31.67%** |

*Uniform:* all equal, as they must be: a check of the benchmark itself.

*Scans:* two thirds of the accesses belong to scans, which can hardly ever hit. So 32% is close to the best possible.

**One reservation.** The accesses of a scan are *labelled* as such, and LRU-K and CLOCK use the label. LRU does not get to. So policy and label are measured together. A fair fourth column would be LRU that puts scanned pages at the end of its list.

**Second reservation.** It is a simulation: no disk, no threads. It measures the *decision*. That is just what it is for.

## 16.4 The tree

| | Recorded | Here |
|---|---|---|
| Insert | 1,681 ns | 729–746 ns |
| Lookup, key encoded beforehand | 1,356 ns | 338–396 ns |
| Lookup with encoding | 1,310 ns | 445–458 ns |
| `std::map`, lookup | 893 ns | 158–163 ns |
| Scan, per entry | 96 ns | 41 ns |
| Leaves, split in the middle / off-centre | 1,407 / 782 | the same |

**An oddity in the recorded column:** encoding *in addition* is faster than not encoding. That is impossible. The second loop ran with warm caches. Here the order is as expected. *A figure that contradicts reason is a hint about the measurement.*

**Is `std::map` a rival?** It is in memory only, has no pages, no latches, no encoding. The program calls it "a floor". Twice the time of the simplest imaginable structure is a good result for a tree that also lives on a disk.

**What is not in it:** the log. In the engine, every insert also writes a record.

## 16.5 Threads

| | 1 thread | 2 | 4 | 8 |
|---|---|---|---|---|
| Inserts | 1.76–2.15 M/s | 0.84–1.01 × | 1.38–1.69 × | 1.42–1.81 × |
| Lookups | 2.2–2.3 M/s | 1.53–1.62 × | 2.03–2.31 × | 1.47–1.68 × |
| 90% reading | 2.3–2.4 M/s | 1.56–1.60 × | 1.90–2.01 × | 1.33–1.54 × |

**From 4 to 8 it gets slower.** The second four cores are the slow ones, the computer had other work, and the fast ones wait for them.

**Why do lookups not reach 4 × with 4 threads?** The upper levels are read without writing anything shared. The *leaf* is still pinned and latched: two atomic writes to memory that others also use. **Amdahl:** with a share *s* that cannot run in parallel, the speed-up is at most 1/(*s* + (1 − *s*)/*n*). For 2.2 × at *n* = 4: *s* ≈ 27%.

**Through SQL,** each thread with its own connection, a million rows, two runs:

| | 1 thread | 2 | 4 | 8 |
|---|---|---|---|---|
| `SELECT v … WHERE id = ?`, as text | 239,000–247,000/s | 1.3–1.4 × | 2.0–2.1 × | 2.5–2.8 × |
| Scan of the whole table | 12/s | 1.9 × | 3.7 × | 4.2–4.8 × |

`COMPLETENESS.md` names 1.7 and 2.1 for lookups, 3.4 and 4 for scans: the same picture, a little more modest. *Scans* scale well since each page is copied once and then worked on privately. A lookup is about 4 µs of work, of which the tree is a tenth.

**Inserts,** in the tree alone: all threads write neighbouring keys, so into the same leaf. The worst case, chosen on purpose.

## 16.6 Whole tables

Two million rows, 18,852 pages:

| | Fits in the pool | Pool 12.6 × smaller |
|---|---|---|
| Insert, rows/s | 1.86–2.09 M | 1.48–1.59 M |
| Scan, rows/s | 63–91 M | 23–29 M |
| Scan, README | 82 M | 27 M |
| Scan, older history note | 10.68 M | 8.35 M |
| Pages read | 18,852 | 56,556 |

**Three observations.**

*The README's figures are confirmed.* The older note shows what the commit "Fetch each page once in a table scan" (`05920dc`) achieved: before it, every *row* fetched the page anew. How much of the difference is the commit and how much the computer cannot be separated without the old one.

*18,852 pages are read although everything fits.* That is R-37: a new page is written, then read back.

*The "small pool" does not measure a disk.* The pages come from the operating system's cache. For a real disk the pool must be small compared with *all* memory, or the cache switched off.

**"10x smaller"** says the program, "12x" the README; 18,852 / 1,500 is 12.6.

**Through SQL** the same work is far slower. `SELECT SUM(v) FROM t WHERE v < 50` over a million rows:

| Table | Rows/s |
|---|---|
| `(id INTEGER, v INTEGER)` | 11.4–11.7 M |
| the same with a `name VARCHAR(20)` that the query never mentions | **6.0 M** |

The second line shows what it costs that a scan decodes *all* columns: half the speed, for a text nobody asked for.

## 16.7 Commits

My own test, since the project has none: each thread inserts into its own table with autocommit, `F_FULLFSYNC`.

| Threads | Commits/s | Per sync |
|---|---|---|
| 1 | 281–351 | 1.0 |
| 2 | 358–399 | 1.1 |
| 4 | 800 (one run: 259) | 2.15 |
| 8 | 1,221–1,538 | 4.2 |
| 16 | 2,784–3,006 | 8.2 |
| any, without sync | 85,000–104,000 | |

Commits per sync grow with the threads, syncs per second stay the same: the signature of group commit. The run with 259 has no explanation; I report it because leaving it out would be a small lie.

**On *one* table** nothing of this would remain: the lock is held until after the sync, so nobody can join. That is the greatest practical limit of whole-table locks.

## 16.8 What an SQL statement costs

| | |
|---|---|
| `INSERT` of one row, no sync | ~10 µs (from the line above) |
| Insert into the heap alone | ~0.5 µs |
| Insert into the tree alone | ~0.7 µs |

About nine tenths of an `INSERT` are parser, binder, locks, plan, transaction. So **batches** help: `INSERT … VALUES (…), (…), …`. A cache for plans would be the next step.

*(This is an estimate from separate measurements, not a profile.)*

## 16.9 Slow for a reason

| Query | Time | Reason |
|---|---|---|
| `ORDER BY id LIMIT 1`, 600,000 rows | 26 ms | R-17: collects all entries |
| `id BETWEEN 5 AND 6` | whole table | R-21 |
| `FROM c, o WHERE c.id = o.customer`, 2,000 × 6,000 | 2.31 s instead of 0.13 | R-39 |
| 22 nested scalar subqueries | 6.3 s only for planning | R-16 |
| `DROP TABLE` with 596 pages | 2.05 s | R-10 |

None of them needs a profiler. All were found by asking for each algorithm: *how does this grow?*

## 16.10 What I would do next

1. The table above: factors of 10 to 10,000.
2. `std::map` → a hash table in joins and groupings: a factor of 2 to 4, I expect.
3. Decode only the columns needed: a factor of 2 in the measurement above.
4. Compute a page's checksum only on writing, not after each change in memory.
5. Release locks before the sync.
6. Only then: vectorise, SIMD, lock-free leaves.

**Rule.** First remove work that is not needed at all; then choose a better algorithm; then make it run faster. Point 6 is the most enjoyable and the least urgent.

## 16.11 Claims in the repository, checked

| Claim | Where | Verdict |
|---|---|---|
| LRU-K 28x faster | README, ADR-0002 | Reconstructed: right at 2,000 frames |
| Hit rates | ADR-0002 | Confirmed exactly |
| Insert 1.9 M rows/s, scan 82 M and 27 M | README | Confirmed: 1.86–2.09 M, 63–91 M, 23–29 M. The insert with the small pool was slower here, 1.48–1.59 M |
| Uniform accesses: all policies "within 0.02 points" | README, ADR-0002 | **Nearly:** up to 4,000 frames; at 8,000 it is 0.05 |
| SQL scan with filter and `SUM`, 11 M rows/s | README | Confirmed for a narrow table: 11.4–11.7 M |
| Reading with 4 and 8 threads: 1.7 and 2.1 times by key, 3.4 and 4 by scan | COMPLETENESS.md | Confirmed, slightly better here (16.5) |
| Lookup rates of the tree | history | Same order; twice to four times as fast here |
| "Cost-based choice of index **and join method**" | README | **Half right:** the index by cost, the join by a rule |
| "Explicit little-endian codec" | README | **Not quite:** the machine's own order, which is little-endian everywhere it runs |
| Index scan with `LIMIT` "reads ten rows" | comment, binder.cpp:2086 | **Wrong:** R-17 |

## 16.12 Questions

1. *Your benchmark got faster overnight. What do you do?* Suspect it. Has the compiler removed the work? Is the data in a cache?
2. *Mean or minimum?* The minimum for computing time (disturbances only add), percentiles for what users feel.
3. *How do you find out why it is slow?* A profiler for "where", counters for "how often", arithmetic for "should it be".
4. *Would you claim "28x" on a CV?* Yes, with the size, and with the sentence what was changed.
