# `src/execution/window_executor.cpp`

**Why it exists.** Runs window functions: a value for each row, computed from the rows around it, with no row lost. **Depends on** `executor.h`, `aggregate_state.h`. Theory and a full trace: [chapter 10](../../../10_query_execution.md).

## Types

### `SlidingAggregate`

<!--facts-->**Where** [window_executor.cpp:23–72](../../../../../src/execution/window_executor.cpp#L23)<!--/facts-->

**Purpose.** An aggregate over a frame `[low, high)` whose ends only move forward, in amortised constant time per row, also for `MIN` and `MAX`.

**The problem.** A sum can give a value back by subtracting it (and even that is inexact for `DOUBLE`). A minimum cannot: when the smallest value leaves, the next smallest is unknown.

**The method** is the queue made of two stacks. The frame is split at `middle_`.

| Member | Purpose |
|---|---|
| `older_[k]` | The aggregate from row `older_start_ + k` up to `middle_`, computed in advance from right to left |
| `newer_` | The aggregate from `middle_` to `end_` |
| `begin_`, `middle_`, `end_`, `older_start_` | Positions |
| `spec_`, `values_` | What to compute, over what. References; they must outlive the object |

**Invariant.** `begin_ ≤ middle_ ≤ end_` after each call, and `older_[begin_ − older_start_]` ⊕ `newer_` is the aggregate of the frame.

**Example.** `MIN` over 5, 1, 4, 3 with frames of three rows:

| Frame | Action | `older_` | `newer_` | Answer |
|---|---|---|---|---|
| [0,1) | add 5 | – | 5 | 5 |
| [0,2) | add 1 | – | 1 | 1 |
| [0,3) | add 4 | – | 1 | 1 |
| [1,4) | add 3; `begin_` passes `middle_`: turn over | min(1,4,3)=1, min(4,3)=3, 3 | – | 1 |
| [2,4) | step along | position 1: 3 | – | 3 |

Each row enters `newer_` once and is turned over once, hence "about twice".

**Alternatives.** A monotonic deque does the same for minima only. A segment tree allows any frame at O(log n) (used by DuckDB).

### `WindowExecutor`

<!--facts-->**Where** [window_executor.cpp:74–331](../../../../../src/execution/window_executor.cpp#L74)<!--/facts-->

**Purpose.** The operator. Reads everything in `Init`, computes all functions, then hands the rows out in their original order.

| Member | Purpose |
|---|---|
| `child_`, `plan_`, `schema_`, `context_`, `group_keys_`, `names_` | As in other operators |
| `rows_` | All input rows |
| `results_` | `[function][row]` |
| `no_values_` | An empty list to refer to for `COUNT(*)` |
| `position_` | The next row to return |

**Memory:** all rows plus all results. No spilling to disk.

### `WindowExecutor::Layout`

<!--facts-->**Where** [window_executor.cpp:118–123](../../../../../src/execution/window_executor.cpp#L118)<!--/facts-->

A window's order as numbers: `order` lists row numbers sorted by partition and keys, `partition_starts` where each partition begins, `peers_start` and `peers_end` for each place the range of rows that `ORDER BY` cannot tell apart. Rows are never moved, only numbered, so several windows can share them.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `MakeWindowExecutor` | [window_executor.cpp:335–339](../../../../../src/execution/window_executor.cpp#L335) | Creates the operator. |
| `SlidingAggregate::SlidingAggregate` | [window_executor.cpp:26–27](../../../../../src/execution/window_executor.cpp#L26) | Keeps the two references. |
| `SlidingAggregate::Add` | [window_executor.cpp:56–62](../../../../../src/execution/window_executor.cpp#L56) | Adds row `i` to a state, skipping NULL; `COUNT(*)` counts every row. |
| `WindowExecutor::WindowExecutor` | [window_executor.cpp:76–83](../../../../../src/execution/window_executor.cpp#L76) | Names the new columns `window0`, `window1`, … |
| `WindowExecutor::Next` | [window_executor.cpp:105–111](../../../../../src/execution/window_executor.cpp#L105) | Moves the row out and appends its results. |
| `WindowExecutor::output_names` | [window_executor.cpp:113](../../../../../src/execution/window_executor.cpp#L113) | The child's names and the new ones. |
| `WindowExecutor::Evaluate` | [window_executor.cpp:125–135](../../../../../src/execution/window_executor.cpp#L125) | An expression for one row; computed strings go into that row. |
| `WindowExecutor::Compute` | [window_executor.cpp:206–213](../../../../../src/execution/window_executor.cpp#L206) | One function, partition by partition. |

### `SlidingAggregate::Over`

<!--facts-->**Where** [window_executor.cpp:30–53](../../../../../src/execution/window_executor.cpp#L30) · **Called by** `WindowExecutor::ComputePartition` · **Calls** `AggregateState::Finish`, `AggregateState::Merge`, `SlidingAggregate::Add` · **Runs in the tests** 387<!--/facts-->

1. An empty frame: the aggregate of nothing.
2. The frame starts behind everything known: start afresh.
3. Add new rows up to `high` to `newer_`.
4. Move `begin_` to `low`. If that passes `middle_`, turn the newer part into the older one, from right to left.
5. Combine both parts.

**Precondition.** `low` and `high` never go back between calls. `ROWS` and `RANGE` frames with constant offsets guarantee it.

### `WindowExecutor::Init`

<!--facts-->**Where** [window_executor.cpp:85–103](../../../../../src/execution/window_executor.cpp#L85) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `Executor::Init`, `Executor::Next`, `WindowExecutor::Arrange`, `WindowExecutor::Compute` · **Runs in the tests** 28<!--/facts-->

Reads all rows; for each distinct window sorts once with `Arrange` and computes every function that uses it.

### `WindowExecutor::Arrange`

<!--facts-->**Where** [window_executor.cpp:137–180](../../../../../src/execution/window_executor.cpp#L137) · **Called by** `WindowExecutor::Init` · **Calls** `AppendHashKey`, `CompareForSort`, `WindowExecutor::Arrange::operator()`, `WindowExecutor::Evaluate` · **Runs in the tests** 33<!--/facts-->

1. For each row, a string that identifies the partition, and the values of the order keys, computed once and not at each comparison.
2. `std::stable_sort` of the row numbers by partition, then keys. Stable, so equal rows keep the input order and `ROW_NUMBER` is repeatable.
3. Forwards: partitions and the start of each group of peers. Backwards: the end of each.

O(n log n) comparisons. Partitions come out in the order of their byte strings, which is not visible, as rows return in input order.

### `WindowExecutor::FrameOf`

<!--facts-->**Where** [window_executor.cpp:183–204](../../../../../src/execution/window_executor.cpp#L183) · **Called by** `WindowExecutor::ComputePartition` · **Calls** `WindowExecutor::FrameOf::operator()` · **Runs in the tests** 808<!--/facts-->

The frame of row `i` as `[low, high)`. For `ROWS`, offsets count rows; for `RANGE`, only the current row's peers matter. Offsets are first limited to the partition's size, so a huge one cannot overflow. A frame can be empty, as with `ROWS BETWEEN 3 FOLLOWING AND 1 FOLLOWING`: then `low ≥ high`.

### `WindowExecutor::ComputePartition`

<!--facts-->**Where** [window_executor.cpp:215–319](../../../../../src/execution/window_executor.cpp#L215) · **Called by** `WindowExecutor::Compute` · **Calls** `CastValue`, `IsNumeric`, `IsVariableLength`, `Row::Own`, `SlidingAggregate::Over`, `Status::InvalidArgument`, `Value::AsString`, `Value::BigInt`, `Value::Double` and 6 more · **Runs in the tests** 63<!--/facts-->

Evaluates the arguments for the partition's rows in order, then goes through the rows once.

| Function | Rule |
|---|---|
| Aggregate | `sliding.Over(low, high)` |
| `ROW_NUMBER` | position + 1 |
| `RANK` | start of the peers + 1; leaves gaps |
| `DENSE_RANK` | counts groups of peers; no gaps |
| `PERCENT_RANK` | (rank − 1) / (n − 1), 0 for a single row |
| `CUME_DIST` | end of the peers / n |
| `NTILE(k)` | n = q·k + r: the first r parts have q + 1 rows |
| `LAG`, `LEAD` | the row that many places away, else the default. 128-bit arithmetic, as the offset can be any `BIGINT` |
| `FIRST_VALUE`, `LAST_VALUE`, `NTH_VALUE` | from the frame |

A string result may belong to another row, which can be handed out and destroyed earlier, so it is copied into this one.

## Tests

`tests/unit/api/window_test.cpp`.
