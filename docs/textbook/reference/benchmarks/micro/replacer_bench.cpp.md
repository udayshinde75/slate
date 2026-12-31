# `benchmarks/micro/replacer_bench.cpp`

**Why it exists.** Compares LRU, CLOCK and LRU-K on the same sequences of page accesses. The basis of ADR-0002. Results and a critique: [chapter 16](../../../16_performance_engineering.md).

**How.** No pool and no disk: a hash table says which page is in which frame, and only the policy decides. So the hit rates are exactly repeatable (fixed seeds), while the times contain the hash table too.

| Sequence | |
|---|---|
| uniform | Every page equally likely; no policy can do better than chance |
| Zipf, θ = 0.99 | A few pages very often |
| scan mix | 200 accesses to a hot set, then 300 to 499 of a scan, repeated |

**What to keep in mind.**

- About two thirds of the accesses in the scan mix belong to the scan, and most of those can never be hits. So 32.76% is close to the highest possible value, not poor.
- Scan accesses carry the mark `kScan`. The policies may use it; the comparison is thus of policy *and* mark.
- In the table heading "% of working set" is relative to *all* pages (42,000), not to the 2,000 hot ones.
- A single thread. Nothing is said about latches.
- One run, no spread.

### `Ref`

<!--facts-->**Where** [replacer_bench.cpp:28–31](../../../../../benchmarks/micro/replacer_bench.cpp#L28)<!--/facts-->

A page and the kind of access.

### `Zipf`

<!--facts-->**Where** [replacer_bench.cpp:34–56](../../../../../benchmarks/micro/replacer_bench.cpp#L34)<!--/facts-->

Random numbers by Zipf's law, from a precomputed cumulative distribution and binary search.

### `Outcome`

<!--facts-->**Where** [replacer_bench.cpp:98–101](../../../../../benchmarks/micro/replacer_bench.cpp#L98)<!--/facts-->

Hit rate and time per access.

| Function | Defined | What it does |
|---|---|---|
| `Zipf::Zipf`, `Zipf::operator()` | [replacer_bench.cpp:36–45](../../../../../benchmarks/micro/replacer_bench.cpp#L36), [replacer_bench.cpp:46–50](../../../../../benchmarks/micro/replacer_bench.cpp#L46) | Prepare; draw one. |
| `MakeUniform`, `MakeZipfian`, `MakeScanMix` | [replacer_bench.cpp:58–66](../../../../../benchmarks/micro/replacer_bench.cpp#L58), [replacer_bench.cpp:68–74](../../../../../benchmarks/micro/replacer_bench.cpp#L68), [replacer_bench.cpp:79–96](../../../../../benchmarks/micro/replacer_bench.cpp#L79) | The three sequences. |
| `Simulate` | [replacer_bench.cpp:103–147](../../../../../benchmarks/micro/replacer_bench.cpp#L103) | Plays a sequence through one policy. |
| `RunSuite` | [replacer_bench.cpp:149–171](../../../../../benchmarks/micro/replacer_bench.cpp#L149) | A table for one sequence and several sizes. |
| `RunCostSuite` | [replacer_bench.cpp:173–180](../../../../../benchmarks/micro/replacer_bench.cpp#L173) | Time per access, Zipf, 2,000 frames. |
| `Main`, `main` | [replacer_bench.cpp:182–200](../../../../../benchmarks/micro/replacer_bench.cpp#L182), [replacer_bench.cpp:205](../../../../../benchmarks/micro/replacer_bench.cpp#L205) | Runs all. |
