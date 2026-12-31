# `src/execution/aggregate_state.h`

**Why it exists.** The running state of `COUNT`, `SUM`, `AVG`, `MIN`, `MAX`, shared by `GROUP BY` and by window functions, so that both give the same answers. **Used by** `AggregateExecutor`, `SlidingAggregate`; `CompareForSort` also by the sort. **Depends on** decimal arithmetic and the evaluator.

## Types

### `AggregateState`

<!--facts-->**Where** [aggregate_state.h:26–126](../../../../../src/execution/aggregate_state.h#L26)<!--/facts-->

**Purpose.** Everything one aggregate remembers about one group.

| Member | Purpose |
|---|---|
| `count` | Values seen, NULLs not counted |
| `sum` | For `DOUBLE` |
| `integer_sum` | For `BIGINT`, in 128 bits |
| `decimal_sum` | For `DECIMAL` |
| `extreme`, `text`, `is_text`, `has_extreme` | For `MIN`/`MAX`; a string is kept as a `std::string` |

**Invariant.** `has_extreme` implies that `extreme` or `text`, according to `is_text`, holds the best value so far.

**Copying** is allowed and correct *because* a string is stored apart and not as a `Value` pointing to it. `SlidingAggregate` relies on that. The price is size: over 100 bytes per aggregate and group, most of it unused. A `std::variant` would be smaller.

**Why 128 bits.** 2⁶⁴ additions of 64-bit numbers fit into 128 bits, so intermediate sums cannot overflow; `9223372036854775807 + 1 − 1` gives the right answer whatever the order. Only the final result is checked.

**Floating-point sums** depend on the order of the rows, as in every engine that adds naively. Kahan summation would make the error smaller.

## Functions

### `CompareForSort`

<!--facts-->**Where** [aggregate_state.h:17–24](../../../../../src/execution/aggregate_state.h#L17) · **Called by** `SortExecutor::Init`, `WindowExecutor::Arrange` · **Calls** `ExpressionEvaluator::CompareValues`, `Value::IsNull` · **Runs in the tests** 1,841,555<!--/facts-->

−1, 0 or 1, as `ORDER BY … ASC` wants it, NULL first. That agrees with the order in an index, so that a query gives the same order whichever way it is run. Two calls of `CompareValues` where one three-way comparison would do. A NaN compares equal to everything, which would break the ordering that `std::stable_sort` requires; NaN cannot enter through SQL, as `CAST('nan' AS DOUBLE)` is refused, but `Value::Double` in the API can carry one as a parameter.

### `AggregateState::Add`

<!--facts-->**Where** [aggregate_state.h:32–58](../../../../../src/execution/aggregate_state.h#L32) · **Called by** `AggregateExecutor::Init`, `SlidingAggregate::Add` · **Calls** `AggregateState::Offer`, `CastValue`, `DecimalAdd`, `Value::GetBigInt`, `Value::GetDouble` · **Runs in the tests** 1,426,807<!--/facts-->

Takes in one value that is not NULL. Counts it, then: adds to the sum of the right kind, or offers it as an extreme. Decimal overflow is an error.

### `AggregateState::Merge`

<!--facts-->**Where** [aggregate_state.h:61–71](../../../../../src/execution/aggregate_state.h#L61) · **Called by** `SlidingAggregate::Over` · **Calls** `AggregateState::Extreme`, `AggregateState::Offer`, `DecimalAdd` · **Runs in the tests** 12<!--/facts-->

Adds another state, as if its values had been seen here. This is what would allow parallel aggregation: each thread aggregates its part, then the states are merged. For now it serves the sliding window.

### `AggregateState::Finish`

<!--facts-->**Where** [aggregate_state.h:74–96](../../../../../src/execution/aggregate_state.h#L74) · **Called by** `AggregateExecutor::Next`, `SlidingAggregate::Over` · **Calls** `DecimalDivide`, `DecimalFromInteger`, `Row::Own`, `Status::OutOfRange`, `Value::BigInt`, `Value::Double`, `Value::Null` · **Runs in the tests** 11,656<!--/facts-->

The answer. `COUNT` over nothing is 0, everything else NULL. `AVG` of decimals divides as decimals. A string is copied into `row`. A `BIGINT` sum out of range is an error, not a wrapped number.

| Function | Defined | What it does |
|---|---|---|
| `AggregateState::Extreme` | [aggregate_state.h:99](../../../../../src/execution/aggregate_state.h#L99) | The best value so far, as a `Value` that borrows from this state. |
| `AggregateState::Offer` | [aggregate_state.h:101–115](../../../../../src/execution/aggregate_state.h#L101) | Keeps the value if it is the first or better. On a tie the first stays. |

## Tests

`tests/unit/execution/executor_test.cpp` (aggregates), `tests/unit/api/sql_correctness_test.cpp` (exact sums), `tests/unit/api/window_test.cpp`.
