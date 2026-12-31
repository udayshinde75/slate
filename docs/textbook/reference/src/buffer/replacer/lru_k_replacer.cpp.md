# `src/buffer/replacer/lru_k_replacer.cpp`

**Why it exists.** The policy described in [`lru_k_replacer.h`](lru_k_replacer.h.md).

### `LruKReplacer::RecordAccess`

<!--facts-->**Where** [lru_k_replacer.cpp:34–74](../../../../../../src/buffer/replacer/lru_k_replacer.cpp#L34) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `LruKReplacer::ColdPushBack`, `LruKReplacer::ColdUnlink` · **Runs in the tests** 5,151,213<!--/facts-->

1. The clock moves on.
2. A scan, or a use too close to the previous one: only `last_access` changes. A cold candidate moves to the end of its list.
3. Otherwise the time enters the ring. At K entries the frame leaves the cold list.

A page's *first* use is never "correlated", since that requires `count > 0`.

### `LruKReplacer::Evict`

<!--facts-->**Where** [lru_k_replacer.cpp:90–128](../../../../../../src/buffer/replacer/lru_k_replacer.cpp#L90) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `LruKReplacer::ColdUnlink`, `LruKReplacer::Entry::KthMostRecent` · **Runs in the tests** 183,997<!--/facts-->

1. No candidate: nothing.
2. Head of the cold list, if there is one: O(1).
3. Otherwise all entries: the greatest `now − KthMostRecent`; at a tie the older last use. O(frames in the shard).
4. The victim's history is deleted.

**Worked example,** K = 2, no correlated period, frames A, B, C, all unpinned after use. Accesses: A B A C B.

| Access | Time | A | B | C | Cold list |
|---|---|---|---|---|---|
| A | 1 | 1 | — | — | A |
| B | 2 | 1 | 2 | — | A B |
| A | 3 | 1,3 hot | 2 | — | B |
| C | 4 | 1,3 | 2 | 4 | B C |
| B | 5 | 1,3 | 2,5 hot | 4 | C |

First victim: C, from the list, although it was used *later* than A. LRU would have taken A. Next, all hot: A's second-last use was at 1, B's at 2; A has the greater distance and goes.

| Function | Defined | What it does |
|---|---|---|
| `LruKReplacer::LruKReplacer` | [lru_k_replacer.cpp:9–13](../../../../../../src/buffer/replacer/lru_k_replacer.cpp#L9) | Requires K ≥ 1. |
| `LruKReplacer::ColdUnlink` | [lru_k_replacer.cpp:15–22](../../../../../../src/buffer/replacer/lru_k_replacer.cpp#L15) | Out of the cold list. |
| `LruKReplacer::ColdPushBack` | [lru_k_replacer.cpp:24–32](../../../../../../src/buffer/replacer/lru_k_replacer.cpp#L24) | To its end: the most recent. |
| `LruKReplacer::SetEvictable` | [lru_k_replacer.cpp:76–88](../../../../../../src/buffer/replacer/lru_k_replacer.cpp#L76) | Candidate or not. A cold frame enters the list at the *end* on being released, whatever its `last_access`; since releases mostly follow uses, the order is nearly that of the last use. |
| `LruKReplacer::Remove` | [lru_k_replacer.cpp:130–139](../../../../../../src/buffer/replacer/lru_k_replacer.cpp#L130) | Forgets everything about a frame. |

## Tests

`replacer_test.cpp`. The most telling one: `ScanResistance.LruKBeatsLruWhenAScanCutsThroughAHotSet`.
