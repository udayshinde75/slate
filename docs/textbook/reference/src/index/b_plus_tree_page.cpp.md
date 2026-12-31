# `src/index/b_plus_tree_page.cpp`

**Why it exists.** The operations of [`b_plus_tree_page.h`](b_plus_tree_page.h.md).

### `LeafView::LowerBound`

<!--facts-->**Where** [b_plus_tree_page.cpp:48–60](../../../../../src/index/b_plus_tree_page.cpp#L48) · **Called by** `BPlusTree::Seek`, `BPlusTree::SeekLast`, `LeafPage::Insert`, `LeafView::Find` · **Calls** `CompareKeys`, `LeafView::KeyAt`, `NodeView::key_count` · **Runs in the tests** 4,150,729<!--/facts-->

Binary search: the first position whose key is not smaller. **Invariant:** everything left of `lo` is smaller, everything from `hi` on is not. O(log n) comparisons; 542 entries need at most 10. Each jumps to a slot and then to its key, two cache lines. Storing the first bytes of the key in the slot would save most of the second jumps.

### `InternalView::FindChildIndex`

<!--facts-->**Where** [b_plus_tree_page.cpp:166–179](../../../../../src/index/b_plus_tree_page.cpp#L166) · **Called by** `BPlusTree::StepDown`, `InternalPage::InsertChild` · **Calls** `CompareKeys`, `InternalView::KeyAt`, `InternalView::child_count` · **Runs in the tests** 1,397,173<!--/facts-->

The last child whose separator is at most the key. A key *equal* to a separator goes right, since a leaf split leaves the separator in the right leaf.

### `LeafPage::Insert`

<!--facts-->**Where** [b_plus_tree_page.cpp:94–121](../../../../../src/index/b_plus_tree_page.cpp#L94) · **Called by** `BPlusTree::Insert`, `BPlusTree::RedoIndexRecord`, `LeafPage::LoadAll` · **Calls** `LeafView::FreeBytes`, `LeafView::LowerBound`, `NodeView::free_ptr`, `NodeView::key_count`, `RID::Encode`, `Status::OutOfRange`, `StoreU16` · **Runs in the tests** 2,532,494<!--/facts-->

1. Too little room in the gap: `kOutOfRange`; the tree then splits.
2. Find the place, move the later slots one to the right.
3. Copy the key to the lower end of the key area, write the slot.

O(log n + n) with a very small second part. It checks neither for duplicates nor whether dead space could be reclaimed; the latter is R-1.

### `LeafPage::RemoveAt`

<!--facts-->**Where** [b_plus_tree_page.cpp:123–136](../../../../../src/index/b_plus_tree_page.cpp#L123) · **Called by** `BPlusTree::RedoIndexRecord`, `BPlusTree::Remove` · **Calls** `NodeView::key_count`, `Status::OutOfRange`, `StoreU16` · **Runs in the tests** 289,061<!--/facts-->

Closes the gap in the slots. The key's bytes stay as waste. The comment says `LoadAll` reclaims them "the next time the node is rebuilt", but nothing triggers that in a leaf that is only inserted into and deleted from.

### `LeafPage::LoadAll`, `InternalPage::LoadAll`

<!--facts-->**Where** [b_plus_tree_page.cpp:138–150](../../../../../src/index/b_plus_tree_page.cpp#L138) · **Called by** `BPlusTree::Rebalance`, `BPlusTree::SplitLeafAndInsert` · **Calls** `LeafPage::Insert`, `Status::OutOfRange`, `StoreU16` · **Runs in the tests** 9,294<!--/facts-->

<!--facts-->**Where** [b_plus_tree_page.cpp:262–291](../../../../../src/index/b_plus_tree_page.cpp#L262) · **Called by** `BPlusTree::InsertIntoParent`, `BPlusTree::Rebalance`, `InternalPage::InitRoot` · **Calls** `Status::OutOfRange`, `StoreU16`, `StoreU32` · **Runs in the tests** 1,446<!--/facts-->

Fill a node from a list. All splits and merges use them: simple instead of the fastest, which is right for rare operations. The leaf version calls `Insert` for each entry, with a needless search each time.

| Function | Defined | What it does |
|---|---|---|
| `InitCommon` | [b_plus_tree_page.cpp:19–30](../../../../../src/index/b_plus_tree_page.cpp#L19) | Header and node header of an empty node. |
| `LeafView::KeyAt`, `LeafView::RidAt` | [b_plus_tree_page.cpp:37–41](../../../../../src/index/b_plus_tree_page.cpp#L37), [b_plus_tree_page.cpp:43–46](../../../../../src/index/b_plus_tree_page.cpp#L43) | An entry. A wrong index stops the program. Positions read from the page are not checked, relying on the checksum. |
| `LeafView::Find` | [b_plus_tree_page.cpp:62–66](../../../../../src/index/b_plus_tree_page.cpp#L62) | Exact match, or `key_count()`. |
| `LeafView::UsedBytes`, `LeafView::FreeBytes` | [b_plus_tree_page.cpp:68–70](../../../../../src/index/b_plus_tree_page.cpp#L68), [b_plus_tree_page.cpp:71–74](../../../../../src/index/b_plus_tree_page.cpp#L71) | See the header page. |
| `LeafView::ExtractAll` | [b_plus_tree_page.cpp:76–85](../../../../../src/index/b_plus_tree_page.cpp#L76) | Copies all entries; one allocation per key. |
| `LeafPage::Initialize` | [b_plus_tree_page.cpp:90–92](../../../../../src/index/b_plus_tree_page.cpp#L90) | An empty leaf. |
| `InternalView::KeyAt`, `InternalView::ChildAt` | [b_plus_tree_page.cpp:155–159](../../../../../src/index/b_plus_tree_page.cpp#L155), [b_plus_tree_page.cpp:161–164](../../../../../src/index/b_plus_tree_page.cpp#L161) | An entry; no key for slot 0. |
| `InternalView::UsedBytes`, `InternalView::FreeBytes`, `InternalView::ExtractAll` | [b_plus_tree_page.cpp:181–183](../../../../../src/index/b_plus_tree_page.cpp#L181), [b_plus_tree_page.cpp:184–188](../../../../../src/index/b_plus_tree_page.cpp#L184), [b_plus_tree_page.cpp:190–204](../../../../../src/index/b_plus_tree_page.cpp#L190) | As in the leaf. |
| `InternalPage::Initialize` | [b_plus_tree_page.cpp:209–212](../../../../../src/index/b_plus_tree_page.cpp#L209) | An empty inner node of the given level. |
| `InternalPage::InitRoot` | [b_plus_tree_page.cpp:214–220](../../../../../src/index/b_plus_tree_page.cpp#L214) | Two children and a separator. |
| `InternalPage::InsertChild` | [b_plus_tree_page.cpp:222–247](../../../../../src/index/b_plus_tree_page.cpp#L222) | A new child to the right of the one that was split. |
| `InternalPage::RemoveAt` | [b_plus_tree_page.cpp:249–260](../../../../../src/index/b_plus_tree_page.cpp#L249) | Removes a child and its separator. |

## Tests

`tests/unit/index/b_plus_tree_test.cpp`.
