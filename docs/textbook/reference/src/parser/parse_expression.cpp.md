# `src/parser/parse_expression.cpp`

**Why it exists.** Expressions such as `a + b * c = 5 AND NOT d`, with *Pratt's* method. [Chapter 9](../../../09_sql_parser.md) develops it from the beginning.

**The idea.** Each operator has a *binding power*, a number. `ParseExpr(min)` reads an operand and then goes on as long as the next operator binds at least as strongly as `min`. One loop and one table replace a function per level of precedence.

| Power | Operators |
|---|---|
| 10 | `OR` |
| 20 | `AND` |
| 30 | `NOT` in front |
| 40 | `=` `<>` `<` `<=` `>` `>=` `IS` `IN` `LIKE` `BETWEEN` |
| 45 | <code>&#124;&#124;</code> |
| 50 | `+` `-` |
| 60 | `*` `/` `%` |
| 70 | `-` in front |

### `Parser::ParseExpr`

<!--facts-->**Where** [parse_expression.cpp:121–141](../../../../../src/parser/parse_expression.cpp#L121) · **Called by** `Parser::ParseCheck`, `Parser::ParseColumnDef`, `Parser::ParseDelete`, `Parser::ParseFrameBound`, `Parser::ParseFromClause`, `Parser::ParseInfix`, `Parser::ParseInsert`, `Parser::ParseOrderBy`, `Parser::ParsePrefix` and 4 more · **Calls** `InfixBindingPower`, `Parser::Advance`, `Parser::ErrorAt`, `Parser::Nesting::too_deep`, `Parser::ParseInfix`, `Parser::ParsePrefix`, `Parser::Peek`, `StackRemaining` · **Runs in the tests** 189,771<!--/facts-->

1. Read an operand (`ParsePrefix`).
2. Next operator: too weak → return.
3. `NOT NULL` after a value belongs to a column definition → return.
4. Consume it, `ParseInfix` reads the right side with power + 1. The "+ 1" gives left associativity: `a − b − c` = `(a − b) − c`.
5. Back to 2.

**Worked example: `a + b * c`.** `ParseExpr(0)`: operand `a`; `+` (50) → right side with 51: operand `b`; `*` (60 ≥ 51) → right side with 61: `c`; the end. Result: `(+ a (* b c))`. For `a * b + c`, the inner call with 61 sees `+` (50 < 61) and returns at once: `(+ (* a b) c)`.

**Limits.** Depth by `Nesting`; the length of a chain by a counter, since a long chain becomes a deep tree over which later functions recurse.

### `Parser::ParsePrefix`

<!--facts-->**Where** [parse_expression.cpp:226–436](../../../../../src/parser/parse_expression.cpp#L226) · **Called by** `Parser::ParseExpr` · **Calls** `DecimalParseExact`, `IEquals`, `IsTypedLiteral`, `Parser::Advance`, `Parser::AtSelect`, `Parser::Check`, `Parser::ErrorAt`, `Parser::Expect`, `Parser::Intern` and 13 more · **Runs in the tests** 189,773<!--/facts-->

What an expression can begin with: literal, parameter, `*`, sign, `NOT`, `EXISTS`, parenthesis (expression or query), `CASE`, name (column, `t.column`, `t.*`, function, `CAST`).

**Numbers.** Whole and within 64 bits → `BIGINT`. With a point → exact `DECIMAL`. With an exponent, or too many digits → `DOUBLE`. The last uses `strtod`, whose decimal sign depends on the program's locale (**R-12**).

### `Parser::ParseInfix`

<!--facts-->**Where** [parse_expression.cpp:438–529](../../../../../src/parser/parse_expression.cpp#L438) · **Called by** `Parser::ParseExpr` · **Calls** `BinaryOpFor`, `Parser::Advance`, `Parser::AtSelect`, `Parser::Check`, `Parser::ErrorAt`, `Parser::Expect`, `Parser::Intern`, `Parser::MakeNode`, `Parser::Match` and 2 more · **Runs in the tests** 14,483<!--/facts-->

What can follow an operand. `IS NULL` has no right side. `NOT` in this position means `NOT IN`, `NOT LIKE`, `NOT BETWEEN`.

**Confirmed defect (R-36).** The bounds of `BETWEEN` are read with power 21, so that the `AND` between them stops the loop. But comparisons (40) are stronger than 21 and are read as part of the bound:

| Written | Understood as | Right |
|---|---|---|
| `n BETWEEN 5 AND 15 = TRUE` | `n BETWEEN 5 AND (15 = TRUE)` | `(n BETWEEN 5 AND 15) = TRUE` |
| `n BETWEEN 5 AND 15 IS NOT NULL` | `n BETWEEN 5 AND (15 IS NOT NULL)` | `(…) IS NOT NULL` |

Both return no rows where there should be some. Power 41 for both bounds stops at `AND` as well as at comparisons.

### `Parser::ParseWindow`

<!--facts-->**Where** [parse_expression.cpp:184–224](../../../../../src/parser/parse_expression.cpp#L184) · **Called by** `Parser::ParsePrefix` · **Calls** `Arena::Make`, `Parser::Advance`, `Parser::Check`, `Parser::ErrorAt`, `Parser::Expect`, `Parser::Intern`, `Parser::Match`, `Parser::MatchWord`, `Parser::ParseExpr` and 3 more · **Runs in the tests** 69<!--/facts-->

`OVER (PARTITION BY … ORDER BY … ROWS …)`. Refuses frames that end before they begin, and `RANGE` with a number. The bounds are compared as enumeration values, so their order in the enumeration matters.

### `InfixPower`

<!--facts-->**Where** [parse_expression.cpp:27–30](../../../../../src/parser/parse_expression.cpp#L27)<!--/facts-->

Left and right power of an operator.

| Function | Defined | What it does |
|---|---|---|
| `InfixBindingPower` | [parse_expression.cpp:35–58](../../../../../src/parser/parse_expression.cpp#L35) | The table above; 0 = not an operator. |
| `BinaryOpFor` | [parse_expression.cpp:60–79](../../../../../src/parser/parse_expression.cpp#L60) | Token to operator. Its `default` is `+`: a missing entry would calculate wrongly instead of failing. |
| `IEquals` | [parse_expression.cpp:81–86](../../../../../src/parser/parse_expression.cpp#L81) | Compares with a word in lower case. |
| `IsTypedLiteral` | [parse_expression.cpp:89–92](../../../../../src/parser/parse_expression.cpp#L89) | `DATE '…'` or `TIMESTAMP '…'`. |
| `BinaryOpName`, `UnaryOpName` | [parse_expression.cpp:96–115](../../../../../src/parser/parse_expression.cpp#L96), [parse_expression.cpp:117–119](../../../../../src/parser/parse_expression.cpp#L117) | Names. |
| `Parser::ParseOrderBy` | [parse_expression.cpp:143–158](../../../../../src/parser/parse_expression.cpp#L143) | Sort keys. |
| `Parser::ParseFrameBound` | [parse_expression.cpp:160–182](../../../../../src/parser/parse_expression.cpp#L160) | `CURRENT ROW`, `UNBOUNDED PRECEDING`, `3 FOLLOWING`. |

## Tests

`tests/unit/parser/`. `BETWEEN` followed by a comparison is missing.
