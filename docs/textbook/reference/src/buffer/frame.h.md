# `src/buffer/frame.h`

**Why it exists.** One place in the buffer pool: 8 KiB for a page and what one must know about it. **Used by** the pool and the guards.

### `FrameState`

<!--facts-->**Where** [frame.h:17–21](../../../../../src/buffer/frame.h#L17)<!--/facts-->

`kFree`: no page. `kLoading`: input *or output* is running; others must wait. `kValid`: a readable page. The comment mentions only reading; `FlushFrameLocked` uses the state for writing as well.

### `Frame`

<!--facts-->**Where** [frame.h:36–64](../../../../../src/buffer/frame.h#L36)<!--/facts-->

| Member | Purpose | Protected by |
|---|---|---|
| `data` | A window into the pool's memory | Fixed for ever |
| `readable_as` | The page that may be read without pin and latch | Atomic |
| `spared` | How often the frame is still passed over when a victim is wanted | Atomic |
| `page_id`, `pin_count`, `is_dirty`, `state` | Bookkeeping | The shard's latch |
| `latch` | Protects the *contents* of the page | Itself |
| `shard` | Where the frame belongs | Fixed |

**Two locks for two things.** The shard's latch protects the bookkeeping and is held for nanoseconds. The frame's latch protects the page and is held as long as someone reads or writes it. If one lock did both, all threads would wait for a slow reader of one page.

**Pin or latch?** A *pin* says "do not throw the page out". A *latch* says "do not change it now". Holding a pin without a latch is allowed, a latch without a pin is not.

**Alignment.** `alignas(128)` in two places divides the frame into a part that is read much and written seldom, and one that changes at every access. 128 bytes is the unit in which Apple's processors exchange memory between cores. If both parts were in one unit, each pin would throw the other cores' copy of `readable_as` away: *false sharing*. The price: 384 bytes per frame (measured), 168 of them for `std::shared_mutex` on macOS.

**Neither copyable nor movable:** other threads hold pointers to it.

| Function | Defined | What it does |
|---|---|---|
| `Frame::Frame` | [frame.h:54](../../../../../src/buffer/frame.h#L54), [frame.h:55](../../../../../src/buffer/frame.h#L55) | An empty frame. |
| `Frame::operator=` | [frame.h:56](../../../../../src/buffer/frame.h#L56) | Forbidden. |

### `Frame::StopUnpinnedReads`

<!--facts-->**Where** [frame.h:59–63](../../../../../src/buffer/frame.h#L59) · **Called by** `BufferPoolShard::Evict`, `BufferPoolShard::FetchPage`, `WritePageGuard::WritePageGuard` · **Calls** `ReadMarks::WaitUntilUnread` · **Runs in the tests** 2,307,651<!--/facts-->

Forbids reading without a pin, then waits for those who are doing it. The order is what matters: forbid first, then look. If it were the other way round, a reader could begin between looking and forbidding. [`buffer_pool_manager.h`](buffer_pool_manager.h.md) shows both sides together.

## Tests

`tests/unit/buffer/buffer_pool_test.cpp`.
