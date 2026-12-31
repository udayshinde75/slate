# `src/index/b_plus_tree.cpp`

**Why it exists.** The tree itself. **Structure of the file:** splitting rules, `StructureChange`, descent, insertion, removal, iteration, validation.

### `ChooseLeafSplit`

<!--facts-->**Where** [b_plus_tree.cpp:22–29](../../../../../src/index/b_plus_tree.cpp#L22) · **Called by** `BPlusTree::SplitLeafAndInsert` · **Runs in the tests** 2,746<!--/facts-->

In the middle, except when appending at the far right: then at 90 %. With ascending keys nothing is ever inserted into the left half again; split in the middle, all leaves would stay half empty.

### `FeasibleSplit`

<!--facts-->**Where** [b_plus_tree.cpp:35–54](../../../../../src/index/b_plus_tree.cpp#L35) · **Called by** `BPlusTree::InsertIntoParent`, `BPlusTree::Rebalance`, `BPlusTree::SplitLeafAndInsert` · **Calls** `FeasibleSplit::operator()` · **Runs in the tests** 4,046<!--/facts-->

Moves the wanted split point until both halves fit. Necessary because keys differ in length. `SLATE_CHECK(n >= 2)` seems safe: how could a full leaf hold fewer than two entries? If it is full of *deleted* keys (**R-1**).

### `StructureChange`

<!--facts-->**Where** [b_plus_tree.cpp:120–208](../../../../../src/index/b_plus_tree.cpp#L120)<!--/facts-->

**Purpose.** One split or merge, over all levels it reaches, as a unit.

**How.** Each page touched is latched exclusively and *copied*. All work is done on copies. At the end one log record with all images is written, then the copies go into the pages.

**What it gives.** (1) A crash finds the whole change or none. (2) An error in the middle, such as a full disk, simply throws the copies away. (3) No order of latching need be thought about: only one such change runs at a time, and all others hold at most one latch.

**What it costs.** 8 KiB per page copied twice, and full images in the log: a leaf split logs three to four pages, about 32 KiB.

**Members:** `pages_` in a `std::deque`, because `Page*` pointers are handed out and a vector would move its elements; `installed_`.

**Lifecycle.** Created, `Fetch`/`Allocate` as needed, `Install` once. Destroyed without `Install`: new pages are given back to the disk.

### `StructureChange::Page`

<!--facts-->**Where** [b_plus_tree.cpp:122–128](../../../../../src/index/b_plus_tree.cpp#L122)<!--/facts-->

Page number, guard, private image, and whether new or freed.

### `StructureChange::Install`

<!--facts-->**Where** [b_plus_tree.cpp:160–193](../../../../../src/index/b_plus_tree.cpp#L160) · **Called by** `BPlusTree::Create`, `BPlusTree::Remove`, `BPlusTree::SplitLeafAndInsert` · **Calls** `BufferPoolManager::DeletePageAfter`, `LogManager::Append`, `LogRecord::AddPageImage`, `LogRecord::BTreeSmo`, `PageHeader::Decode`, `PageHeader::Encode`, `SealPage`, `WritePageGuard::Drop`, `WritePageGuard::mutable_data` · **Runs in the tests** 5,483<!--/facts-->

1. One log record with all images. If that fails, nothing has happened.
2. **Count `changes` up** while all pages are latched and none has changed.
3. Copy the images in, set the LSN, seal.
4. Let go of all latches together.
5. Queue freed pages for deletion once the record is durable.

Why count before copying? A descending thread that sees the old counter *after* latching its leaf knows the leaf was still untouched then, because the change needs its latch.

### `BPlusTree::RedoIndexRecord`

<!--facts-->**Where** [b_plus_tree.cpp:68–89](../../../../../src/index/b_plus_tree.cpp#L68) · **Called by** `Engine::Open` · **Calls** `LeafPage::Initialize`, `LeafPage::Insert`, `LeafPage::RemoveAt`, `LeafView::Find`, `NodeView::free_ptr`, `NodeView::key_count`, `PageHeader::Decode` · **Runs in the tests** 239,054<!--/facts-->

Repeats one insertion or removal on a page during recovery. Repeating twice does no harm. If the page is not a leaf, it was freed later or reused; it is made into an empty leaf, and later records bring its true content.

### `BPlusTree::LogAndStamp`

<!--facts-->**Where** [b_plus_tree.cpp:91–102](../../../../../src/index/b_plus_tree.cpp#L91) · **Called by** `BPlusTree::Insert`, `BPlusTree::Remove` · **Calls** `LogManager::Append`, `PageHeader::Decode`, `PageHeader::Encode`, `SealPage` · **Runs in the tests** 954,988<!--/facts-->

Appends the record, writes its LSN into the page, seals. The page was changed *before* the record exists. That is allowed: the rule concerns the disk, and the pool checks the LSN before it writes.

**Potential risk.** If `Append` fails, the change is in the page and not in the log. In practice a log error stops the whole engine, and reopening recovers.

### `BPlusTree::StepDown`

<!--facts-->**Where** [b_plus_tree.cpp:233–261](../../../../../src/index/b_plus_tree.cpp#L233) · **Called by** `BPlusTree::DescendToLeaf`, `BPlusTree::FindLeaf` · **Calls** `BufferPoolManager::AllowUnpinnedReads`, `BufferPoolManager::FetchPageRead`, `BufferPoolManager::TryReadUnpinned`, `InternalView::ChildAt`, `InternalView::FindChildIndex`, `InternalView::child_count`, `LoadU16`, `NodeView::is_leaf`, `NodeView::level` and 4 more · **Runs in the tests** 1,778,853<!--/facts-->

One level down. First without pin and latch; otherwise fetch the page, check its type, choose the child, and allow the fast way for the next time.

### `BPlusTree::FindLeaf`

<!--facts-->**Where** [b_plus_tree.cpp:310–330](../../../../../src/index/b_plus_tree.cpp#L310) · **Called by** `BPlusTree::Lookup`, `BPlusTree::Seek`, `BPlusTree::SeekLast` · **Calls** `BPlusTree::DescendToLeaf`, `BPlusTree::StepDown`, `BufferPoolManager::FetchPageRead` · **Runs in the tests** 329,714<!--/facts-->

The leaf for a key, latched for reading. Notes `changes`, descends, latches the leaf, compares. Changed: again, up to four times, then under the structure latch, where nothing can change.

**Why not hold the parent until the child is latched** (*latch coupling*)? Then every lookup would latch the root, and that memory would travel between all cores. Here the upper levels are read without writing anything shared.

### `BPlusTree::Insert`

<!--facts-->**Where** [b_plus_tree.cpp:335–407](../../../../../src/index/b_plus_tree.cpp#L335) · **Called by** `ApplyToIndexes`, `BuildIndex`, `Engine::UndoIndexRecord`, `Lookups`, `RangeScan`, `RunInsertScaling`, `RunLookupScaling`, `RunMixed`, `RunUncontendedCost` and 1 more · **Calls** `BPlusTree::DescendToLeaf`, `BPlusTree::LogAndStamp`, `BPlusTree::SplitLeafAndInsert`, `BPlusTree::root_page_id`, `BufferPoolManager::FetchPageWrite`, `LeafPage::Insert`, `LeafView::Find`, `LogRecord::IndexInsert`, `NodeView::key_count` and 3 more · **Runs in the tests** 792,428<!--/facts-->

1. Key too long: `kOutOfRange`.
2. **Optimistic:** descend, latch the leaf exclusively, check `changes`, look for a duplicate, insert, log. Done in nearly all cases.
3. **Full:** take the structure latch, descend again and remember the path, try once more, since somebody may have split meanwhile. Then split.

**Cost.** O(log n), one leaf changed; a split about once per 270 random inserts with integer keys.

**Detail.** `mutable_data()` marks the page dirty even when the key turns out to be a duplicate; an unnecessary write later.

### `BPlusTree::SplitLeafAndInsert`

<!--facts-->**Where** [b_plus_tree.cpp:409–488](../../../../../src/index/b_plus_tree.cpp#L409) · **Called by** `BPlusTree::Insert` · **Calls** `BPlusTree::InsertIntoParent`, `BPlusTree::root_page_id`, `ChooseLeafSplit`, `CompareKeys`, `FeasibleSplit`, `InternalPage::InitRoot`, `InternalPage::Initialize`, `LeafEntrySize`, `LeafPage::Initialize` and 10 more · **Runs in the tests** 2,746<!--/facts-->

Takes all entries plus the new one, chooses the split point, fills two leaves, corrects the chain, gives the right leaf's first key to the parent.

**A leaf copies its separator up, an inner node pushes it up.** The leaf must keep the key, since it holds the RID. In an inner node the key is only a signpost and may move.

**When the root splits,** its content goes to *two* new pages and the root becomes their parent, so its page number stays.

**Two log records.** The images are only for redo. So that a rollback learns of the inserted key, a record "for undo only" comes first.

### `BPlusTree::InsertIntoParent`

<!--facts-->**Where** [b_plus_tree.cpp:490–549](../../../../../src/index/b_plus_tree.cpp#L490) · **Called by** `BPlusTree::SplitLeafAndInsert` · **Calls** `BPlusTree::root_page_id`, `CompareKeys`, `FeasibleSplit`, `InternalEntrySize`, `InternalPage::InitRoot`, `InternalPage::Initialize`, `InternalPage::InsertChild`, `InternalPage::LoadAll`, `InternalView::ExtractAll` and 5 more · **Runs in the tests** 2,666<!--/facts-->

Climbs the path and inserts the separator; splits full nodes. A loop, not a recursion.

### `BPlusTree::Remove`

<!--facts-->**Where** [b_plus_tree.cpp:554–606](../../../../../src/index/b_plus_tree.cpp#L554) · **Called by** `ApplyToIndexes`, `Engine::UndoIndexRecord` · **Calls** `BPlusTree::DescendToLeaf`, `BPlusTree::LogAndStamp`, `BPlusTree::Rebalance`, `BPlusTree::root_page_id`, `BufferPoolManager::FetchPageWrite`, `LeafPage::RemoveAt`, `LeafView::Find`, `LeafView::RidAt`, `LeafView::UsedBytes` and 7 more · **Runs in the tests** 257,552<!--/facts-->

Always under the structure latch, so removals go one at a time. If the leaf stays at least half full, only the slot is removed. Otherwise a structure change with `Rebalance`.

**R-2 begins here:** `used_after` includes the waste of earlier deletions. A leaf with 40 live and 500 dead entries counts as full, never merges, and can become empty.

### `BPlusTree::Rebalance`

<!--facts-->**Where** [b_plus_tree.cpp:608–731](../../../../../src/index/b_plus_tree.cpp#L608) · **Called by** `BPlusTree::Remove` · **Calls** `BPlusTree::root_page_id`, `FeasibleSplit`, `InternalEntrySize`, `InternalPage::Initialize`, `InternalPage::LoadAll`, `InternalPage::RemoveAt`, `InternalView::ChildAt`, `InternalView::ExtractAll`, `InternalView::IsUnderfull` and 14 more · **Runs in the tests** 2,431<!--/facts-->

1. Pair with the right sibling, or the left for the last child.
2. Everything fits in one node: merge into the left, free the right, remove the separator, continue with the parent.
3. Otherwise distribute evenly and replace the separator; if the new one is too long for the parent, leave all as it is.
4. If the root has one child left, it takes over that child's content, and the tree gets lower.

Between inner nodes, the separator comes *down* first, as the first child of the right node has no key of its own.

### `BPlusTree::Last`

<!--facts-->**Where** [b_plus_tree.cpp:742–762](../../../../../src/index/b_plus_tree.cpp#L742) · **Called by** `IndexScanExecutor::CollectDescending` · **Calls** `BPlusTree::DescendToLeaf`, `BufferPoolManager::FetchPageRead`, `NodeView::key_count`, `NodeView::next_page`, `ReadPageGuard::Drop`, `ReadPageGuard::data` · **Runs in the tests** 3<!--/facts-->

The last entry. Descends to the *first* leaf and walks the whole chain. The comment says a greatest key cannot be expressed; but following the last child at each level needs none. So `ORDER BY id DESC LIMIT 1` reads all leaves: O(n) instead of O(log n). **R-2:** an empty last leaf gives `End()`, as if the index were empty.

### `BPlusTree::SeekLast`

<!--facts-->**Where** [b_plus_tree.cpp:764–796](../../../../../src/index/b_plus_tree.cpp#L764) · **Called by** `IndexScanExecutor::CollectDescending` · **Calls** `BPlusTree::FindLeaf`, `CompareKeys`, `IndexIterator::operator--`, `LeafView::KeyAt`, `LeafView::LowerBound`, `NodeView::key_count`, `ReadPageGuard::Drop`, `ReadPageGuard::data`, `ReadPageGuard::page_id` · **Runs in the tests** 0<!--/facts-->

The last entry not greater than a key. Has the same mistake for an empty leaf: `if (count == 0) return End`. Stepping to the previous leaf would be right.

### `IndexIterator::Materialize`, `IndexIterator::MaterializeBackward`

<!--facts-->**Where** [b_plus_tree.cpp:833–854](../../../../../src/index/b_plus_tree.cpp#L833) · **Called by** `IndexIterator::IndexIterator`, `IndexIterator::operator++` · **Calls** `BPlusTree::pool`, `BufferPoolManager::FetchPageRead`, `IndexIterator::CheckIsLeaf`, `LeafView::KeyAt`, `LeafView::RidAt`, `NodeView::key_count`, `NodeView::next_page`, `ReadPageGuard::data`, `Status::operator=` · **Runs in the tests** 1,268,745<!--/facts-->

<!--facts-->**Where** [b_plus_tree.cpp:884–919](../../../../../src/index/b_plus_tree.cpp#L884) · **Called by** `IndexIterator::operator--` · **Calls** `BPlusTree::pool`, `BufferPoolManager::FetchPageRead`, `IndexIterator::CheckIsLeaf`, `LeafView::KeyAt`, `LeafView::RidAt`, `NodeView::key_count`, `NodeView::prev_page`, `ReadPageGuard::data`, `Status::operator=` · **Runs in the tests** 2,411<!--/facts-->

Load the current entry; at the end of a leaf go to the next, passing over empty ones. The backward version uses 0xFFFF for "the last entry, whatever that is". Its final `index_ = 0` prevents an endless loop, since `End()` is compared by page *and* index.

### `BPlusTree::Validate`

<!--facts-->**Where** [b_plus_tree.cpp:993–1033](../../../../../src/index/b_plus_tree.cpp#L993) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `BPlusTree::LeftmostLeaf`, `BPlusTree::ValidateSubtree`, `BufferPoolManager::FetchPageRead`, `CompareKeys`, `LeafView::KeyAt`, `NodeView::key_count`, `NodeView::next_page`, `NodeView::prev_page`, `ReadPageGuard::data` and 1 more · **Runs in the tests** 2,041<!--/facts-->

Checks the whole tree top down, then the chain. It runs under the structure latch, not latching more than one page. It reports an empty leaf only if that leaf is also "underfull", and with waste it is not: so it overlooks exactly the state that leads to R-2.

### `BPlusTree::ValidateSubtree`

<!--facts-->**Where** [b_plus_tree.cpp:1035–1115](../../../../../src/index/b_plus_tree.cpp#L1035) · **Called by** `BPlusTree::Validate` · **Calls** `BufferPoolManager::FetchPageRead`, `CompareKeys`, `InternalView::ChildAt`, `InternalView::KeyAt`, `InternalView::child_count`, `LeafView::IsUnderfull`, `LeafView::KeyAt`, `NodeView::is_leaf`, `NodeView::key_count` and 3 more · **Runs in the tests** 9,012<!--/facts-->

Each node gets the range its keys must lie in from its parent. Copies each page, so no latch is held on the way down.

| Function | Defined | What it does |
|---|---|---|
| `LeafEntrySize`, `InternalEntrySize` | [b_plus_tree.cpp:56](../../../../../src/index/b_plus_tree.cpp#L56), [b_plus_tree.cpp:57](../../../../../src/index/b_plus_tree.cpp#L57) | Key plus slot. |
| `StructureChange::StructureChange` | [b_plus_tree.cpp:130](../../../../../src/index/b_plus_tree.cpp#L130), [b_plus_tree.cpp:131](../../../../../src/index/b_plus_tree.cpp#L131) | For one tree; not copyable. |
| `StructureChange::operator=` | [b_plus_tree.cpp:132](../../../../../src/index/b_plus_tree.cpp#L132) | Forbidden. |
| `StructureChange::~StructureChange` | [b_plus_tree.cpp:133–140](../../../../../src/index/b_plus_tree.cpp#L133) | Without `Install`: frees new pages. |
| `StructureChange::Fetch` | [b_plus_tree.cpp:143–149](../../../../../src/index/b_plus_tree.cpp#L143) | A page's working copy; latches on first use. |
| `StructureChange::Allocate` | [b_plus_tree.cpp:151–155](../../../../../src/index/b_plus_tree.cpp#L151) | A new page. |
| `StructureChange::Free` | [b_plus_tree.cpp:158](../../../../../src/index/b_plus_tree.cpp#L158) | Marks a page as no longer needed. |
| `StructureChange::Add` | [b_plus_tree.cpp:196–203](../../../../../src/index/b_plus_tree.cpp#L196) | Keeps the guard, copies the page. |
| `BPlusTree::Create` | [b_plus_tree.cpp:210–221](../../../../../src/index/b_plus_tree.cpp#L210) | A new tree with an empty root leaf, logged if a log is given. |
| `BPlusTree::Open` | [b_plus_tree.cpp:223–225](../../../../../src/index/b_plus_tree.cpp#L223) | An object for an existing tree. Reads nothing. |
| `BPlusTree::DescendToLeaf` | [b_plus_tree.cpp:263–281](../../../../../src/index/b_plus_tree.cpp#L263) | The leaf's number and the path, unlatched. More than 64 levels means a circle. |
| `BPlusTree::LeftmostLeaf` | [b_plus_tree.cpp:283–294](../../../../../src/index/b_plus_tree.cpp#L283) | First child at each level. |
| `BPlusTree::Lookup` | [b_plus_tree.cpp:299–305](../../../../../src/index/b_plus_tree.cpp#L299) | Finds a key, or `kNotFound`. |
| `BPlusTree::Begin` | [b_plus_tree.cpp:736–740](../../../../../src/index/b_plus_tree.cpp#L736) | The first entry. |
| `BPlusTree::Seek` | [b_plus_tree.cpp:798–816](../../../../../src/index/b_plus_tree.cpp#L798) | The first entry not smaller than a key. |
| `IndexIterator::IndexIterator` | [b_plus_tree.cpp:818–821](../../../../../src/index/b_plus_tree.cpp#L818) | At a place; loads the entry. |
| `IndexIterator::CheckIsLeaf` | [b_plus_tree.cpp:825–831](../../../../../src/index/b_plus_tree.cpp#L825) | Fails if the page has become an inner node. |
| `IndexIterator::operator++` | [b_plus_tree.cpp:921–927](../../../../../src/index/b_plus_tree.cpp#L921) | One forward. |
| `IndexIterator::operator--` | [b_plus_tree.cpp:856–877](../../../../../src/index/b_plus_tree.cpp#L856) | One back; at the front of a leaf to the previous one. |
| `BPlusTree::Height`, `BPlusTree::CountEntries`, `BPlusTree::CountPages` | [b_plus_tree.cpp:932–943](../../../../../src/index/b_plus_tree.cpp#L932), [b_plus_tree.cpp:945–951](../../../../../src/index/b_plus_tree.cpp#L945), [b_plus_tree.cpp:953–956](../../../../../src/index/b_plus_tree.cpp#L953) | Measurements. |
| `BPlusTree::PageIds` | [b_plus_tree.cpp:958–976](../../../../../src/index/b_plus_tree.cpp#L958) | All pages, for `DROP`. Leaves are named by their parents and not read. |
| `BPlusTree::LeafFillFactor` | [b_plus_tree.cpp:978–991](../../../../../src/index/b_plus_tree.cpp#L978) | Mean filling of the leaves, waste included. |

## Tests

25 in `b_plus_tree_test.cpp`: comparison with `std::map` over random operations, bad orders of insertion, growth and shrinking. Missing: many deletions *and* insertions in the same leaf (R-1), and reading backwards after deletions (R-2).
