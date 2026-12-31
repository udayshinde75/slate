# `src/buffer/replacer/clock_replacer.h`

**Why it exists.** LRU made cheaper: instead of moving something in a list at each access, one bit is set.

### `ClockReplacer`

<!--facts-->**Where** [clock_replacer.h:19–39](../../../../../../src/buffer/replacer/clock_replacer.h#L19)<!--/facts-->

The frames form a circle with a hand. To evict, the hand moves on: a set bit is cleared (a *second chance*), a clear one means "this one". In effect it approximates LRU.

In Slate the policy could be better than textbook CLOCK, as scans set no bit. The usual advantage, that a hit needs no lock, is not used, since the shard's latch is held anyway.

### `ClockReplacer::Slot`

<!--facts-->**Where** [clock_replacer.h:31–34](../../../../../../src/buffer/replacer/clock_replacer.h#L31)<!--/facts-->

`evictable` and `referenced`.

| Function | Defined | What it does |
|---|---|---|
| `ClockReplacer::Size` | [clock_replacer.h:27](../../../../../../src/buffer/replacer/clock_replacer.h#L27) | Number of candidates. |
| `ClockReplacer::Name` | [clock_replacer.h:28](../../../../../../src/buffer/replacer/clock_replacer.h#L28) | `CLOCK`. |
