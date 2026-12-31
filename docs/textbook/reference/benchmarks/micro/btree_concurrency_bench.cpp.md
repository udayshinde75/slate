# `benchmarks/micro/btree_concurrency_bench.cpp`

**Why it exists.** How do inserting, looking up and a mixture of both grow with 1, 2, 4, 8 threads? Written as a baseline before finer latching of the tree, "without this, 'crabbing made it faster' is unfalsifiable".

**Refuses to measure on one core.** There, every "speed-up" would only be the cost of switching. A benchmark that knows its limits is worth imitating.

**What to keep in mind.** Computers with fast and slow cores (such as Apple's) do not become eight times faster with eight threads. All inserting threads here work on neighbouring keys, so on the same leaf: the worst case for writers.

### `Fixture`

<!--facts-->**Where** [btree_concurrency_bench.cpp:30–63](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L30)<!--/facts-->

A whole engine with log, without syncing, pool of 4,096 pages.

| Function | Defined | What it does |
|---|---|---|
| `Fixture::Fixture`, `Fixture::~Fixture` | [btree_concurrency_bench.cpp:36–53](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L36), [btree_concurrency_bench.cpp:54–59](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L54) | Set up, clean up. |
| `Fixture::Key` | [btree_concurrency_bench.cpp:60–62](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L60) | Encodes a number. |
| `Seconds` | [btree_concurrency_bench.cpp:28](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L28) | Duration in seconds. |
| `Throughput` | [btree_concurrency_bench.cpp:67–77](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L67) | Divides the work over threads, measures. The start of the threads is included. |
| `RunUncontendedCost` | [btree_concurrency_bench.cpp:82–96](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L82) | One thread; the only part that runs on one core. |
| `RunInsertScaling`, `RunLookupScaling` | [btree_concurrency_bench.cpp:98–112](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L98), [btree_concurrency_bench.cpp:114–134](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L114) | Only writing, only reading. |
| `RunMixed` | [btree_concurrency_bench.cpp:136–164](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L136) | 90% reading, 10% writing. |
| `Main`, `main` | [btree_concurrency_bench.cpp:166–200](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L166), [btree_concurrency_bench.cpp:205](../../../../../benchmarks/micro/btree_concurrency_bench.cpp#L205) | Runs all. |
