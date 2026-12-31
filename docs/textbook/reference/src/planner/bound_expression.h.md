# `src/planner/bound_expression.h`

**Why it exists.** The parser produces names; the executor needs positions. This file defines the tree that stands between them: the same expressions, but with every name resolved to a column number and every node carrying its type. It is a separate set of types, not annotations on the syntax tree, so that the compiler refuses any code that would hand an unresolved name to the executor. **Used by** the binder (which builds it), the plan (which stores it), the evaluator (which runs it). **Depends on** `value.h` and the operator enums of [`ast.h`](../parser/ast/ast.h.md). Without it, every row would have to look up column names again.

All nodes live in the arena of a `BoundStatement` ([`binder.h`](binder.h.md)). They are therefore trivially destructible: spans instead of vectors, plain pointers instead of owners. They are created by `Binder::Make`, never copied or moved after that, never freed one by one, and read by a single thread. That holds for every type below and is not repeated.

## The base

### `BoundExprType`

<!--facts-->**Where** [bound_expression.h:24–27](../../../../../src/planner/bound_expression.h#L24)<!--/facts-->

The kind of a node: constant, column, binary and unary operator, `IS NULL`, `BETWEEN`, `IN (list)`, `CASE`, parameter, aggregate result, subquery, scalar function, outer column. Every `switch` over it is in the binder, the printer or the evaluator.

### `BoundExpr`

<!--facts-->**Where** [bound_expression.h:29–33](../../../../../src/planner/bound_expression.h#L29)<!--/facts-->

**Purpose.** What all nodes share. Code switches on `kind` and uses `static_cast` to reach the full node; there is no virtual function.

| Member | Purpose |
|---|---|
| `kind` | Which struct this really is |
| `type` | The SQL type of the result. `kInvalid` means "not known until it runs": a `NULL` literal or a parameter |
| `nullable` | Whether the result can be NULL. Only a hint; nothing depends on it for correctness |

**Invariant.** `kind` matches the actual struct. Nothing checks it, so a wrong `kind` would be undefined behaviour at the first cast. `Binder::Make<T>(kind, type)` takes both separately, and a mismatch such as `Make<BoundCase>(BoundExprType::kInList, …)` would compile.

**Alternatives.** `std::variant` would make the mismatch impossible, but every node would then have the size of the largest. A class hierarchy with a virtual `Evaluate` would put the running code next to the data and drop the switch; it would also give each node a vtable pointer and mix planning with execution. Tag plus `static_cast` is the choice made by most C and C++ databases (PostgreSQL's `Node`, for example).

## The nodes

| Type | Members beyond the base | Meaning |
|---|---|---|
| `BoundConstant` | `value` | A literal. A string value points into the SQL text, which the caller keeps |
| `BoundColumnRef` | `table_index`, `column_index`, `name` | A position in the current row. `name` is kept for messages only. `table_index` is only printed: after a join, `column_index` is already a flat position |
| `BoundBinaryOp` | `op`, `left`, `right` | Arithmetic, comparison, `AND`, `OR`, `LIKE`, `\|\|` |
| `BoundUnaryOp` | `op`, `operand` | `NOT`, minus |
| `BoundIsNull` | `operand`, `negated` | `IS [NOT] NULL` |
| `BoundBetween` | `value`, `lower`, `upper`, `negated` | `x BETWEEN a AND b`, both ends included |
| `BoundInList` | `value`, `items`, `negated` | `x IN (a, b, …)`, compared one after another |
| `BoundCase` | `operand`, `branches`, `else_result` | Both forms of `CASE`; `operand` is null for the searched one |
| `BoundCase::Branch` | `when`, `then` | One branch |
| `BoundFunction` | `function`, `arguments`, `length` | A scalar function. `CAST` is one of them: `type` is its target and `length` its `VARCHAR(n)` |
| `BoundAggregateRef` | `index` | The result of aggregate number `index`, already computed below |
| `BoundOuterRef` | `index`, `name` | A value from the row of the enclosing query, by its position in `BoundSubquery::outer_values` |
| `BoundParameter` | `index` | `?1` is index 1 |

### `BoundSubquery`

<!--facts-->**Where** [bound_expression.h:131–137](../../../../../src/planner/bound_expression.h#L131)<!--/facts-->

**Purpose.** A query used inside an expression.

| Member | Purpose |
|---|---|
| `subquery_kind` | One value, `EXISTS`, or `IN` |
| `value` | The left side of `IN`; it belongs to the *outer* query |
| `negated` | `NOT EXISTS`, `NOT IN` |
| `plan` | The inner plan, a plain pointer; `BoundStatement::subquery_plans` owns it |
| `outer_values` | What the inner query reads from the outer row, as expressions of the outer query |

A subquery that reads nothing from outside has an empty `outer_values` and runs once. Otherwise the results are remembered per combination of outer values ([`executor.cpp`](../execution/executor.cpp.md)). The comment at line 129 says the plan is held by `shared_ptr`. It is not; the code changed and the comment stayed.

## The enums

| Type | Meaning |
|---|---|
| `ScalarFunction` | The 16 functions of one row: `CAST`, `UPPER`, `LOWER`, `LENGTH`, `SUBSTR`, `TRIM`, `REPLACE`, `ABS`, `ROUND`, `FLOOR`, `CEIL`, `COALESCE`, `NULLIF`, `YEAR`, `MONTH`, `DAY` |
| `AggregateKind` | `COUNT(x)`, `COUNT(*)`, `SUM`, `AVG`, `MIN`, `MAX`. The two counts are different kinds because one skips NULLs |
| `SubqueryKind` | Scalar, exists, in |

The functions declared here are defined elsewhere: `ScalarFunctionName` and `ToSExpression` in [`plan_printer.cpp`](plan_printer.cpp.md), `AggregateKindName` in [`binder.cpp`](binder.cpp.md).

## A worked example

`SELECT a + 1 FROM t WHERE b = 'x'`, with `t (a INTEGER, b VARCHAR(5))`:

```text
projection:  BoundBinaryOp(+, INTEGER→BIGINT)
               ├─ BoundColumnRef(column_index 0, INTEGER)
               └─ BoundConstant(1, BIGINT)
filter:      BoundBinaryOp(=, BOOLEAN)
               ├─ BoundColumnRef(column_index 1, VARCHAR)
               └─ BoundConstant('x', VARCHAR)
```

The literal is a `BIGINT`, so the sum is one as well: `CommonType(INTEGER, BIGINT)`.

## Tests

`tests/unit/planner/binder_test.cpp` compares the printed trees; `tests/unit/execution/executor_test.cpp` runs them.
