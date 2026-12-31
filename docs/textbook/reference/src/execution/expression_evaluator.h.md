# `src/execution/expression_evaluator.h`

**Why it exists.** Computes a bound expression for one row, with SQL's three-valued logic. **Used by** nearly every operator, `CHECK`s and defaults. **Depends on** the bound expressions; it knows nothing about plans or tables. A subquery needs a plan to be run, so that goes through an interface.

## Types

### `Trilean`

<!--facts-->**Where** [expression_evaluator.h:54](../../../../../src/execution/expression_evaluator.h#L54)<!--/facts-->

True, false, unknown. An enum rather than `std::optional<bool>`, whose conversion to `bool` tests for *presence* and invites mistakes.

### `SubqueryResult`

<!--facts-->**Where** [expression_evaluator.h:33–39](../../../../../src/execution/expression_evaluator.h#L33)<!--/facts-->

**Purpose.** What a subquery returned: `values`, or for `IN` a hash set of `keys`; `storage` for strings; `has_rows` and `has_null`, which `EXISTS` and `NOT IN` need.

**Invariant.** `values` may point into `storage`, whose capacity is reserved beforehand so that it does not move. Copying would leave the copies pointing at the original. The type does not forbid that; it is only ever moved.

### `SubquerySource`

<!--facts-->**Where** [expression_evaluator.h:44–51](../../../../../src/execution/expression_evaluator.h#L44)<!--/facts-->

**Purpose.** An interface with one function, `Get`. It turns the dependency round: the executor depends on the evaluator, and the evaluator needs the executor only through this. `SubqueryRunner` implements it. The result stays valid until the same subquery is asked for again.

### `EvalContext`

<!--facts-->**Where** [expression_evaluator.h:62–92](../../../../../src/execution/expression_evaluator.h#L62)<!--/facts-->

**Purpose.** All an expression can read. Everything is borrowed.

| Member | Purpose |
|---|---|
| `row_values` | The current row |
| `parameters` | The values for `?` |
| `group_key_count` | Where the aggregate results begin in the row |
| `string_arena` | Where computed strings go. The caller decides how long they live |
| `subqueries` | Runs subqueries, or null |
| `outer_values` | The enclosing row's values |
| `schema` | Set by the operators but no longer read by the evaluator (R-26) |

**Why a span of values and not a tuple.** The comment explains it: a tuple points into a page, whose pin is gone by the time a filter runs.

### `ExpressionEvaluator`

<!--facts-->**Where** [expression_evaluator.h:94–114](../../../../../src/execution/expression_evaluator.h#L94)<!--/facts-->

**Purpose.** A set of static functions; no state, never instantiated. Safe to use from several threads with different contexts.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `ExpressionEvaluator::Passes` | [expression_evaluator.h:103](../../../../../src/execution/expression_evaluator.h#L103) | True only for `kTrue`: the rule of `WHERE`, `ON` and `HAVING`. |
| `SubquerySource::~SubquerySource` | [expression_evaluator.h:46](../../../../../src/execution/expression_evaluator.h#L46) | Virtual. |
| `SubquerySource::Get` | [expression_evaluator.h:49–50](../../../../../src/execution/expression_evaluator.h#L49) | Pure virtual: the result for the outer values of this row. |

The other functions are in [`expression_evaluator.cpp`](expression_evaluator.cpp.md).

## Tests

`tests/unit/execution/executor_test.cpp`.
