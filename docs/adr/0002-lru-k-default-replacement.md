# ADR-0002: LRU-K (K=2) as the default replacement policy

## Status
Accepted (2026-07-29).

## Context
Three policies were implemented behind a common `Replacer` interface and measured on a trace-driven
simulator (`benchmarks/micro/replacer_bench.cpp`, 2M references per trace).

**Hit rate, hot working set with an interleaved sequential scan** — the workload that discriminates:

| pool | LRU | CLOCK | LRU-K |
|---|---|---|---|
| 250 frames | 13.42% | 13.58% | **23.57%** |
| 1000 frames | 20.10% | 21.87% | **29.42%** |
| 4000 frames | 25.97% | 27.62% | **32.76%** |

**Zipfian (θ=0.99)**, realistic OLTP skew:

| pool | LRU | CLOCK | LRU-K |
|---|---|---|---|
| 500 frames | 51.90% | 50.75% | **60.55%** |
| 2000 frames | 68.48% | 67.52% | **74.19%** |

**Uniform random**: all three within 0.02 percentage points of each other, as theory predicts — with
no locality there is nothing for a policy to exploit.

The mechanism is the one LRU-K was designed for. LRU asks "when was this page last touched?", which
cannot distinguish a page dragged in once by a passing scan from a page touched constantly by an
index descent. LRU-K asks "when was this page touched K times ago?"; a page with fewer than K
accesses has infinite backward-K-distance and is reclaimed first, so a scan stops evicting the
working set.

## Decision
Default to **LRU-K with K=2** and a correlated reference period of 8 logical ticks. CLOCK and LRU
remain available via `BufferPoolOptions::policy`, and all three are held to one contract by a shared
typed conformance suite.

Correlated-reference damping is not optional: without it, a scan that touches a page twice in quick
succession (header then body) would earn full K-history and defeat the policy entirely. There is a
test for exactly this.

## Consequences
The first implementation searched for a victim by scanning every frame for the largest
backward-K-distance. The benchmark measured **924 ns per reference — 24x LRU's 38 ns**, which is not
shippable.

The fix follows from the algorithm rather than working around it: a cold frame (fewer than K
accesses) always outranks every hot frame, so keeping the evictable cold frames in an LRU-ordered
intrusive list makes the common eviction O(1). The scan is reached only when every evictable frame
is hot.

| | before | after |
|---|---|---|
| ns / reference | 923.9 | **32.8** |
| hit rates | — | byte-identical |

28x faster, and now cheaper than LRU (39.1 ns), because LRU performs list surgery on *every* hit
while LRU-K only repositions cold frames. Hit rates were unchanged to the digit, which the
randomised model test and the policy-specific tests both confirm.

Remaining cost: the hot-frame fallback scan is still O(frames-per-shard). It is only reached when
the working set genuinely fits in memory, where evictions are rare by definition. Revisit with a
bucketed victim search only if a profile says so.

## Alternatives considered
- **LRU.** The baseline. Simple and predictable, but sequential flooding costs it 2.5x hit rate on
  the scan workload, and its per-hit list surgery is the contention bottleneck under concurrency.
- **CLOCK.** Cheaper hits than LRU (a reference bit rather than a list move), and it does beat LRU
  slightly on the scan mix once scan-typed accesses are excluded from setting the bit. But it
  approximates LRU, so it inherits the same blind spot.
- **2Q / ARC.** ARC is adaptive and would likely match or beat LRU-K, but it is patent-encumbered
  historically and materially more complex. Revisit if LRU-K's fixed K proves wrong for real
  workloads.
