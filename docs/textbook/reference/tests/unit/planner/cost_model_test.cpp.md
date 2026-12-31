# `tests/unit/planner/cost_model_test.cpp`

**What it checks.** Cost model. [Source](../../../../../../tests/unit/planner/cost_model_test.cpp)

**How.** Tests *relations*, not numbers: an index beats a scan on a large table, not on a tiny one. So constants may change without breaking tests.

**What it does not catch.** That a range on a large table may choose an index (R-21).

10 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [26](../../../../../../tests/unit/planner/cost_model_test.cpp#L26) | `CostModel` | `EqualityLookupBeatsAScanOnLargeTables` | The decision that matters most: an equality lookup must beat a full scan on a large table. |
| [38](../../../../../../tests/unit/planner/cost_model_test.cpp#L38) | `CostModel` | `EqualityRowEstimateDoesNotGrowWithTheTable` | An equality returns roughly the same few rows whatever the table size -- that is what an equality on an indexed column means. |
| [48](../../../../../../tests/unit/planner/cost_model_test.cpp#L48) | `CostModel` | `ScanWinsOnTinyTables` | A tiny table fits in one page, so reading it IS the cheapest plan. A model that prefers an index here is wrong, however convenient for testing. |
| [54](../../../../../../tests/unit/planner/cost_model_test.cpp#L54) | `CostModel` | `MoreEqualityColumnsAreNoWorse` |  |
| [63](../../../../../../tests/unit/planner/cost_model_test.cpp#L63) | `CostModel` | `RangeEstimateGrowsWithTheTable` | A range genuinely scales with the table, unlike an equality. |
| [68](../../../../../../tests/unit/planner/cost_model_test.cpp#L68) | `CostModel` | `BoundedRangesAreMoreSelectiveThanOpenOnes` |  |
| [77](../../../../../../tests/unit/planner/cost_model_test.cpp#L77) | `CostModel` | `UnselectiveScansAreNotChargedFullRandomCost` | A scan that touches most of the table stops being random in practice: consecutive index entries point at nearby pages and the OS reads ahead. Without this, a 30% range cost 4x a full scan and no range ever used an index. |
| [87](../../../../../../tests/unit/planner/cost_model_test.cpp#L87) | `CostModel` | `SortIsNotFree` | Sorting must cost SOMETHING, or a plan that sorts looks free beside one that does not -- and the planner would never prefer an index that avoids a sort. |
| [94](../../../../../../tests/unit/planner/cost_model_test.cpp#L94) | `CostModel` | `SortCostGrowsWithInputSize` |  |
| [102](../../../../../../tests/unit/planner/cost_model_test.cpp#L102) | `CostModel` | `HandlesEmptyAndSingleRowTables` |  |
