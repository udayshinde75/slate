# `benchmarks/micro/btree_bench.cpp`

**Why it exists.** Three questions on the tree: what the uneven split brings, how long a lookup takes, how fast a scan is.

**Set-up.** All pages in memory, no syncing, no log. So this is computing time only; in the engine, inserting also writes log records.

**What to keep in mind.**

- `std::map` is "a floor, not a rival", the program itself says: it has no pages, no encoding, no latches.
- The text printed under the table still speaks of "3 page fetches: hash lookup, mutex, pin". Since commit `8b8eec9`, lookups read without a pin.
- All rows get the same RID, which does not matter here.
- In "encoding per lookup" and "pre-encoded", the second loop finds warm caches. That explains why it was once the faster of the two.

### `Fixture`

<!--facts-->**Where** [btree_bench.cpp:21–48](../../../../../benchmarks/micro/btree_bench.cpp#L21)<!--/facts-->

A directory of its own, disk manager, pool of 8,000 pages, a key of one `BIGINT`.

| Function | Defined | What it does |
|---|---|---|
| `Fixture::Fixture`, `Fixture::~Fixture` | [btree_bench.cpp:27–40](../../../../../benchmarks/micro/btree_bench.cpp#L27), [btree_bench.cpp:41–46](../../../../../benchmarks/micro/btree_bench.cpp#L41) | Set up, clean up. |
| `Fixture::Key` | [btree_bench.cpp:47](../../../../../benchmarks/micro/btree_bench.cpp#L47) | Encodes a number. |
| `Ns` | [btree_bench.cpp:17–19](../../../../../benchmarks/micro/btree_bench.cpp#L17) | Nanoseconds per operation. |
| `Consume` | [btree_bench.cpp:69–71](../../../../../benchmarks/micro/btree_bench.cpp#L69) | An empty assembler instruction that "uses" a value, so that the compiler cannot remove the loop. |
| `SplitPolicy` | [btree_bench.cpp:50–65](../../../../../benchmarks/micro/btree_bench.cpp#L50) | 300,000 ascending keys, split in the middle and 90/10. |
| `Lookups` | [btree_bench.cpp:73–133](../../../../../benchmarks/micro/btree_bench.cpp#L73) | 300,000 random keys, 200,000 lookups, against `std::map`. |
| `RangeScan` | [btree_bench.cpp:135–149](../../../../../benchmarks/micro/btree_bench.cpp#L135) | A scan over 300,000 entries. |
| `Main`, `main` | [btree_bench.cpp:151–157](../../../../../benchmarks/micro/btree_bench.cpp#L151), [btree_bench.cpp:162](../../../../../benchmarks/micro/btree_bench.cpp#L162) | Runs all. |
