# `src/buffer/replacer/lru_k_replacer.h`

**Why it exists.** LRU asks when a page was last used. LRU-K asks when it was used *K times ago*, with K = 2 here. A page used only once has no second-last use; its distance is infinite and it goes first. So a scan, which uses each page once, evicts its own pages and not the ones everybody needs. O'Neil, O'Neil and Weikum, SIGMOD 1993.

### `LruKReplacer`

<!--facts-->**Where** [lru_k_replacer.h:34–78](../../../../../../src/buffer/replacer/lru_k_replacer.h#L34)<!--/facts-->

| Member | Purpose |
|---|---|
| `now_` | A clock that counts accesses. Not real time, so tests are repeatable |
| `k_`, `correlated_period_` | |
| `entries_` | One per frame |
| `cold_head_`, `cold_tail_` | List of the *cold* candidates, oldest first |
| `size_` | Number of candidates |

**Cold and hot.** Cold: fewer than K uses on record. Hot: K or more.

**The optimisation.** Finding the greatest distance means looking at all frames. But as long as there is a cold candidate, it comes before all hot ones; and among cold ones, the oldest is wanted. A list in that order gives the victim at once. Only when all candidates are hot is the search necessary, and since the pool was split into shards of about 64 frames, even that is short. The comment gives 924 ns before the change; [chapter 16](../../../../16_performance_engineering.md) examines the figures.

**Correlated uses.** Several uses in quick succession belong to one action. Otherwise a scan that touches a page twice would make it hot. Uses less than 8 ticks after the previous one do not count.

**Differences from the paper (R-29).**
1. The paper keeps the history of evicted pages for a while, to recognise one that returns. Slate forgets it at once, so a page used every 10,000 accesses in a pool of 8,192 frames never gets hot.
2. The paper's period is time; here it is accesses *to this shard*. Its effect depends on how busy the others are.
3. A scan never adds to the history. That is an addition of Slate's own, and makes the second-use rule stricter for scans.

### `LruKReplacer::Entry`

<!--facts-->**Where** [lru_k_replacer.h:48–64](../../../../../../src/buffer/replacer/lru_k_replacer.h#L48)<!--/facts-->

| Member | Purpose |
|---|---|
| `history`, `head`, `count` | The last K times, as a ring |
| `last_access` | The last use, counted or not |
| `evictable`, `known` | |
| `prev`, `next`, `in_cold` | Its place in the cold list |

`history` is a `std::vector` of two numbers: a separate allocation per frame and one more jump in memory. An array of fixed size would be faster, if K were fixed at compile time.

| Function | Defined | What it does |
|---|---|---|
| `LruKReplacer::Size` | [lru_k_replacer.h:42](../../../../../../src/buffer/replacer/lru_k_replacer.h#L42) | Number of candidates. |
| `LruKReplacer::Name` | [lru_k_replacer.h:43](../../../../../../src/buffer/replacer/lru_k_replacer.h#L43) | `LRU-K`. |
| `LruKReplacer::Entry::KthMostRecent` | [lru_k_replacer.h:63](../../../../../../src/buffer/replacer/lru_k_replacer.h#L63) | The oldest of the K recorded times. |
