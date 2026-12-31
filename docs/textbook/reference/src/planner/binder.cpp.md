# `src/planner/binder.cpp`

**Why it exists.** The body of the binder: queries, writes and table definitions. At 2,604 lines it is the longest file in the engine. **Declared in** [`binder.h`](binder.h.md). **Depends on** the catalog, the cost model, the casts of [`value_cast.h`](../common/value_cast.h.md). **Used by** `Connection` through `Bind`.

Read it in this order: `BindPlainSelect` for the plan's shape, `BindExpr` for names and types, `TryIndexScan` for the choice of access path. Every function reports a mistake in the SQL as a `Status` with the code `kBindError`; none throws, none reads table rows except through `CostModel::Gather`.

## Entry points

### `Binder::Bind`

<!--facts-->**Where** [binder.cpp:51–59](../../../../../src/planner/binder.cpp#L51) · **Called by** `Connection::RunStatement` · **Calls** `Binder::BindStatement` · **Runs in the tests** 12,632<!--/facts-->

Creates an empty `BoundStatement` and a `Binder` on the stack, binds the statement, stores the plan, returns everything by move. **Precondition:** the parse result, its SQL and the catalog outlive the result; and nobody changes the catalog meanwhile, which the shared lock on the system tables guarantees.

### `Binder::BindForcingIndexes`

<!--facts-->**Where** [binder.cpp:41–49](../../../../../src/planner/binder.cpp#L41) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `Binder::BindStatement` · **Runs in the tests** 2,425<!--/facts-->

As `Bind`, but an index that fits is always taken. For tests. It hides the fact that ranges never use an index otherwise ([`cost_model.cpp`](cost_model.cpp.md), finding R-21).

### `Binder::BindStatement`

<!--facts-->**Where** [binder.cpp:2578–2602](../../../../../src/planner/binder.cpp#L2578) · **Called by** `Binder::Bind`, `Binder::BindForcingIndexes` · **Calls** `Binder::BindAlterTable`, `Binder::BindCreateIndex`, `Binder::BindCreateTable`, `Binder::BindCreateView`, `Binder::BindDelete`, `Binder::BindDropIndex`, `Binder::BindDropTable`, `Binder::BindDropView`, `Binder::BindInsert` and 3 more · **Runs in the tests** 15,466<!--/facts-->

A `switch` over the kinds of statement. `EXPLAIN` sets `out_->explain` and binds the statement inside.

## Queries

### `Binder::BindSelect`

<!--facts-->**Where** [binder.cpp:1681–1696](../../../../../src/planner/binder.cpp#L1681) · **Called by** `Binder::BindNested`, `Binder::BindStatement` · **Calls** `Binder::BindPlainSelect`, `Binder::BindSetOperation`, `IEquals`, `StackIsLow` · **Runs in the tests** 10,600<!--/facts-->

The entry for every query, nested or not.

1. Refuse if the stack is nearly used up. The recursion depth is set by the SQL text, so it must have a limit.
2. Put the query's `WITH` entries on `common_tables_`, refusing repeats within this list.
3. Bind as a set operation or as a plain query.
4. Drop the entries again, also after an error.

A `WITH` entry is not bound here but wherever it is used: used twice, it is bound and *run* twice. PostgreSQL and SQLite can compute it once and share the rows.

### `Binder::BindPlainSelect`

<!--facts-->**Where** [binder.cpp:1733–2114](../../../../../src/planner/binder.cpp#L1733) · **Called by** `Binder::BindSelect` · **Calls** `Binder::BindExpr`, `Binder::BindFrom`, `Binder::CollectBoundColumns`, `Binder::CollectReferencedColumns`, `Binder::ConstantInteger`, `Binder::Contains`, `Binder::ContainsAggregate`, `Binder::Make`, `Binder::ResolveOutputReference` and 9 more · **Runs in the tests** 10,584<!--/facts-->

The centre of the file: 380 lines that turn one `SELECT` into a chain of operators. The order in which it binds is not the order of the text but the order of evaluation.

```mermaid
flowchart BT
  A[Get or IndexScan or Join] --> B[Filter: WHERE]
  B --> C[Aggregate: GROUP BY]
  C --> D[Filter: HAVING]
  D --> E[Window]
  E --> F[Projection]
  F --> G[Distinct]
  G --> H[Sort]
  H --> I[Limit]
```

1. **FROM.** `BindFrom` fills `scope_` and returns a scan or a tree of joins.
2. **Names in ORDER BY and GROUP BY.** `ORDER BY 2` and `ORDER BY total` are replaced by the expression they stand for, before anything looks at them.
3. **WHERE.** With one table, `TryIndexScan` may replace the scan. The filter stays on top in every case: the index only narrows the rows. Then the condition is bound (for the second time, for its key parts).
4. **Windows?** `Contains` looks for `OVER` in the select list and `ORDER BY`.
5. **Order from an index.** Without a `WHERE`-index, with `ORDER BY` *and* `LIMIT` and no window: `TryOrderedIndexScan`.
6. **Grouping.** There is an aggregate step if there is `GROUP BY`, `HAVING`, or an aggregate in the select list. The keys are bound first, against the table; then `aggregate_` is set, and from here on a column must be a key or stand inside an aggregate.
7. **HAVING**, bound inside the grouping, becomes a filter above it.
8. **ORDER BY keys** are bound before the projection, while the table's columns are still visible.
9. **Select list.** `*` becomes one reference per column. Names: the alias, else the column's name, else `column1`, `column2`, …
10. **Window columns** get their final position: after the input row, whose width is known now.
11. **Sort keys.** Each key that is not in the select list is appended to the projection as `__sortN`; the sort then reads positions of the projected row. With `DISTINCT` that is refused, because the extra column would make equal rows different.
12. **Index-only?** If an index scan lies below and *every* column the query touches is in the index, the table is not visited. The columns are gathered twice, from the syntax tree and from the bound plan. The long comment explains why: a missed column would give a wrong answer, a surplus one only a slower query.
13. Stack up window, projection, distinct; add a sort unless `SortIsRedundant`; add the limit, whose two numbers must be constants.

**Limits.** No predicate is moved below a join, joins are done in the written order, and only a single-table query can use an index: `SELECT … FROM a JOIN b ON … WHERE a.id = 5` reads all of `a`. This is the most valuable improvement available to the planner ([chapter 11](../../../11_query_optimisation.md)). `LIMIT ?` is refused, because `ConstantInteger` accepts only literals.

### `Binder::BindSetOperation`

<!--facts-->**Where** [binder.cpp:1698–1731](../../../../../src/planner/binder.cpp#L1698) · **Called by** `Binder::BindSelect` · **Calls** `Binder::BindNested`, `Binder::CommonType`, `SetOpName`, `TypeName` · **Runs in the tests** 14<!--/facts-->

Binds both sides as nested queries, requires equally many columns, finds a common type for each pair, and names the result after the left side. A column is nullable if either side is.

### `Binder::BindFrom`

<!--facts-->**Where** [binder.cpp:1125–1211](../../../../../src/planner/binder.cpp#L1125) · **Called by** `Binder::BindPlainSelect` · **Calls** `Binder::BindDerived`, `Binder::BindExpr`, `Binder::BindView`, `Binder::CheckNameIsFree`, `Binder::ExtractJoinKeys`, `Binder::ResolveTable`, `Binder::ScopeWidth`, `Catalog::GetView`, `IEquals` and 1 more · **Runs in the tests** 10,443<!--/facts-->

One entry of `FROM`, recursively.

- **A name.** The latest `WITH` entry of that name wins, then a view, then a table. While a `WITH` entry is bound, only the entries before it are visible, so it cannot refer to itself. `WITH RECURSIVE` does not exist.
- **A query in brackets.** `BindDerived`.
- **A join.** Bind the left side, note the width, bind the right. Mark the side that an outer join can fill with NULLs. Bind the condition with both sides in scope. Extract pairs of equal keys.

The recursion follows the left side of a join and has no depth check of its own. 50,000 tables separated by commas overflow the stack (finding R-4).

### `Binder::BindNested`

<!--facts-->**Where** [binder.cpp:352–369](../../../../../src/planner/binder.cpp#L352) · **Called by** `Binder::BindDerived`, `Binder::BindInsert`, `Binder::BindSetOperation`, `Binder::BindSubquery` · **Calls** `Binder::BindSelect`, `Binder::SwapState` · **Runs in the tests** 2,483<!--/facts-->

Binds a query inside another one.

1. Make an empty `QueryState` and swap it with the binder's own: the outer query's names, grouping and windows are now set aside in a local variable.
2. Create a `Correlation` that points to that variable, and make it current for a subquery; for an isolated query set none; for a derived table leave the enclosing one.
3. `BindSelect`.
4. Undo 2 and 1, on success and on failure alike: the result is looked at only afterwards.
5. Hand out the columns, and what was read from outside.

**Why swapping works.** The set-aside state lives on this function's stack frame, and `Correlation::outer` points to it. While the inner query binds, `BindOuterColumn` can swap it back in for a moment.

### `Binder::SwapState`

<!--facts-->**Where** [binder.cpp:342–350](../../../../../src/planner/binder.cpp#L342) · **Called by** `Binder::BindCheck`, `Binder::BindNested`, `Binder::BindOuterColumn` · **Runs in the tests** 5,172<!--/facts-->

Nine `std::swap`s: scope, grouping, windows. Swapping instead of copying costs a few pointer moves, and undoing it is the same call again.

### `Binder::BindDerived`

<!--facts-->**Where** [binder.cpp:383–421](../../../../../src/planner/binder.cpp#L383) · **Called by** `Binder::BindCreateView`, `Binder::BindFrom`, `Binder::BindView` · **Calls** `Binder::BindNested`, `Binder::CheckNameIsFree`, `Binder::ScopeWidth`, `Schema::ForQuery` · **Runs in the tests** 1,925<!--/facts-->

Binds a query as a table: check the name; refuse more than 500 such tables in one statement (a chain of `WITH` entries that use the previous one twice doubles at each step); bind it nested; apply the column names given; wrap it in `LogicalDerived`; describe it with a `TableInfo` that has a schema but no storage; add it to the scope.

### `Binder::CheckNameIsFree`

<!--facts-->**Where** [binder.cpp:371–381](../../../../../src/planner/binder.cpp#L371) · **Called by** `Binder::BindDerived`, `Binder::BindFrom` · **Calls** `IEquals` · **Runs in the tests** 10,611<!--/facts-->

Refuses a second table with the same visible name in one `FROM`.

## Expressions

### `Binder::BindExpr`

<!--facts-->**Where** [binder.cpp:803–1121](../../../../../src/planner/binder.cpp#L803) · **Called by** `Binder::BindCheck`, `Binder::BindDefault`, `Binder::BindDelete`, `Binder::BindFrom`, `Binder::BindInsert`, `Binder::BindOuterColumn`, `Binder::BindPlainSelect`, `Binder::BindScalarFunction`, `Binder::BindSubquery` and 5 more · **Calls** `Arena::MakeArray`, `BinaryOpName`, `BindExpr::operator()`, `Binder::BindColumnRef`, `Binder::BindFunctionCall`, `Binder::BindLocalColumn`, `Binder::BindSubquery`, `Binder::CommonType`, `Binder::ConvertLiteral` and 12 more · **Runs in the tests** 185,723<!--/facts-->

A `switch` over all kinds of expression, 320 lines. In each case: bind the children, check their types, create the node. What deserves attention:

- **Depth.** `StackIsLow` first, as everywhere the user controls the recursion.
- **Grouping keys.** Above a `GROUP BY`, a whole expression whose printed form equals a key's becomes a reference to that key's column. So `SELECT v/20 … GROUP BY v/20` works, while `SELECT v/20 … GROUP BY v / 20.0` does not.
- **Columns above a grouping** must be a key; compared by resolved position, so `d` and `t.d` are the same. Otherwise: "must appear in GROUP BY or be used in an aggregate".
- **`AND`, `OR`, `NOT`** need booleans; no number counts as true.
- **Comparisons** convert a string literal next to a date, then need a common type. `WHERE name = 5` is refused at binding, not answered with nothing.
- **Arithmetic.** Dates may take days and be subtracted; strings are refused; `FLOAT` becomes `DOUBLE`.
- **`CASE`** needs branches of compatible types. **A defect:** in `CASE d WHEN '2026-01-01' THEN …` the operand is neither checked against the `WHEN` values nor used to convert them. With a `DATE` column the comparison of a date with a string is never true, so the branch is never taken, without any error. `CASE WHEN d = '2026-01-01' …` works. Finding R-14.
- **Parameters** have no type until they get a value and pass every check here; the evaluator checks again.
- **`*`** outside a select list is an error.

`nullable` is set carefully in some cases and left at its default of true in others (`BETWEEN`, `IN`, `CASE`). It is only a hint.

**Cost.** Linear in the tree, times the printing above a `GROUP BY`: there, every node prints its whole subtree, which is quadratic in depth.

### `Binder::BindColumnRef`

<!--facts-->**Where** [binder.cpp:291–307](../../../../../src/planner/binder.cpp#L291) · **Called by** `Binder::BindExpr` · **Calls** `Binder::BindLocalColumn`, `Binder::BindOuterColumn`, `IEquals` · **Runs in the tests** 20,881<!--/facts-->

Looks in this query first. If the column is absent, prepares the better of two messages, "no such column" or "no table named", and looks further out, unless the reference names a table that exists here: an inner `t` hides an outer one.

### `Binder::BindLocalColumn`

<!--facts-->**Where** [binder.cpp:248–289](../../../../../src/planner/binder.cpp#L248) · **Called by** `Binder::BindColumnRef`, `Binder::BindExpr` · **Calls** `Binder::Make`, `IEquals`, `Schema::column`, `Schema::column_count` · **Runs in the tests** 20,928<!--/facts-->

Goes through all visible tables and all their columns, comparing names without regard to case. No match returns a null pointer, not an error; two matches are an error that names the candidates. `expr->ordinal ≥ 0` is a reference made by `ResolveOutputReference` and is matched by position instead, since names can repeat behind a `*`. The result has the flat position, and is nullable if the column is or if an outer join can pad it.

### `Binder::BindOuterColumn`

<!--facts-->**Where** [binder.cpp:309–340](../../../../../src/planner/binder.cpp#L309) · **Called by** `Binder::BindColumnRef` · **Calls** `Binder::BindExpr`, `Binder::Make`, `Binder::SwapState`, `Status::message`, `ToSExpression` · **Runs in the tests** 27<!--/facts-->

A column of an enclosing query, the heart of correlated subqueries.

1. Swap the enclosing query's state in and make *its* link current.
2. Bind the reference there, by the ordinary rules. If it is not there either, this calls itself one level further out.
3. Swap back.
4. If the message says the column is absent, return the *inner* message, which helps the user more. The test is `starts_with("no such column")`: the text of an error message decides the flow. A status code of its own would be safer.
5. Look for the same expression among those already read from outside; add it if new.
6. Return a `BoundOuterRef` with its position.

**Two levels.** In `SELECT … FROM a WHERE EXISTS (SELECT … FROM b WHERE EXISTS (SELECT … FROM c WHERE c.x = a.x))`, the middle query gets `a.x` as an outer value although it does not mention it, and passes it on. So each level only ever reads from the one directly around it.

### `Binder::BindFunctionCall`

<!--facts-->**Where** [binder.cpp:722–757](../../../../../src/planner/binder.cpp#L722) · **Called by** `Binder::BindExpr` · **Calls** `Binder::BindScalarFunction`, `Binder::BindWindowFunction`, `Binder::DescribeAggregate`, `Binder::Make`, `IsAggregateName`, `ToSExpression` · **Runs in the tests** 11,331<!--/facts-->

Sends window calls and scalar functions to their own functions. For an aggregate: refuse nesting; refuse where nothing groups; describe it; look for one with the same printed form and share it (`SELECT COUNT(*) … HAVING COUNT(*) > 1` counts once); else add it. Returns a `BoundAggregateRef`.

### `Binder::BindScalarFunction`

<!--facts-->**Where** [binder.cpp:511–637](../../../../../src/planner/binder.cpp#L511) · **Called by** `Binder::BindFunctionCall` · **Calls** `Arena::MakeArray`, `BindScalarFunction::operator()`, `Binder::BindExpr`, `Binder::CommonType`, `Binder::ConvertLiteral`, `Binder::Make`, `IEquals`, `IsFloating`, `IsIntegral` and 3 more · **Runs in the tests** 61<!--/facts-->

A table of names with argument counts, then type rules per function. An argument of unknown type is let through; the evaluator checks it. `COALESCE` finds a common type; `ROUND`, `ABS`, `FLOOR`, `CEIL` keep decimals decimal and floats double.

### `Binder::DescribeAggregate`

<!--facts-->**Where** [binder.cpp:639–720](../../../../../src/planner/binder.cpp#L639) · **Called by** `Binder::BindFunctionCall`, `Binder::DescribeWindowFunction` · **Calls** `Binder::BindExpr`, `Binder::CollectBoundColumns`, `DescribeAggregate::operator()`, `IsNumeric`, `TypeName` · **Runs in the tests** 11,230<!--/facts-->

Determines the kind, the argument and the type.

| Aggregate | Result type |
|---|---|
| `COUNT` | `BIGINT` |
| `SUM` | `INTEGER` → `BIGINT`, otherwise the argument's |
| `AVG` | `DECIMAL` stays `DECIMAL`, otherwise `DOUBLE` |
| `MIN`, `MAX` | The argument's |

While the argument is bound, `in_aggregate_argument_` allows plain columns. An aggregate in a subquery that reads *only* outer columns belongs, by the standard, to the outer query. Slate refuses it instead of computing something else: `refs` tells whether outer columns were read, `CollectBoundColumns` whether own ones were.

### `Binder::BindSubquery`

<!--facts-->**Where** [binder.cpp:759–801](../../../../../src/planner/binder.cpp#L759) · **Called by** `Binder::BindExpr` · **Calls** `Arena::MakeArray`, `Binder::BindExpr`, `Binder::BindNested`, `Binder::CommonType`, `Binder::ConvertLiteral`, `Binder::Make`, `TypeName` · **Runs in the tests** 524<!--/facts-->

Binds the left side of `IN` in the outer query and the subquery nested; checks that there is one column (except for `EXISTS`) and that types can be compared; stores the plan in the statement and the outer values in the node.

### `Binder::Contains`

<!--facts-->**Where** [binder.cpp:448–503](../../../../../src/planner/binder.cpp#L448) · **Called by** `Binder::BindPlainSelect`, `Binder::ContainsAggregate` · **Calls** `Binder::ContainsAggregate`, `IsAggregateName` · **Runs in the tests** 48,594<!--/facts-->

Is there an aggregate or a window function in this expression? Walks the syntax tree, but not into subqueries, whose aggregates are their own.

**A defect.** Three cases, `CAST`, unary operators and `IS NULL`, call `ContainsAggregate` and thereby forget which `kind` was asked for. So a window function inside them is not found, and the query is refused. `x IN (SELECT …)` has no case at all, so `SELECT COUNT(*) IN (SELECT 3) FROM t` is refused as well. The change needed is `Contains(…, kind)` in three lines and one more case. Finding R-15.

### `Binder::CommonType`

<!--facts-->**Where** [binder.cpp:177–209](../../../../../src/planner/binder.cpp#L177) · **Called by** `Binder::BindExpr`, `Binder::BindScalarFunction`, `Binder::BindSetOperation`, `Binder::BindSubquery`, `Binder::DescribeWindowFunction` · **Calls** `CommonType::operator()`, `IsVariableLength` · **Runs in the tests** 5,749<!--/facts-->

The type in which two values are compared or combined.

1. Equal: that type. One unknown: the other.
2. Both numeric-like: the higher in `BOOLEAN < INTEGER = DATE < BIGINT = TIMESTAMP < DECIMAL < FLOAT < DOUBLE`; `DECIMAL` with `FLOAT` gives `DOUBLE`, because a 24-bit mantissa cannot stand for a decimal.
3. Both strings: `VARCHAR`.
4. Otherwise `kInvalid`, "no common type".

Dates and booleans being ranked with the numbers means that `DATE = INTEGER` passes this test; the arithmetic part of `BindExpr` refuses them separately, comparisons do not.

### `Binder::ConvertLiteral`

<!--facts-->**Where** [binder.cpp:130–145](../../../../../src/planner/binder.cpp#L130) · **Called by** `Binder::BindExpr`, `Binder::BindScalarFunction`, `Binder::BindSubquery`, `Binder::DescribeWindowFunction`, `Binder::TryIndexScan` · **Calls** `CastValue`, `IsVariableLength`, `ParseDate`, `ParseTimestamp`, `Status::message`, `Value::AsString` · **Runs in the tests** 11,921<!--/facts-->

Gives a string literal the type of the `DATE` or `TIMESTAMP` it meets, changing the node in place. If the target is a date but the text has a time, it becomes a timestamp, since `day < '2026-01-01 12:00'` is a different question from `day < '2026-01-01'`. Only literals: a `VARCHAR` column next to a date is an error.

### `Binder::IsRowIndependent`

<!--facts-->**Where** [binder.cpp:147–173](../../../../../src/planner/binder.cpp#L147) · **Called by** `Binder::BindDefault`, `Binder::TryIndexScan` · **Runs in the tests** 2,458<!--/facts-->

Is the value the same for every row, so that it can be computed before a scan starts? True for constants, parameters, outer values, and operators and functions over them. `BETWEEN`, `IN`, `CASE` and `IS NULL` fall under `default: false`, which is safe and slightly too strict.

### `Binder::ConstantInteger`

<!--facts-->**Where** [binder.cpp:230–244](../../../../../src/planner/binder.cpp#L230) · **Called by** `Binder::BindPlainSelect`, `Binder::BindWindowFunction` · **Calls** `TypeName`, `Value::GetBigInt`, `Value::type` · **Runs in the tests** 1,263<!--/facts-->

A non-negative integer from a constant, for `LIMIT`, `OFFSET` and window frames.

### `Binder::ResolveOutputReference`

<!--facts-->**Where** [binder.cpp:83–128](../../../../../src/planner/binder.cpp#L83) · **Called by** `Binder::BindPlainSelect` · **Calls** `Arena::CopyString`, `Arena::Make`, `IEquals`, `Schema::ColumnIndex`, `Schema::column`, `Schema::column_count`, `Value::AsBigInt`, `Value::IsNull`, `Value::type` · **Runs in the tests** 2,535<!--/facts-->

Replaces `ORDER BY 2` and `ORDER BY alias` by what they stand for. A position counts through the select list, and inside a `*` through the tables' columns; for those it makes a reference by position. `columns_first` is the standard's difference between the clauses: in `GROUP BY` a real column wins over an alias, in `ORDER BY` the alias does.

## Choosing an index

### `Binder::TryIndexScan`

<!--facts-->**Where** [binder.cpp:1527–1629](../../../../../src/planner/binder.cpp#L1527) · **Called by** `Binder::BindDelete`, `Binder::BindPlainSelect`, `Binder::BindUpdate` · **Calls** `Binder::BindExpr`, `Binder::CollectEqualities`, `Binder::CollectRanges`, `Binder::ConvertLiteral`, `Binder::IsRowIndependent`, `Catalog::GetTableIndexes`, `CostModel::Gather`, `CostModel::IndexScan`, `CostModel::SequentialScan` and 2 more · **Runs in the tests** 3,442<!--/facts-->

Tries to replace a table scan. Returns null to keep it.

1. Collect `column = value` and ranges from the condition's `AND` parts. None: null.
2. Get the statistics (perhaps by counting the whole table, once).
3. For each index: take equalities for as many leading columns as possible. Each value is bound, must not depend on the row, and a date literal is converted.
4. If a column is left and has a range, bind its ends.
5. Neither: skip this index.
6. Price it, keep the cheapest.
7. Return it only if it beats the table scan (or if forced).

**Example.** Index on `(a, b, c)`, condition `a = 1 AND b > 5 AND c = 2`: the prefix is `a = 1`, the range is `b > 5`; `c = 2` is not used by the index, since entries with `b > 5` are not sorted by `c`. The filter above checks it.

**A cost that grows exponentially.** Step 3 binds the value, and afterwards `BindPlainSelect` binds the whole condition again. If the value is a subquery whose own condition is of this form, each level doubles the work. `id = (SELECT id FROM t WHERE id = (…))`, 22 levels deep, takes 6.3 s to bind; each further level doubles it. Finding R-16. Binding the condition first and searching for keys in the *bound* tree would solve this, and would make `CollectReferencedColumns` unnecessary too.

### `Binder::CollectEqualities`

<!--facts-->**Where** [binder.cpp:1223–1245](../../../../../src/planner/binder.cpp#L1223) · **Called by** `Binder::TryIndexScan` · **Calls** `Binder::OwnColumn` · **Runs in the tests** 3,530<!--/facts-->

Splits at `AND` and records `column = value`, in either order. `OR` ends the search. The first equality for a column wins; a second one stays in the filter.

### `Binder::CollectRanges`

<!--facts-->**Where** [binder.cpp:1247–1303](../../../../../src/planner/binder.cpp#L1247) · **Called by** `Binder::TryIndexScan` · **Calls** `Binder::OwnColumn` · **Runs in the tests** 3,530<!--/facts-->

The same for `<`, `<=`, `>`, `>=` and `BETWEEN`, turning `5 < x` into `x > 5`. For a second bound on the same side the last one wins, even if the first was narrower; correct, since the filter remains.

### `Binder::OwnColumn`

<!--facts-->**Where** [binder.cpp:423–434](../../../../../src/planner/binder.cpp#L423) · **Called by** `Binder::CollectEqualities`, `Binder::CollectRanges` · **Calls** `IEquals`, `Schema::ColumnIndex` · **Runs in the tests** 10,750<!--/facts-->

The column of this table that an expression names, if it is a plain reference. In a subquery, `c.id` must not be taken for this table's `id`, so a qualifier has to match. An *unqualified* name always means the inner table, by the rules of SQL.

### `Binder::TryOrderedIndexScan`

<!--facts-->**Where** [binder.cpp:1313–1342](../../../../../src/planner/binder.cpp#L1313) · **Called by** `Binder::BindPlainSelect` · **Calls** `Catalog::GetTableIndexes`, `Schema::ColumnIndex` · **Runs in the tests** 1,236<!--/facts-->

Looks for an index whose first columns are the `ORDER BY` columns, all in one direction, and returns an unlimited scan of it. It is not priced: it is only tried with a `LIMIT`. Whether it helps depends on the limit; with `LIMIT 1000000` it fetches a million rows in random order.

### `Binder::SortIsRedundant`

<!--facts-->**Where** [binder.cpp:1344–1378](../../../../../src/planner/binder.cpp#L1344) · **Called by** `Binder::BindPlainSelect` · **Calls** `Schema::ColumnIndex` · **Runs in the tests** 2,485<!--/facts-->

Looks down through filters and projections for an index scan and compares its columns and direction with `ORDER BY`. A wrong "yes" would return rows in the wrong order, so it says yes only in the simplest case. Missed: after `WHERE a = 1`, an index on `(a, b)` does deliver rows ordered by `b`, but the sort stays.

The remark at `TryOrderedIndexScan`'s call and here that a `LIMIT 10` then reads "ten rows" is true for table rows only: the scan first collects *all* matching index entries (finding R-17, in [`executor.cpp`](../execution/executor.cpp.md)).

### `Binder::CollectBoundColumns`

<!--facts-->**Where** [binder.cpp:1380–1442](../../../../../src/planner/binder.cpp#L1380) · **Called by** `Binder::BindAlterConstraints`, `Binder::BindPlainSelect`, `Binder::DescribeAggregate`, `Binder::JoinSideOf` · **Runs in the tests** 32,191<!--/facts-->

Adds the positions of all columns a bound expression reads. Subqueries contribute what they read from outside; aggregate results contribute nothing.

### `Binder::CollectReferencedColumns`

<!--facts-->**Where** [binder.cpp:1444–1525](../../../../../src/planner/binder.cpp#L1444) · **Called by** `Binder::BindPlainSelect` · **Calls** `Schema::ColumnIndex`, `Schema::column_count` · **Runs in the tests** 6,932<!--/facts-->

The same for the syntax tree, by name. A name that also exists in this table counts even if it belongs to an outer query: too many, never too few.

### `Binder::ExtractJoinKeys`

<!--facts-->**Where** [binder.cpp:1650–1679](../../../../../src/planner/binder.cpp#L1650) · **Called by** `Binder::BindFrom` · **Calls** `Binder::JoinSideOf` · **Runs in the tests** 68<!--/facts-->

Splits a join condition at `AND` and collects pairs `left = right` in which each side reads exactly one input. `a.x = b.y + 1` qualifies; `a.x + b.y = 5` does not; under `OR` nothing does.

### `Binder::JoinSideOf`

<!--facts-->**Where** [binder.cpp:1631–1648](../../../../../src/planner/binder.cpp#L1631) · **Called by** `Binder::ExtractJoinKeys` · **Calls** `Binder::CollectBoundColumns` · **Runs in the tests** 94<!--/facts-->

Which input an expression reads: −1 none, 0 left, 1 right, 2 both. Compares column positions with the left width.

## Writes

### `Binder::BindInsert`

<!--facts-->**Where** [binder.cpp:2116–2218](../../../../../src/planner/binder.cpp#L2116) · **Called by** `Binder::BindStatement` · **Calls** `Binder::BindExpr`, `Binder::BindNested`, `Binder::BindWriteRules`, `Binder::Make`, `Binder::ResolveWritableTable`, `IsAssignable`, `ParseValue`, `Schema::ColumnIndex`, `Schema::column` and 4 more · **Runs in the tests** 4,141<!--/facts-->

1. Resolve the table, which must not be a system table.
2. Turn the column list into positions; no list means all, in order; repeats are an error.
3. `BindWriteRules`: locks and `CHECK`s.
4. **From a query:** bind it isolated, compare the number of columns and the types, note the defaults. `INSERT INTO t SELECT … FROM t` is allowed; the executor reads everything first.
5. **From `VALUES`:** for each row, bind the values, check that they can be stored, and fill the other columns with their default or NULL. A `NOT NULL` column without either is refused here, before any row is written.

### `Binder::BindUpdate`

<!--facts-->**Where** [binder.cpp:2220–2269](../../../../../src/planner/binder.cpp#L2220) · **Called by** `Binder::BindStatement` · **Calls** `Binder::BindExpr`, `Binder::BindWriteRules`, `Binder::ResolveWritableTable`, `Binder::TryIndexScan`, `IsAssignable`, `Schema::ColumnIndex`, `Schema::column`, `TypeName`, `Value::IsNull` · **Runs in the tests** 1,644<!--/facts-->

Builds a scan (perhaps through an index) and a filter to find the rows; binds each assignment against the *old* row; refuses unknown and repeated columns, wrong types, and a literal NULL for a `NOT NULL` column. Write rules are bound for the assigned columns only.

### `Binder::BindDelete`

<!--facts-->**Where** [binder.cpp:2271–2297](../../../../../src/planner/binder.cpp#L2271) · **Called by** `Binder::BindStatement` · **Calls** `Binder::BindExpr`, `Binder::BindWriteRules`, `Binder::ResolveWritableTable`, `Binder::TryIndexScan` · **Runs in the tests** 167<!--/facts-->

As `BindUpdate`, without assignments.

## Definitions

### `Binder::BindCreateTable`

<!--facts-->**Where** [binder.cpp:2313–2428](../../../../../src/planner/binder.cpp#L2313) · **Called by** `Binder::BindStatement` · **Calls** `BindCreateTable::operator()`, `Binder::BindConstraints`, `Binder::BindDefault`, `Catalog::GetIndex`, `Catalog::GetTable`, `Catalog::GetView`, `IEquals`, `Schema::Create` · **Runs in the tests** 531<!--/facts-->

1. The name must be free among tables and views. `IF NOT EXISTS` with an existing table gives a plan that does nothing, without comparing the definitions.
2. Collect the columns; bind each default.
3. Collect keys from columns and from the table. A `PRIMARY KEY` that is also `UNIQUE` gets one index; more than one primary key is an error; key columns become `NOT NULL`.
4. Name the indexes: given names must be free; others become `t_pkey`, `t_col_key`, with a number if taken.
5. `Schema::Create` checks names and types.
6. Bind the constraints against a temporary description of the table.

### `Binder::BindDefault`

<!--facts-->**Where** [binder.cpp:2299–2311](../../../../../src/planner/binder.cpp#L2299) · **Called by** `Binder::BindAlterTable`, `Binder::BindCreateTable` · **Calls** `Binder::BindExpr`, `Binder::IsRowIndependent`, `IsAssignable`, `TypeName` · **Runs in the tests** 21<!--/facts-->

A default must be constant and storable: no column, no parameter. A subquery that reads no outer column passes `IsRowIndependent` and is refused later, by the executor, for lack of anything to run it.

### `Binder::BindDropTable`

<!--facts-->**Where** [binder.cpp:2430–2446](../../../../../src/planner/binder.cpp#L2430) · **Called by** `Binder::BindStatement` · **Calls** `Binder::CheckNoViewUses`, `Binder::ResolveWritableTable`, `Catalog::GetTable`, `Catalog::ReferencesTo` · **Runs in the tests** 76<!--/facts-->

Refuses while another table's foreign key or a view needs the table. `IF EXISTS` with no table gives an empty plan.

### `Binder::BindAlterTable`

<!--facts-->**Where** [binder.cpp:2448–2518](../../../../../src/planner/binder.cpp#L2448) · **Called by** `Binder::BindStatement` · **Calls** `BindAlterTable::operator()`, `Binder::BindAlterConstraints`, `Binder::BindDefault`, `Binder::ResolveWritableTable`, `Catalog::GetTable`, `Catalog::GetTableIndexes`, `Catalog::GetView`, `Schema::ColumnIndex`, `Schema::Create` and 1 more · **Runs in the tests** 82<!--/facts-->

Computes the schema as it will be: a column added at the end, removed or renamed. Refuses adding a primary key or a unique column, removing the last column, and removing one that an index uses. The constraints are left to `BindAlterConstraints`.

### `Binder::BindCreateIndex`

<!--facts-->**Where** [binder.cpp:2549–2570](../../../../../src/planner/binder.cpp#L2549) · **Called by** `Binder::BindStatement` · **Calls** `Binder::ResolveWritableTable`, `Catalog::GetIndex`, `Schema::ColumnIndex` · **Runs in the tests** 168<!--/facts-->

Resolves the table and columns. Does not notice a column named twice; that costs space but does no harm.

### `Binder::BindDropIndex`

<!--facts-->**Where** [binder.cpp:2520–2547](../../../../../src/planner/binder.cpp#L2520) · **Called by** `Binder::BindStatement` · **Calls** `Catalog::FindUniqueIndex`, `Catalog::GetIndex`, `Catalog::ReferencesTo` · **Runs in the tests** 8<!--/facts-->

Refuses for the primary key and for an index that a foreign key relies on. It adds the table to `tables_written`, so the drop waits for everyone who uses the index.

### `Binder::BindTransaction`

<!--facts-->**Where** [binder.cpp:2572–2576](../../../../../src/planner/binder.cpp#L2572) · **Called by** `Binder::BindStatement` · **Runs in the tests** 3<!--/facts-->

Passes the action on.

## Small functions

| Function | Defined | What it does |
|---|---|---|
| `IEquals` | [binder.cpp:16–25](../../../../../src/planner/binder.cpp#L16) | Equal without regard to ASCII case. |
| `IsAggregateName` | [binder.cpp:27–30](../../../../../src/planner/binder.cpp#L27) | One of the five aggregate names? |
| `IsCastable` | [binder.cpp:33–37](../../../../../src/planner/binder.cpp#L33) | What `CAST` allows beyond ordinary assignment: anything to and from strings, boolean to and from integers. |
| `AggregateKindName` | [binder.cpp:436–446](../../../../../src/planner/binder.cpp#L436) | A kind's name for plans; `COUNT*` for `COUNT(*)`. |
| `Binder::ResolveTable` | [binder.cpp:61–71](../../../../../src/planner/binder.cpp#L61) | Finds a table and records it as read. For a view, says that it is one. |
| `Binder::ResolveWritableTable` | [binder.cpp:73–81](../../../../../src/planner/binder.cpp#L73) | The same, refusing system tables, and records it as written. |
| `Binder::IsGroupingKey` | [binder.cpp:505–509](../../../../../src/planner/binder.cpp#L505) | Is the printed form among the keys'? Nothing calls it: `BindExpr` has the same search inline (R-26). |
| `Binder::IsComparisonOp` | [binder.cpp:211–224](../../../../../src/planner/binder.cpp#L211) | Comparison or `LIKE`. |
| `Binder::IsLogicalOp` | [binder.cpp:226–228](../../../../../src/planner/binder.cpp#L226) | `AND` or `OR`. |
| `Binder::ScopeWidth` | [binder.cpp:1215–1219](../../../../../src/planner/binder.cpp#L1215) | The number of columns of all visible tables: where the next one starts. |

## Tests

`tests/unit/planner/binder_test.cpp`, including one that binds anything the parser accepts (`NeverCrashesOnAnythingThatParses`); `executor_test.cpp` for index choice, index-only scans and joins; `sql_correctness_test.cpp`, which checks that what is accepted is also answered correctly. What is missing: a test that a range uses an index *without* forcing it, `CASE` on a date, a window function inside `CAST`, and nested subqueries with a time limit.

**Known faults here:** aggregates are recognised as equal by their printed text, so two that differ only in a type or a subquery are taken for one (R-35); tables joined with a comma are multiplied and then filtered (R-39); ranges never use an index (R-21). All in [chapter 20](../../../20_weaknesses_and_future_improvements.md).
