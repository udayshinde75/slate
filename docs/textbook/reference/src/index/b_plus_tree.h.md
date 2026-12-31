# `src/index/b_plus_tree.h`

**Why it exists.** An ordered map from keys to row addresses that lives on disk, survives a crash and serves many threads. **Used by** catalog, engine, planner and executor. **Implemented in** [`b_plus_tree.cpp`](b_plus_tree.cpp.md); [chapter 8](../../../08_indexing_and_bplus_trees.md) traces insertion and removal step by step.

### `IndexIterator`

<!--facts-->**Where** [b_plus_tree.h:43–86](../../../../../src/index/b_plus_tree.h#L43)<!--/facts-->

Walks along the leaves, in either direction.

**Members:** tree, page, index, a *copy* of the current key and RID, a status. The copy is the point: between two steps no latch is held, so nobody can be blocked by a slow reader.

**The price.** The tree can change between two steps. If a leaf is split, entries can be skipped or seen twice. SQL prevents that with table locks; anyone using the tree alone must take care himself. Only one case is noticed: the root was a leaf and has become an inner node.

**Errors.** A failed iterator equals `End()`. After every loop `status()` must be asked.

**Cost.** Each step fetches its page again, with pin and latch. Holding the page while inside it would be faster and would block writers longer.

### `BPlusTree`

<!--facts-->**Where** [b_plus_tree.h:88–270](../../../../../src/index/b_plus_tree.h#L88)<!--/facts-->

| Member | Purpose |
|---|---|
| `pool_`, `log_`, `txn_` | Not owned; the last two may be null |
| `root_page_id_` | Never changes: catalog and log name the index by it |
| `key_schema_` | |
| `rightmost_split_` | 90/10 rule |
| `structure_` | Behind a pointer, since a mutex cannot be moved |

**Invariants.** All leaves at one depth. Keys ascending in each node. Each key in child *i* lies in [separator *i*, separator *i*+1). The chain of leaves visits all, in order. Each key exists once. Non-root nodes are at least half full, except where deletions left waste or a longer separator would not have fitted.

**Threads.** Lookups and most inserts share one tree object. Removals and splits go one by one. Two *objects* for the same index do not know of each other's splits; the table lock keeps them apart, since the executor opens a tree object per statement.

**Move.** Written by hand from an earlier time ("std::atomic is not movable"): no atomic is left among the direct members, and `= default` would do.

**The comments tell two stories.** `structure_` is described first as "step one", serialising all writers, then as "step two". Only the second holds.

### `BPlusTree::Structure`

<!--facts-->**Where** [b_plus_tree.h:220–227](../../../../../src/index/b_plus_tree.h#L220)<!--/facts-->

The latch for splits and merges, and `changes`, a counter. A thread notes the counter, walks down, latches the leaf, and looks again. Unchanged: it is the right leaf. This is *optimistic* control, as with a seqlock. The latch is recursive, though no function calls another while holding it.

### `BPlusTree::PathEntry`, `BPlusTree::Step`

<!--facts-->**Where** [b_plus_tree.h:235–238](../../../../../src/index/b_plus_tree.h#L235)<!--/facts-->

<!--facts-->**Where** [b_plus_tree.h:241–245](../../../../../src/index/b_plus_tree.h#L241)<!--/facts-->

A node on the way down with the child chosen; and the result of one step.

| Function | Defined | What it does |
|---|---|---|
| `BPlusTree::StepDown` | [b_plus_tree.h:248–249](../../../../../src/index/b_plus_tree.h#L248) | Declared here; described in the `.cpp` page. |
| `IndexIterator::IndexIterator` | [b_plus_tree.h:45](../../../../../src/index/b_plus_tree.h#L45), [b_plus_tree.h:70](../../../../../src/index/b_plus_tree.h#L70) | End; at a place; failed. |
| `IndexIterator::AtEnd`, `IndexIterator::key`, `IndexIterator::rid`, `IndexIterator::status` | [b_plus_tree.h:47](../../../../../src/index/b_plus_tree.h#L47), [b_plus_tree.h:48](../../../../../src/index/b_plus_tree.h#L48), [b_plus_tree.h:49](../../../../../src/index/b_plus_tree.h#L49), [b_plus_tree.h:50](../../../../../src/index/b_plus_tree.h#L50) | Queries. |
| `IndexIterator::operator==`, `IndexIterator::operator!=` | [b_plus_tree.h:60–62](../../../../../src/index/b_plus_tree.h#L60), [b_plus_tree.h:63](../../../../../src/index/b_plus_tree.h#L63) | Same page and index; the tree is not compared. |
| `BPlusTree::BPlusTree` | [b_plus_tree.h:101–108](../../../../../src/index/b_plus_tree.h#L101), [b_plus_tree.h:110](../../../../../src/index/b_plus_tree.h#L110), [b_plus_tree.h:176–177](../../../../../src/index/b_plus_tree.h#L176) | Move; private from its parts. No copy. |
| `BPlusTree::operator=` | [b_plus_tree.h:109](../../../../../src/index/b_plus_tree.h#L109) | Defaulted move. |
| `BPlusTree::End` | [b_plus_tree.h:127](../../../../../src/index/b_plus_tree.h#L127) | An empty iterator. |
| `BPlusTree::set_rightmost_split_heuristic` | [b_plus_tree.h:132](../../../../../src/index/b_plus_tree.h#L132) | For a benchmark. |
| `BPlusTree::set_log`, `BPlusTree::set_txn` | [b_plus_tree.h:138](../../../../../src/index/b_plus_tree.h#L138), [b_plus_tree.h:139](../../../../../src/index/b_plus_tree.h#L139) | Attach log and transaction. |
| `BPlusTree::root_page_id`, `BPlusTree::key_schema`, `BPlusTree::pool` | [b_plus_tree.h:144–146](../../../../../src/index/b_plus_tree.h#L144), [b_plus_tree.h:147](../../../../../src/index/b_plus_tree.h#L147), [b_plus_tree.h:148](../../../../../src/index/b_plus_tree.h#L148) | Queries. |

## Tests

`tests/unit/index/b_plus_tree_test.cpp`, `tests/stress/btree_concurrency_test.cpp`, `tests/recovery/index_crash_test.cpp`.
