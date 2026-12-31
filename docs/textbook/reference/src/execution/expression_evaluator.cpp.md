# `src/execution/expression_evaluator.cpp`

**Why it exists.** The interpreter for expressions. **Depends on** decimal arithmetic, casts, UTF-8, the scalar functions. It runs once per row and expression, which makes it one of the hottest files in the engine.

## Three-valued logic

| Function | Defined | What it does |
|---|---|---|
| `TrileanAnd` | [expression_evaluator.cpp:109–115](../../../../../src/execution/expression_evaluator.cpp#L109) | False if either is false, else unknown if either is unknown, else true. |
| `TrileanOr` | [expression_evaluator.cpp:117–122](../../../../../src/execution/expression_evaluator.cpp#L117) | True if either is true, else unknown if either is unknown, else false. |
| `TrileanNot` | [expression_evaluator.cpp:124–131](../../../../../src/execution/expression_evaluator.cpp#L124) | Swaps true and false; unknown stays. |
| `FromBool` | [expression_evaluator.cpp:18](../../../../../src/execution/expression_evaluator.cpp#L18) | A `bool` as a `Trilean`. |
| `ToTrilean` | [expression_evaluator.cpp:20–24](../../../../../src/execution/expression_evaluator.cpp#L20) | A value as a `Trilean`; NULL, and anything not boolean, is unknown. |
| `FromTrilean` | [expression_evaluator.cpp:26–29](../../../../../src/execution/expression_evaluator.cpp#L26) | Back to a value; unknown becomes a boolean NULL. |

## Evaluation

### `ExpressionEvaluator::Evaluate`

<!--facts-->**Where** [expression_evaluator.cpp:199–491](../../../../../src/execution/expression_evaluator.cpp#L199) · **Called by** `AggregateExecutor::Init`, `DefaultText`, `EvaluateFunction`, `EvaluateInsertRow`, `ExpressionEvaluator::EvaluatePredicate`, `HashJoinExecutor::MakeKey`, `IndexScanExecutor::Init`, `ProjectionExecutor::Next`, `RunDml` and 3 more · **Calls** `AppendHashKey`, `AsDouble`, `DateArithmetic`, `DecimalArithmetic`, `DecimalNegate`, `EvaluateFunction`, `ExpressionEvaluator::CompareValues`, `ExpressionEvaluator::MatchesLike`, `FromTrilean` and 21 more · **Runs in the tests** 10,856,952<!--/facts-->

A recursive `switch` over the node's kind.

1. Refuse if the stack is low.
2. **Constant, column, aggregate result, outer value, parameter:** fetch by position, checking the bounds. An index out of range is reported as an internal error, not read.
3. **`AND`, `OR`:** the left side first. `FALSE AND …` and `TRUE OR …` do not evaluate the right side, so `x <> 0 AND 10 / x > 1` does not divide by zero. The standard does not promise an order; many queries rely on it.
4. **Comparisons** through `CompareValues`. `LIKE` and `||` check for strings again because of parameters.
5. **Arithmetic.** NULL gives NULL. Then dates, whole numbers, decimals, and last floating point. The choice depends on the *values'* types and on the expression's: `CASE … THEN 1.5 ELSE 5 END` is a decimal expression that sometimes yields an integer. Division by zero is an error, and so is a result that becomes infinite.
6. **`BETWEEN`** is `>= AND <=` in three-valued logic. **`IN`** compares one by one; if nothing matches but a NULL was seen, the answer is unknown.
7. **`CASE`** takes the first branch that is *true*.
8. **Subqueries:** ask `context.subqueries`. For `IN`, look the key up in the hash set. For a scalar, copy a string into the arena, because the cache may throw the result away before the row is finished.

**Cost.** One call, one switch and one `Value` (40 bytes with its `Result`) per node. A compiled or vectorised evaluator would be several times faster. `IN` with a long list is linear; a hash set, as for subqueries, would be better from about ten items on.

**Failure.** The first error ends the statement; the transaction undoes what it wrote.

**Example.** `WHERE NOT (x = 5)` with `x` NULL: `NULL = 5` → unknown → NOT unknown → unknown → the row is dropped. With two-valued logic it would be kept.

### `ExpressionEvaluator::EvaluatePredicate`

<!--facts-->**Where** [expression_evaluator.cpp:193–197](../../../../../src/execution/expression_evaluator.cpp#L193) · **Called by** `CollectTargets`, `FilterExecutor::Next`, `HashJoinExecutor::Next`, `MeetsChecks`, `NestedLoopJoinExecutor::Next` · **Calls** `ExpressionEvaluator::Evaluate`, `ToTrilean` · **Runs in the tests** 922,931<!--/facts-->

`Evaluate`, then `ToTrilean`.

### `ExpressionEvaluator::CompareValues`

<!--facts-->**Where** [expression_evaluator.cpp:172–191](../../../../../src/execution/expression_evaluator.cpp#L172) · **Called by** `AggregateState::Offer`, `CompareForSort`, `EvaluateFunction`, `ExpressionEvaluator::Evaluate` · **Calls** `FromBool`, `Value::Compare`, `Value::IsNull` · **Runs in the tests** 5,928,473<!--/facts-->

NULL on either side: unknown. Otherwise `Value::Compare`, which returns nothing for a NaN or for types that cannot be compared: unknown as well. That second case is why `CASE date_column WHEN 'text'` fails silently instead of with an error (R-14): a comparison that makes no sense looks like one with a NULL.

### `ExpressionEvaluator::MatchesLike`

<!--facts-->**Where** [expression_evaluator.cpp:133–170](../../../../../src/execution/expression_evaluator.cpp#L133) · **Called by** `ExpressionEvaluator::Evaluate` · **Calls** `Utf8Length` · **Runs in the tests** 67<!--/facts-->

`LIKE` with `%` and `_`, without recursion.

1. Walk through text and pattern together.
2. At `%`, remember both positions and first let it match nothing.
3. On a mismatch, return to the last `%`, let it take one more character, and go on.
4. At the end of the text, only `%` may be left in the pattern.

**Why one memory is enough.** If a later `%` was reached, an earlier one cannot help any more: whatever it could take, the later one can take too.

**Cost.** O(1) memory. The comment calls the time "linear in practice". The worst case is O(text × pattern), for `'%aaaab'` on a text of many `a`s, but never exponential.

**Trace** of `'banana' LIKE '%ana'`:

| Text at | Pattern at | What happens |
|---|---|---|
| b | % | remember (0, 0) |
| b | a | mismatch: `%` takes b |
| a n a | a n a | match; pattern used up, text is not |
| n | – | mismatch: `%` takes ba |
| n | a | mismatch: `%` takes ban |
| a n a | a n a | both at the end: true |

There is no `ESCAPE`, and matching distinguishes upper and lower case.

### `IntegerArithmetic`

<!--facts-->**Where** [expression_evaluator.cpp:58–83](../../../../../src/execution/expression_evaluator.cpp#L58) · **Called by** `ExpressionEvaluator::Evaluate` · **Calls** `CastValue`, `Status::OutOfRange`, `Value::BigInt`, `Value::GetBigInt` · **Runs in the tests** 251,904<!--/facts-->

Whole numbers in 64 bits with `__builtin_*_overflow`; an overflow is an error. `INT64_MIN / -1` is caught, as it traps on x86; `% -1` is always 0. An `INTEGER` result is checked for 32 bits by the cast. Going through `double` would be wrong beyond 2⁵³.

### `DateArithmetic`

<!--facts-->**Where** [expression_evaluator.cpp:86–105](../../../../../src/execution/expression_evaluator.cpp#L86) · **Called by** `ExpressionEvaluator::Evaluate` · **Calls** `IsIntegral`, `Status::OutOfRange`, `Status::TypeMismatch`, `Value::BigInt`, `Value::Date`, `Value::GetBigInt`, `Value::type` · **Runs in the tests** 3<!--/facts-->

Date ± days, and date − date in days. Results outside the years 0000 to 9999 are errors: −719,528 and 2,932,896 are the days from 1970 to those limits.

| Function | Defined | What it does |
|---|---|---|
| `AsDouble` | [expression_evaluator.cpp:32–41](../../../../../src/execution/expression_evaluator.cpp#L32) | Any number as a double; false for other types. |
| `DecimalArithmetic` | [expression_evaluator.cpp:43–54](../../../../../src/execution/expression_evaluator.cpp#L43) | Converts both sides to decimal and calls the exact operation. |

## Tests

`tests/unit/execution/executor_test.cpp`: three-valued logic, `LIKE` with hostile patterns, short-circuiting; `sql_correctness_test.cpp`: overflow, dates.
