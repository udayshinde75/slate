# `src/planner/cost_model.cpp`

**Why it exists.** The arithmetic behind [`cost_model.h`](cost_model.h.md). **Depends on** the table heap, for counting rows the first time.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `PlanCost::ToString` | [cost_model.cpp:10–13](../../../../../src/planner/cost_model.cpp#L10) | `cost=12 rows=3`. No caller: `EXPLAIN` does not print prices (R-26). |

### `CostModel::SequentialScan`

<!--facts-->**Where** [cost_model.cpp:15–22](../../../../../src/planner/cost_model.cpp#L15) · **Called by** `Binder::TryIndexScan` · **Runs in the tests** 2,146<!--/facts-->

One read per page. `page_reads = pages`, `estimated_rows = rows`.

### `CostModel::IndexScan`

<!--facts-->**Where** [cost_model.cpp:24–79](../../../../../src/planner/cost_model.cpp#L24) · **Called by** `Binder::TryIndexScan` · **Runs in the tests** 2,336<!--/facts-->

Prices "walk down the tree, then fetch the matching rows".

1. **Rows.** With `k ≥ 1` equalities: `max(1, 1/k)`, which is always 1. With only a range: 30% or 10% of the table, at least 1. With neither: all rows.
2. **Height.** `max(1, log₂(rows) / 8)`: a fan-out of 2⁸ = 256.
3. **Pages touched.** `min(rows matched, pages)`: many matches share a page.
4. **Random or not.** `fraction = touched / pages`; `multiplier = 1 + 3·(1 − fraction)`. A lookup of one page out of thousands pays 4 per page; a scan that touches every page pays 1.
5. **Total.** `height + touched · multiplier`, or `height + touched / 4` for an index-only scan.

**Worked example.** One million rows, so `pages = 20,001` and `height = 19.93 / 8 = 2.49`.

| Condition | Rows | Pages touched | Multiplier | Cost | Table scan |
|---|---|---|---|---|---|
| `id = 7` | 1 | 1 | 3.9999 | 6.5 | 20,001 |
| `id BETWEEN a AND b` | 100,000 | 20,001 | 1.0 | 20,003.5 | 20,001 |
| `id > a` | 300,000 | 20,001 | 1.0 | 20,003.5 | 20,001 |

The last two rows show an important consequence. `pages` is `rows / 50 + 1`, so 10% of the rows is always at least as many as the pages; `min` therefore yields "every page", and the index pays the height of the tree on top. For fewer than 50 rows there is one page and one page touched, with the same result. So **the cost model never chooses an index for a range alone, at any table size.** The comment at lines 57–65 says the fading multiplier was introduced precisely so that ranges could use an index; it does not achieve that.

This was checked on a table of 600,000 rows with `id` as primary key:

```text
EXPLAIN SELECT s FROM t WHERE id = 6;               (project #0.1 (filter (= #0.0 6) (index-scan t using t_pkey 6)))
EXPLAIN SELECT s FROM t WHERE id BETWEEN 5 AND 6;   (project #0.1 (filter (between #0.0 5 6) (get t)))
```

The second reads the whole table for two rows. The range tests in `executor_test.cpp` do not notice, because they bind with `BindForcingIndexes`. A range *after* an equality on the first column of a composite index is priced as an equality and does use the index. This is finding R-21 in [chapter 20](../../../20_weaknesses_and_future_improvements.md).

**Called with** `index_only` left at false in production: whether a scan is index-only is found out later, after the choice was made. So the largest saving an index offers does not influence the choice.

### `CostModel::Sort`

<!--facts-->**Where** [cost_model.cpp:81–90](../../../../../src/planner/cost_model.cpp#L81) · **Called by** no call found in the engine, tools or benchmarks · **Runs in the tests** 3<!--/facts-->

Adds `n·log₂(n) / 100` to the input's price. Only tests call it. The binder decides about sorting by a rule (use the index's order when there is a `LIMIT`) and not by price (R-26).

### `CostModel::Gather`

<!--facts-->**Where** [cost_model.cpp:92–114](../../../../../src/planner/cost_model.cpp#L92) · **Called by** `Binder::TryIndexScan` · **Calls** `TableHeap::Begin`, `TableHeap::End`, `TableIterator::operator!=`, `TableIterator::operator++`, `TableIterator::status` · **Runs in the tests** 3,161<!--/facts-->

Finds the number of rows.

1. Read `TableInfo::row_estimate`, a relaxed atomic. It is enough, because the number is only a hint and no other data depends on it.
2. If it is negative, nobody has counted yet: walk the whole table and store the count. Later inserts and deletes keep it up to date through `AdjustRowEstimate`.
3. `pages = rows / 50 + 1`.

**Cost.** O(1), except for the first statement after opening that has a usable condition on the table, which pays for a complete scan. On a very large table that is a surprise: a point lookup that should read four pages reads all of them once.

**Errors.** `it.status()` is checked inside the loop only. An iterator that fails becomes equal to `End()`, so the loop simply stops, no error is returned, and the partial count is stored as if it were right. The effect is limited to a bad plan, because the count is never used for an answer. The scan's own code does this correctly: it checks the status first (`SeqScanExecutor::Next`).

**Improvements.** Store the count and the real number of pages in the catalog at each checkpoint; keep a histogram per indexed column. See [chapter 20](../../../20_weaknesses_and_future_improvements.md).

## Tests

`tests/unit/planner/cost_model_test.cpp`.
