# `src/execution/scalar_function.cpp`

**Why it exists.** The functions of one row's values, `UPPER` to `DAY`, and `CAST`. **Used by** the evaluator. **Depends on** `decimal.h`, `utf8.h`, `value_cast.h`.

## Functions

### `EvaluateFunction`

<!--facts-->**Where** [scalar_function.cpp:127–251](../../../../../src/execution/scalar_function.cpp#L127) · **Called by** `ExpressionEvaluator::Evaluate` · **Calls** `Cast`, `CastValue`, `DatePart`, `DecimalNegate`, `DecimalRescale`, `EvaluateFunction::operator()`, `ExpressionEvaluator::CompareValues`, `ExpressionEvaluator::Evaluate`, `IsFloating` and 20 more · **Runs in the tests** 108<!--/facts-->

1. `COALESCE` returns the first value that is not NULL and does not evaluate the rest. `NULLIF` returns NULL if its two values are equal.
2. All others evaluate every argument; one NULL makes the result NULL.
3. Check types again. The binder did that, but it knows nothing about a parameter's.
4. A `switch` over the functions.

**Memory.** A vector for the arguments on every call. A fixed array of three would avoid the allocation.

**`COALESCE` and types.** The value is returned as it is, not converted to the common type that the binder found. `COALESCE(int_column, 1.5)` can therefore yield an `INTEGER` value in a `DECIMAL` expression. The arithmetic knows this and looks at both the values and the expression's type.

### `Cast`

<!--facts-->**Where** [scalar_function.cpp:37–55](../../../../../src/execution/scalar_function.cpp#L37) · **Called by** `EvaluateFunction` · **Calls** `CastValue`, `IsIntegral`, `IsNumeric`, `IsVariableLength`, `OwnString`, `ParseValue`, `Utf8Offset`, `Value::AsBoolean`, `Value::AsString` and 5 more · **Runs in the tests** 40<!--/facts-->

| From → to | Rule |
|---|---|
| anything → string | `ValueText`; `VARCHAR(n)` cuts after n characters, as the standard says for explicit casts (an *assignment* that is too long is an error) |
| string → anything | `ParseValue`; text that does not fit is an error |
| boolean ↔ integer | 1 and 0; every other number is true |
| the rest | `CastValue` |

### `Round`

<!--facts-->**Where** [scalar_function.cpp:69–94](../../../../../src/execution/scalar_function.cpp#L69) · **Called by** `EvaluateFunction` · **Calls** `IsFloating`, `RoundDecimal`, `Status::OutOfRange`, `Value::BigInt`, `Value::Double`, `Value::GetBigInt`, `Value::GetDouble`, `Value::type` · **Runs in the tests** 11<!--/facts-->

`ROUND(x, digits)` for integers and floating point. Integers with negative `digits` round half away from zero, with a check for overflow. Doubles are multiplied by a power of ten, rounded and divided; this is subject to the usual errors (`ROUND(2.675, 2)` gives 2.68 only because 2.675·100 happens to be rounded up). Decimals go to `RoundDecimal`, which is exact.

### `RoundDecimal`

<!--facts-->**Where** [scalar_function.cpp:57–67](../../../../../src/execution/scalar_function.cpp#L57) · **Called by** `Round` · **Calls** `DecimalRescale`, `Value::AsDecimal`, `Value::Decimal`, `Value::scale` · **Runs in the tests** 7<!--/facts-->

Fewer decimals: rescale. Negative digits: change the scale so that the wanted digit becomes the last one before the point, round, change back.

### `Substring`

<!--facts-->**Where** [scalar_function.cpp:107–123](../../../../../src/execution/scalar_function.cpp#L107) · **Called by** `EvaluateFunction` · **Calls** `OwnString`, `Status::InvalidArgument`, `Utf8Offset`, `Value::GetBigInt` · **Runs in the tests** 5<!--/facts-->

`SUBSTR(text, start, length)`, counting characters from 1. The range may begin before the string, as the standard defines it: `SUBSTR('abc', 0, 2)` is `'a'`. The end is computed with an overflow check.

| Function | Defined | What it does |
|---|---|---|
| `OwnString` | [scalar_function.cpp:19–25](../../../../../src/execution/scalar_function.cpp#L19) | Puts a computed string into the caller's arena and returns a value pointing to it. |
| `MapCase` | [scalar_function.cpp:28–35](../../../../../src/execution/scalar_function.cpp#L28) | Upper or lower case for ASCII letters only. `UPPER('é')` returns `é`. |
| `DatePart` | [scalar_function.cpp:96–105](../../../../../src/execution/scalar_function.cpp#L96) | Year, month or day, with `std::chrono::year_month_day` (C++20). |

## Tests

`tests/unit/api/sql_correctness_test.cpp`.
