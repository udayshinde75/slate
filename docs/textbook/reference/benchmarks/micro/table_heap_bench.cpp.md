# `benchmarks/micro/table_heap_bench.cpp`

**Why it exists.** Inserting and scanning 2 million rows, from the heap down to the file: once with a pool larger than the table, once with one about 12 times smaller.

**What to keep in mind.**

- Without SQL, transactions, log and syncing. A program that uses `INSERT` is much slower.
- "Pages read from disk" says 18,852 even when everything fits. That is true: `NewPage` writes each new page and then reads it back (**R-37**). With the small pool, pages come from the *operating system's* cache, so this is not the speed of a disk either.
- Making the random names is part of the inserting time.
- "Hit rate during scan" is the rate since the start, inserting included.

### `Fixture`

<!--facts-->**Where** [table_heap_bench.cpp:22–55](../../../../../benchmarks/micro/table_heap_bench.cpp#L22)<!--/facts-->

Directory, disk, pool, and a table of id, score and name.

| Function | Defined | What it does |
|---|---|---|
| `Fixture::Fixture`, `Fixture::~Fixture` | [table_heap_bench.cpp:28–48](../../../../../benchmarks/micro/table_heap_bench.cpp#L28), [table_heap_bench.cpp:49–54](../../../../../benchmarks/micro/table_heap_bench.cpp#L49) | Set up, clean up. |
| `Seconds` | [table_heap_bench.cpp:18–20](../../../../../benchmarks/micro/table_heap_bench.cpp#L18) | Duration in seconds. |
| `Run` | [table_heap_bench.cpp:57–124](../../../../../benchmarks/micro/table_heap_bench.cpp#L57) | One experiment: insert, flush, scan, print; checks the number of rows. |
| `Main`, `main` | [table_heap_bench.cpp:126–136](../../../../../benchmarks/micro/table_heap_bench.cpp#L126), [table_heap_bench.cpp:141](../../../../../benchmarks/micro/table_heap_bench.cpp#L141) | Both experiments. |
