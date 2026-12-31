# `src/index/b_plus_tree_page.h`

**Why it exists.** How a node of the tree lies in its 8 KiB. The tree's logic then works with "insert this key" and not with offsets. **Implemented in** [`b_plus_tree_page.cpp`](b_plus_tree_page.cpp.md).

```text
0        24        48                                             8192
| header | node    | slot 0 | slot 1 | …  →   free   ←  … key 1 | key 0 |
|        | header  |  sorted by key                in order of arrival  |
```

| Offset | Field |
|---|---|
| 24 | number of slots |
| 26 | where the key bytes begin |
| 28, 32 | next and previous leaf |
| 36, 44 | reserved for a B-link tree; unused |
| 40 | level, 0 = leaf |
| 42 | flags, unused |

A **leaf slot** (10 bytes): position and length of the key, and the RID. An **inner slot** (8 bytes): position, length, child page. An inner node with *n* keys has *n* + 1 children; the key of slot 0 is empty.

**Why slots?** To insert in sorted order, only small slots move, never the keys.

**Worked example: how wide is the tree?** An integer key takes 5 bytes. In a leaf: 5 + 10 = 15 bytes, so 8,144 / 15 = 542 entries. In an inner node: 13 bytes, 626 children. Three levels hold up to 626² × 542 ≈ 212 million keys. That is why a lookup among millions reads three pages, the upper ones from memory.

### `LeafEntry`, `InternalEntry`

<!--facts-->**Where** [b_plus_tree_page.h:52–55](../../../../../src/index/b_plus_tree_page.h#L52)<!--/facts-->

<!--facts-->**Where** [b_plus_tree_page.h:56–59](../../../../../src/index/b_plus_tree_page.h#L56)<!--/facts-->

An entry outside its page, with a key of its own. Used while splitting and merging.

### `NodeView`

<!--facts-->**Where** [b_plus_tree_page.h:62–81](../../../../../src/index/b_plus_tree_page.h#L62)<!--/facts-->

Reads what both kinds have in common. A view holds only the address; whoever makes one must hold the page.

### `LeafView`

<!--facts-->**Where** [b_plus_tree_page.h:86–103](../../../../../src/index/b_plus_tree_page.h#L86)<!--/facts-->

Reads a leaf.

**The weakness behind R-1 and R-2.** `UsedBytes` counts the space of deleted keys as used. `FreeBytes` only sees the gap in the middle. After many deletions a leaf looks full and is nearly empty, so it is neither merged nor written to.

### `LeafPage`

<!--facts-->**Where** [b_plus_tree_page.h:105–125](../../../../../src/index/b_plus_tree_page.h#L105)<!--/facts-->

Also writes. It inherits from the view and keeps a second, writable address to the same bytes. Inheritance here means "can also do everything a view can"; there are no virtual functions.

### `InternalView`, `InternalPage`

<!--facts-->**Where** [b_plus_tree_page.h:130–149](../../../../../src/index/b_plus_tree_page.h#L130)<!--/facts-->

<!--facts-->**Where** [b_plus_tree_page.h:151–167](../../../../../src/index/b_plus_tree_page.h#L151)<!--/facts-->

The same for inner nodes.

| Function | Defined | What it does |
|---|---|---|
| `NodeView::NodeView` | [b_plus_tree_page.h:64](../../../../../src/index/b_plus_tree_page.h#L64) | Remembers the page. |
| `NodeView::key_count`, `NodeView::free_ptr`, `NodeView::next_page`, `NodeView::prev_page`, `NodeView::level`, `NodeView::is_leaf` | [b_plus_tree_page.h:66](../../../../../src/index/b_plus_tree_page.h#L66), [b_plus_tree_page.h:67](../../../../../src/index/b_plus_tree_page.h#L67), [b_plus_tree_page.h:68](../../../../../src/index/b_plus_tree_page.h#L68), [b_plus_tree_page.h:69](../../../../../src/index/b_plus_tree_page.h#L69), [b_plus_tree_page.h:70](../../../../../src/index/b_plus_tree_page.h#L70), [b_plus_tree_page.h:71](../../../../../src/index/b_plus_tree_page.h#L71) | Header fields. |
| `NodeView::slot_size`, `NodeView::SlotAt` | [b_plus_tree_page.h:74–76](../../../../../src/index/b_plus_tree_page.h#L74), [b_plus_tree_page.h:77–79](../../../../../src/index/b_plus_tree_page.h#L77) | Where a slot lies. |
| `LeafView::LeafView` | [b_plus_tree_page.h:88](../../../../../src/index/b_plus_tree_page.h#L88) | |
| `LeafView::IsUnderfull` | [b_plus_tree_page.h:100](../../../../../src/index/b_plus_tree_page.h#L100) | Less than half used. |
| `LeafPage::LeafPage` | [b_plus_tree_page.h:109](../../../../../src/index/b_plus_tree_page.h#L109) | |
| `LeafPage::set_next_page`, `LeafPage::set_prev_page` | [b_plus_tree_page.h:120](../../../../../src/index/b_plus_tree_page.h#L120), [b_plus_tree_page.h:121](../../../../../src/index/b_plus_tree_page.h#L121) | Sibling pointers. |
| `InternalView::InternalView` | [b_plus_tree_page.h:132](../../../../../src/index/b_plus_tree_page.h#L132) | |
| `InternalView::child_count` | [b_plus_tree_page.h:135](../../../../../src/index/b_plus_tree_page.h#L135) | Same field as `key_count`, which for inner nodes counts children. |
| `InternalView::IsUnderfull` | [b_plus_tree_page.h:144–146](../../../../../src/index/b_plus_tree_page.h#L144) | Also with fewer than two children. |
| `InternalPage::InternalPage` | [b_plus_tree_page.h:155–156](../../../../../src/index/b_plus_tree_page.h#L155) | |

## Tests

Only through the tree. A test of its own would have found that `RemoveAt` gives nothing back.
