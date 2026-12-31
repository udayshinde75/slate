# `tests/unit/index/b_plus_tree_test.cpp`

**What it checks.** The tree. [Source](../../../../../../tests/unit/index/b_plus_tree_test.cpp)

**How.** Two *shadow models* (random operations in tree and `std::map`), hostile orders, `Validate()` throughout.

**What it does not catch.** Many cycles of insert and delete in one leaf (R-1); `Last()` after deleting (R-2). The models use keys at random over a wide range, so no leaf sees enough churn.

**Fixtures and helpers.** `BPlusTreeTest`.

25 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [70](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L70) | `BPlusTreeTest` | `EmptyTree` |  |
| [79](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L79) | `BPlusTreeTest` | `InsertLookupRemoveSingle` |  |
| [93](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L93) | `BPlusTreeTest` | `RejectsDuplicateKeys` |  |
| [101](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L101) | `BPlusTreeTest` | `RejectsOversizedKeys` |  |
| [112](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L112) | `BPlusTreeTest` | `GrowsToMultipleLevels` |  |
| [141](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L141) | `BPlusTreeTest` | `DeepTreeReachesThreeLevels` | Enough keys to force a third level, so split propagation through an internal node -- the path that pushes a middle key up rather than copying it -- is actually exercised. |
| [159](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L159) | `BPlusTreeTest` | `HandlesAdversarialInsertOrders` | Adversarial insert orders. Ascending is the common real case (auto-increment primary keys) and the one the 90/10 split rule targets. |
| [185](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L185) | `BPlusTreeTest` | `AscendingInsertsProduceDenseLeaves` | The 90/10 rule exists because midpoint splitting leaves an ascending-key index permanently ~50% full, wasting half the space. |
| [193](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L193) | `BPlusTreeTest` | `RandomInsertsProduceReasonableLeaves` |  |
| [206](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L206) | `BPlusTreeTest` | `DeletesEverythingAndCollapsesToOneLeaf` |  |
| [224](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L224) | `BPlusTreeTest` | `DeletesInReverseOrder` |  |
| [235](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L235) | `BPlusTreeTest` | `DeleteHalfThenVerifyTheRest` |  |
| [251](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L251) | `BPlusTreeTest` | `InterleavedInsertDeleteReinsert` |  |
| [263](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L263) | `BPlusTreeTest` | `ScanVisitsEveryEntryInOrder` |  |
| [281](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L281) | `BPlusTreeTest` | `SeekPositionsAtTheFirstKeyAtOrAbove` |  |
| [305](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L305) | `BPlusTreeTest` | `RangeScanBetweenBounds` |  |
| [327](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L327) | `BPlusTreeTest` | `ShadowModelAgainstStdMap` | THE shadow model. A randomised operation stream run against both the tree and a std::map, with exact agreement required after every batch. |
| [395](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L395) | `BPlusTreeTest` | `ShadowModelWithVariableLengthKeys` | Same idea with variable-length string keys, which exercise the byte-aware split logic that fixed-width keys never reach. |
| [445](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L445) | `BPlusTreeTest` | `CompositeKeysWithMixedDirections` |  |
| [484](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L484) | `BPlusTreeTest` | `NonUniqueIndexViaRidSuffix` | Non-unique indexes work by appending the RID, which makes every stored key distinct and removes duplicate handling from the tree entirely. |
| [527](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L527) | `BPlusTreeTest` | `SurvivesFlushAndReopen` |  |
| [541](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L541) | `BPlusTreeTest` | `DeletedPagesReturnToTheFreeList` |  |
| [561](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L561) | `BPlusTreeTest` | `ConcurrentLookupsFindEveryKeyWhilePagesSplitAndMerge` | Many threads Every tenth key stays. Those around them come and go, which splits and merges pages all the time, and none of the ones that stay may ever be missed. |
| [599](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L599) | `BPlusTreeTest` | `ConcurrentLookupsWhileTheCacheIsTooSmall` |  |
| [631](../../../../../../tests/unit/index/b_plus_tree_test.cpp#L631) | `BPlusTreeRedo` | `ChangesToALeafThatWasWipedSince` | What reusing a page leaves on disk: the type of its new life and nothing else. Changes from its old life are still in the log, and must not stop recovery. |
