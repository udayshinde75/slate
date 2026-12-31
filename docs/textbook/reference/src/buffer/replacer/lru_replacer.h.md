# `src/buffer/replacer/lru_replacer.h`

**Why it exists.** The textbook policy: evict the page not used for the longest time. In Slate, the yardstick for the others.

### `LruReplacer`

<!--facts-->**Where** [lru_replacer.h:19–47](../../../../../../src/buffer/replacer/lru_replacer.h#L19)<!--/facts-->

A doubly linked list of evictable frames, newest first. The links are frame *numbers* in an array, not pointers to separately allocated nodes: no allocation after construction, everything O(1), and compact in memory (*intrusive list*).

**Weakness: sequential flooding.** A scan over more pages than fit pushes every other page out, though it will never need its own again.

### `LruReplacer::Node`

<!--facts-->**Where** [lru_replacer.h:33–38](../../../../../../src/buffer/replacer/lru_replacer.h#L33)<!--/facts-->

`prev`, `next`, `linked`; `known` is set but never read.

| Function | Defined | What it does |
|---|---|---|
| `LruReplacer::Size` | [lru_replacer.h:27](../../../../../../src/buffer/replacer/lru_replacer.h#L27) | Length of the list. |
| `LruReplacer::Name` | [lru_replacer.h:28](../../../../../../src/buffer/replacer/lru_replacer.h#L28) | `LRU`. |
