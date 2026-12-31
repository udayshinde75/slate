# `src/planner/cost_model.h`

**Why it exists.** For `WHERE id > 5` there are two ways to read a table, and the faster one depends on how many rows match. This file gives each way a price. **Used by** `Binder::TryIndexScan` only. **Depends on** the catalog. Without it the planner would take the first index that fits, even for a condition that matches nearly every row. The arithmetic is in [`cost_model.cpp`](cost_model.cpp.md).

The unit is one page read. The theory, the comparison with other systems and the calibration question are in [chapter 11](../../../11_query_optimisation.md).

## Types

### `TableStats`

<!--facts-->**Where** [cost_model.h:28–36](../../../../../src/planner/cost_model.h#L28)<!--/facts-->

**Purpose.** What is known about a table: `row_count` and `page_count`. A plain value, copied freely. `page_count` is not measured: `Gather` derives it as `rows / 50 + 1`.

### `PlanCost`

<!--facts-->**Where** [cost_model.h:38–46](../../../../../src/planner/cost_model.h#L38)<!--/facts-->

**Purpose.** A price: `page_reads`, which is compared, and `estimated_rows`, which feeds a sort above it. A plain value.

### `CostModel`

<!--facts-->**Where** [cost_model.h:48–97](../../../../../src/planner/cost_model.h#L48)<!--/facts-->

**Purpose.** A namespace in the form of a class: only constants and static functions, never instantiated.

| Constant | Value | Origin |
|---|---|---|
| `kRandomPageMultiplier` | 4.0 | "A stand-in, not a measurement", says the comment. PostgreSQL's default `random_page_cost` is also 4.0 |
| `kRowsPerEqualityMatch` | 1.0 | One row per key. Right for a unique index, wrong for an index on a column with few distinct values |
| `kRangeSelectivity` | 0.30 | A range open at one end keeps 30% |
| `kBoundedRangeSelectivity` | 0.10 | A range closed at both ends keeps 10% |

**Verified:** the constants and their use. **Not in the repository:** any measurement that supports 4.0 or 0.30. The file itself says the first should be calibrated against a benchmark, and that has not been done.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `PlanCost::IsBetterThan` | [cost_model.h:43–45](../../../../../src/planner/cost_model.h#L43) | Fewer page reads. A strict comparison, so on a tie the plan found first stays, and a table scan beats an index scan of equal price. |
| `TableStats::rows_per_page` | [cost_model.h:32–35](../../../../../src/planner/cost_model.h#L32) | The ratio, or 0 for no pages. Nothing calls it (R-26). |

## Tests

`tests/unit/planner/cost_model_test.cpp`: ten tests of the *shape* of the model (equality beats a scan on large tables, a scan wins on tiny ones, ranges grow with the table, sorting is not free). None compares a price with a measured time.
