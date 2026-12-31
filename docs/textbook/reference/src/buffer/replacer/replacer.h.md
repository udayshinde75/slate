# `src/buffer/replacer/replacer.h`

**Why it exists.** The question "which page goes?" separated from everything else in the pool, so that answers can be exchanged and compared. The *strategy* pattern. **Implemented by** LRU, CLOCK and LRU-K.

### `AccessType`

<!--facts-->**Where** [replacer.h:31–35](../../../../../../src/buffer/replacer/replacer.h#L31)<!--/facts-->

Why a page was fetched: `kLookup`, `kScan`, `kUnknown`. A page fetched by a scan will hardly be needed again soon; the policy may treat it accordingly. A hint from above that the operating system's cache never gets.

### `ReplacerPolicy`

<!--facts-->**Where** [replacer.h:37](../../../../../../src/buffer/replacer/replacer.h#L37)<!--/facts-->

Which policy. `kLruK` is the default; nothing but tests and benchmarks uses another.

### `Replacer`

<!--facts-->**Where** [replacer.h:41–53](../../../../../../src/buffer/replacer/replacer.h#L41)<!--/facts-->

**The contract.** Only frames marked evictable are offered. `Evict` returns nothing if there are none, and *forgets* the frame it returns. An access to an unknown frame introduces it, not evictable.

**No lock of its own:** the shard's latch protects it.

**Cost of the virtual calls:** one indirect jump, a nanosecond or two per access. A template parameter would save it, at the price of a pool per policy.

| Function | Defined | What it does |
|---|---|---|
| `Replacer::~Replacer` | [replacer.h:43](../../../../../../src/buffer/replacer/replacer.h#L43) | Virtual. |
| `Replacer::RecordAccess` | [replacer.h:45](../../../../../../src/buffer/replacer/replacer.h#L45) | The frame was used. |
| `Replacer::SetEvictable` | [replacer.h:46](../../../../../../src/buffer/replacer/replacer.h#L46) | It may, or may not, be evicted (not pinned / pinned). |
| `Replacer::Evict` | [replacer.h:47](../../../../../../src/buffer/replacer/replacer.h#L47) | Chooses a victim. |
| `Replacer::Remove` | [replacer.h:48](../../../../../../src/buffer/replacer/replacer.h#L48) | Forgets a frame. |
| `Replacer::Size` | [replacer.h:51](../../../../../../src/buffer/replacer/replacer.h#L51) | Number of candidates. |
| `Replacer::Name` | [replacer.h:52](../../../../../../src/buffer/replacer/replacer.h#L52) | For benchmarks. |

### `ReplacerConfig`

<!--facts-->**Where** [replacer.h:55–59](../../../../../../src/buffer/replacer/replacer.h#L55)<!--/facts-->

Number of frames, and K and the correlated period for LRU-K.

## Tests

`tests/unit/buffer/replacer_test.cpp`: the same set of tests for all three, then the special features of each.
