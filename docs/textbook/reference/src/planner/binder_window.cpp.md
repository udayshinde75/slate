# `src/planner/binder_window.cpp`

**Why it exists.** The part of the binder that understands `f(x) OVER (PARTITION BY … ORDER BY … frame)`. **Depends on** `binder.h`. **Runs into** [`window_executor.cpp`](../execution/window_executor.cpp.md). Theory: [chapter 10](../../../10_query_execution.md).

## Types

### `Spec`

<!--facts-->**Where** [binder_window.cpp:13–18](../../../../../src/planner/binder_window.cpp#L13)<!--/facts-->

A row of the table of window functions: name, kind, smallest and largest number of arguments. `kSpecs` has the eleven that are not aggregates.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `BindError` | [binder_window.cpp:33–35](../../../../../src/planner/binder_window.cpp#L33) | A `kBindError` status with a message. |
| `Lower` | [binder_window.cpp:37–41](../../../../../src/planner/binder_window.cpp#L37) | ASCII lower case. The same helper exists in `binder_constraints.cpp`. |
| `IsAggregate` | [binder_window.cpp:43–45](../../../../../src/planner/binder_window.cpp#L43) | Is a lower-case name one of the five aggregates? `binder.cpp` has its own version, `IsAggregateName`. |
| `WindowFunctionName` | [binder_window.cpp:49–54](../../../../../src/planner/binder_window.cpp#L49) | A kind's name, or `"aggregate"`. Returns `string_view::data()`, which is terminated only because every view in the table comes from a literal. |

### `Binder::BindWindowFunction`

<!--facts-->**Where** [binder_window.cpp:130–206](../../../../../src/planner/binder_window.cpp#L130) · **Called by** `Binder::BindFunctionCall` · **Calls** `BindError`, `Binder::BindExpr`, `Binder::ConstantInteger`, `Binder::DescribeWindowFunction`, `Binder::Make`, `Status::operator=`, `ToSExpression` · **Runs in the tests** 65<!--/facts-->

Binds one call and returns a reference to the column in which its result will stand.

1. Refuse one inside another window function or inside an aggregate.
2. Refuse one where there is no `windows_.op`, that is anywhere but the select list and `ORDER BY`. SQL evaluates windows after `WHERE`, `GROUP BY` and `HAVING`, so those cannot see them.
3. Print the whole call. If the same text was seen before, use its column again.
4. Otherwise: set `inside`; describe the function; bind the partition and order keys, building a printed form of the window as it goes; evaluate the frame's offsets, which must be constants of 0 or more. Errors are collected in `status`, not returned at once, so that `inside` is always reset.
5. If a window with that form exists, share it, else add it.
6. Return a `BoundColumnRef` whose `column_index` is, for now, only the *function's number*. It is remembered in `references`; `BindPlainSelect` adds the width of the input row once that is known, because any later expression can still add an aggregate and so widen the row.

**A defect nearby.** Whether the query has window functions at all is decided earlier by `Binder::Contains`, which misses them inside `CAST(…)`, after a unary minus and before `IS NULL`. `SELECT -ROW_NUMBER() OVER (ORDER BY id) FROM t` is refused with "only allowed in the select list", while `0 - ROW_NUMBER() …` works. Finding R-15.

### `Binder::DescribeWindowFunction`

<!--facts-->**Where** [binder_window.cpp:56–128](../../../../../src/planner/binder_window.cpp#L56) · **Called by** `Binder::BindWindowFunction` · **Calls** `BindError`, `Binder::BindExpr`, `Binder::CommonType`, `Binder::ConvertLiteral`, `Binder::DescribeAggregate`, `DescribeWindowFunction::operator()`, `IsAggregate`, `Lower`, `TypeName` · **Runs in the tests** 56<!--/facts-->

Checks the arguments and determines the type.

| Functions | Rule |
|---|---|
| Aggregates | As without `OVER`, by `DescribeAggregate`; `DISTINCT` is refused |
| `ROW_NUMBER`, `RANK`, `DENSE_RANK`, `NTILE` | `BIGINT` |
| `PERCENT_RANK`, `CUME_DIST` | `DOUBLE` |
| `LAG`, `LEAD` | The first argument's type, widened to fit the default value; the offset must be an integer |
| `FIRST_VALUE`, `LAST_VALUE`, `NTH_VALUE` | The first argument's type |

**Known fault:** window functions too are compared by their printed text (R-35, [chapter 20](../../../20_weaknesses_and_future_improvements.md)).

## Tests

`tests/unit/api/window_test.cpp`.
