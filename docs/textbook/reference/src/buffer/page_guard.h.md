# `src/buffer/page_guard.h`

**Why it exists.** Everyone who fetches a page must give it back. A forgotten pin shows only hours later, as "buffer pool full", and far from the cause. These classes tie the release to the end of a scope, as `std::unique_ptr` does with memory. **Used by** everything above the pool.

| Class | Holds | Releases |
|---|---|---|
| `PageGuard` | pin | pin |
| `ReadPageGuard` | pin + shared latch | latch, then pin |
| `WritePageGuard` | pin + exclusive latch | latch, then pin |

The order on release is important: without a pin the frame might be given to another page while the latch is still held.

### `PageGuard`

<!--facts-->**Where** [page_guard.h:26–75](../../../../../src/buffer/page_guard.h#L26)<!--/facts-->

**Members:** `pool_`, `frame_` (null = empty), `dirty_`. **Size:** 24 bytes.

`dirty_` is set by `mutable_data()`: whoever asks for writable bytes has said that the page changes. It reaches the frame only on release. In between, a page that is changing is still marked clean; that is harmless, as it is pinned.

### `ReadPageGuard`

<!--facts-->**Where** [page_guard.h:78–111](../../../../../src/buffer/page_guard.h#L78)<!--/facts-->

Composition, not inheritance: a read guard is not a pin that can also do something else. Latching happens in the constructor and may wait.

**Defaulted move constructor:** works because `PageGuard`'s move leaves an empty source, and `Drop` of an empty guard does nothing.

### `WritePageGuard`

<!--facts-->**Where** [page_guard.h:115–151](../../../../../src/buffer/page_guard.h#L115)<!--/facts-->

Also stops reading without a pin before anyone can change the page. The comment says "Marks the page dirty on release". It does not; only `mutable_data` and `MarkDirty` do.

**Move assignment** releases the old page *before* taking the new one, which has already been latched. While walking down a tree that means: both pages are held for a moment (*latch coupling*), which is what the tree wants.

**What the guards cannot prevent.** One thread latching the same page twice. With two write guards that is a certain standstill; with two read guards only if a writer comes between them. See the case study in [`table_heap.cpp`](../storage/table/table_heap.cpp.md).

| Function | Defined | What it does |
|---|---|---|
| `PageGuard::PageGuard` | [page_guard.h:28](../../../../../src/buffer/page_guard.h#L28), [page_guard.h:29](../../../../../src/buffer/page_guard.h#L29), [page_guard.h:32–35](../../../../../src/buffer/page_guard.h#L32), [page_guard.h:47](../../../../../src/buffer/page_guard.h#L47) | Empty; from pool and frame; moved. No copy. |
| `PageGuard::~PageGuard` | [page_guard.h:30](../../../../../src/buffer/page_guard.h#L30) | `Drop`. |
| `PageGuard::operator=` | [page_guard.h:37–45](../../../../../src/buffer/page_guard.h#L37), [page_guard.h:48](../../../../../src/buffer/page_guard.h#L48) | Drops its own, takes over the other. |
| `PageGuard::valid`, `PageGuard::page_id`, `PageGuard::frame` | [page_guard.h:50](../../../../../src/buffer/page_guard.h#L50), [page_guard.h:51–53](../../../../../src/buffer/page_guard.h#L51), [page_guard.h:69](../../../../../src/buffer/page_guard.h#L69) | Queries. |
| `PageGuard::data` | [page_guard.h:55](../../../../../src/buffer/page_guard.h#L55) | The bytes; the guard must not be empty (unchecked). |
| `PageGuard::mutable_data` | [page_guard.h:59–62](../../../../../src/buffer/page_guard.h#L59) | Writable bytes; marks dirty. |
| `PageGuard::MarkDirty` | [page_guard.h:64](../../../../../src/buffer/page_guard.h#L64) | Marks only. |
| `ReadPageGuard::ReadPageGuard` | [page_guard.h:80](../../../../../src/buffer/page_guard.h#L80), [page_guard.h:81–83](../../../../../src/buffer/page_guard.h#L81), [page_guard.h:86](../../../../../src/buffer/page_guard.h#L86), [page_guard.h:94](../../../../../src/buffer/page_guard.h#L94) | Latches shared. |
| `ReadPageGuard::~ReadPageGuard` | [page_guard.h:84](../../../../../src/buffer/page_guard.h#L84) | `Drop`. |
| `ReadPageGuard::operator=` | [page_guard.h:87–93](../../../../../src/buffer/page_guard.h#L87), [page_guard.h:95](../../../../../src/buffer/page_guard.h#L95) | Move assignment. |
| `ReadPageGuard::valid`, `ReadPageGuard::page_id`, `ReadPageGuard::data`, `ReadPageGuard::frame` | [page_guard.h:97](../../../../../src/buffer/page_guard.h#L97), [page_guard.h:98](../../../../../src/buffer/page_guard.h#L98), [page_guard.h:99](../../../../../src/buffer/page_guard.h#L99), [page_guard.h:100](../../../../../src/buffer/page_guard.h#L100) | Passed on. |
| `ReadPageGuard::Drop` | [page_guard.h:102–107](../../../../../src/buffer/page_guard.h#L102) | Unlatches, unpins. Harmless when repeated. |
| `WritePageGuard::WritePageGuard` | [page_guard.h:117](../../../../../src/buffer/page_guard.h#L117), [page_guard.h:118–122](../../../../../src/buffer/page_guard.h#L118), [page_guard.h:125](../../../../../src/buffer/page_guard.h#L125), [page_guard.h:133](../../../../../src/buffer/page_guard.h#L133) | Latches exclusively, stops unpinned reads. |
| `WritePageGuard::~WritePageGuard` | [page_guard.h:123](../../../../../src/buffer/page_guard.h#L123) | `Drop`. |
| `WritePageGuard::operator=` | [page_guard.h:126–132](../../../../../src/buffer/page_guard.h#L126), [page_guard.h:134](../../../../../src/buffer/page_guard.h#L134) | Move assignment. |
| `WritePageGuard::valid`, `WritePageGuard::page_id`, `WritePageGuard::data`, `WritePageGuard::mutable_data`, `WritePageGuard::MarkDirty` | [page_guard.h:136](../../../../../src/buffer/page_guard.h#L136), [page_guard.h:137](../../../../../src/buffer/page_guard.h#L137), [page_guard.h:138](../../../../../src/buffer/page_guard.h#L138), [page_guard.h:139](../../../../../src/buffer/page_guard.h#L139), [page_guard.h:140](../../../../../src/buffer/page_guard.h#L140) | Passed on. |
| `WritePageGuard::Drop` | [page_guard.h:142–147](../../../../../src/buffer/page_guard.h#L142) | Unlatches, unpins. |

## Tests

`buffer_pool_test.cpp`: release at the end of scope, moving, early and repeated release.
