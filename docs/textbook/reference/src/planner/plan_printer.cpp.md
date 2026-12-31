# `src/planner/plan_printer.cpp`

**Why it exists.** Turns expressions and plans into one line of text, an S-expression such as `(project #0.1 (filter (= #0.0 6) (get t)))`. **Used by** `EXPLAIN`, by the tests, and, less obviously, by the binder itself, which compares expressions by comparing their printed form. **Depends on** the plan and expression types. Without it, `EXPLAIN` and most binder tests would have nothing to show, and `GROUP BY` would need a tree comparison.

**Reading it.** `#0.1` is column 1 of table 0; `agg#0` the first aggregate; `?1` a parameter; `(outer 0 id)` a value from the enclosing query. The innermost operator runs first.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `ScalarFunctionName` | [plan_printer.cpp:172–192](../../../../../src/planner/plan_printer.cpp#L172) | The function's lower-case name, `"?"` if unknown. Also used in error messages. |
| `PrintChildren` | [plan_printer.cpp:163–168](../../../../../src/planner/plan_printer.cpp#L163) | Prints each child, with a space before it. |

### `ToSExpression`

<!--facts-->**Where** [plan_printer.cpp:194–198](../../../../../src/planner/plan_printer.cpp#L194), [plan_printer.cpp:200–451](../../../../../src/planner/plan_printer.cpp#L200) · **Called by** `Binder::BindExpr`, `Binder::BindFunctionCall`, `Binder::BindOuterColumn`, `Binder::BindPlainSelect`, `Binder::BindWindowFunction`, `Binder::IsGroupingKey`, `ExecuteStatement`, `PrintBound`, `PrintChildren` · **Calls** `AggregateKindName`, `JoinTypeName`, `LogicalIndexScan::is_range`, `PrintBound`, `PrintChildren`, `PrintExpr`, `PrintSelect`, `Schema::column`, `Schema::column_count` and 3 more · **Runs in the tests** 5,436, 1,443<!--/facts-->

Two overloads here: for a bound expression, a wrapper around `PrintBound`; for a plan, a `switch` over all operators that ends by printing the children and closing the bracket. `LogicalGet` and `LogicalIndexScan` have no children and return early. (A third overload, for the syntax tree, is in [`ast_printer.cpp`](../parser/ast_printer.cpp.md).)

An index scan with a range prints its bounds twice, once as an interval and once as comparisons: `(index-scan t using t_pkey [5, 6] >= 5 <= 6)`. Harmless, but one of them was meant to go.

`EXPLAIN` shows neither prices nor row counts, although the cost model has them.

### `PrintBound`

<!--facts-->**Where** [plan_printer.cpp:13–161](../../../../../src/planner/plan_printer.cpp#L13) · **Called by** `ToSExpression` · **Calls** `BinaryOpName`, `ScalarFunctionName`, `ToSExpression`, `TypeText`, `UnaryOpName`, `Value::IsNull`, `Value::ToString`, `Value::type` · **Runs in the tests** 6,280<!--/facts-->

Recursion over the expression. String constants are put in quotes *without* doubling quotes inside them, so the constants `a' 'b` and the two constants `a`, `b` side by side could print alike. That matters because the binder uses this text to decide whether two expressions are equal: for outer values in `BindOuterColumn`, and for `ORDER BY` keys in `BindPlainSelect`. The positions around a constant make a wrong match very unlikely; a comparison of trees would make it impossible.

**Cost.** Linear in the size of the tree. Comparing each `ORDER BY` key with each selected expression prints both again every time, so binding is quadratic in the select list's length.

**Careful.** The binder uses this printed form to decide whether two expressions are the *same*. What the text leaves out, it cannot tell apart: R-35 in [chapter 20](../../../20_weaknesses_and_future_improvements.md).

## Tests

`tests/unit/planner/binder_test.cpp`; `executor_test.cpp` (`ExplainShowsSubqueries`).
