# `src/common/value_cast.cpp`

Conversions between SQL types, dates and times, hash keys, and index bounds.

## Internal helpers

| Function | Defined | What it does |
|---|---|---|
| `OutOfRangeFor` | [value_cast.cpp:21–23](../../../../../src/common/value_cast.cpp#L21) | The error "x is out of range for T". |
| `FromInt64` | [value_cast.cpp:25–32](../../../../../src/common/value_cast.cpp#L25) | A BIGINT, or an INTEGER if it fits, or an error. |
| `TakeDigits` | [value_cast.cpp:35–46](../../../../../src/common/value_cast.cpp#L35) | Removes exactly n digits from the front of a text and gives their value. |
| `TakeChar` | [value_cast.cpp:47–51](../../../../../src/common/value_cast.cpp#L47) | Removes one expected character. |
| `TypeFloor` | [value_cast.cpp:70–72](../../../../../src/common/value_cast.cpp#L70) | The smallest value of an integer type as a double. Exact, being a power of two. |
| `TypeCeiling` | [value_cast.cpp:73–75](../../../../../src/common/value_cast.cpp#L73) | One more than the largest. The largest itself, 2⁶³ − 1, cannot be written as a double, but 2⁶³ can, so comparisons use `<` against it. |
| `MakeIntegral` | [value_cast.cpp:77–80](../../../../../src/common/value_cast.cpp#L77) | An INTEGER or BIGINT value from a number known to fit. |

### `TakeDate`

<!--facts-->**Where** [value_cast.cpp:53–66](../../../../../src/common/value_cast.cpp#L53) · **Called by** `ParseDate`, `ParseTimestamp` · **Calls** `TakeChar`, `TakeDigits` · **Runs in the tests** 4,065<!--/facts-->

Removes `YYYY-MM-DD` from the front of a text and gives the days since 1970-01-01. The shape is checked digit by digit, and `std::chrono::year_month_day::ok()` rejects 30 February, leap years included. Years have exactly four digits, so 0000 to 9999.

### `ToDecimal`

<!--facts-->**Where** [value_cast.cpp:82–93](../../../../../src/common/value_cast.cpp#L82) · **Called by** `CastValue`, `ConvertBound` · **Calls** `DecimalFromDouble`, `DecimalFromInteger`, `DecimalParse`, `Value::AsDouble`, `Value::GetBigInt`, `Value::ToString`, `Value::type` · **Runs in the tests** 3,274<!--/facts-->

Any number as a DECIMAL. A FLOAT goes through its own shortest text: widened to a double, 0.1f is 0.10000000149011612.

### `ConvertBound`

<!--facts-->**Where** [value_cast.cpp:95–188](../../../../../src/common/value_cast.cpp#L95) · **Called by** `LowerIndexBound`, `UpperIndexBound` · **Calls** `CastValue`, `ConvertBound::operator()`, `DecimalCompare`, `DecimalFit`, `DecimalFromDouble`, `DecimalRescale`, `DecimalScale`, `IsFloating`, `IsIntegral` and 13 more · **Runs in the tests** 126<!--/facts-->

Turns `column < value` into a bound on stored values. `lower` says which end it is.

**The rule.** The new bound must let through every stored value that the original condition accepts. It may let through too many, because the scan's filter runs again above it. It must never let through too few.

**Flow**

1. NULL: nothing matches.
2. DECIMAL column: rescale to the column's scale, rounding *into* the range (up for a lower bound, down for an upper). If rounding changed the number, the new bound is inclusive. `price < 1.005` on two decimals becomes `price <= 1.00`.
3. Integer column with a DECIMAL or floating value: the same with `ceil` and `floor`.
4. If the result is beyond the type's range, `beyond` answers "everything" or "nothing", depending on which end this is.
5. Floating column: convert, and make the bound inclusive if precision was lost.
6. Otherwise, dates and strings: `CastValue`. A TIMESTAMP bound on a DATE column is made inclusive, because the day is cut down.

**Worked example.** `id > 2.5` on INTEGER: a lower bound, not inclusive. `ceil(2.5)` = 3, which differs from 2.5, so inclusive: `id >= 3`. For `id > 2.0`, `ceil` = 2 = the number, so it stays exclusive: `id > 2`.

**Tests:** `sql_correctness_test` runs the same conditions with and without an index; `compare_queries.py` does so with random numbers.

## Public functions

### `ParseDate`

<!--facts-->**Where** [value_cast.cpp:192–195](../../../../../src/common/value_cast.cpp#L192) · **Called by** `Binder::ConvertLiteral`, `CastValue` · **Calls** `TakeDate` · **Runs in the tests** 4,052<!--/facts-->

A whole text as a date, or nothing. Trailing characters make it invalid.

### `ParseTimestamp`

<!--facts-->**Where** [value_cast.cpp:197–226](../../../../../src/common/value_cast.cpp#L197) · **Called by** `Binder::ConvertLiteral`, `CastValue` · **Calls** `TakeChar`, `TakeDate`, `TakeDigits` · **Runs in the tests** 13<!--/facts-->

`YYYY-MM-DD`, then optionally a space or `T`, `HH:MM`, seconds, and one to six decimals. No time zones and no leap seconds (`:60` is refused). Microseconds since the epoch.

### `FormatDate`

<!--facts-->**Where** [value_cast.cpp:228–234](../../../../../src/common/value_cast.cpp#L228) · **Called by** `FormatTimestamp`, `Value::ToString` · **Runs in the tests** 16<!--/facts-->

Days to `YYYY-MM-DD`. A DATE is a 32-bit number of days, and `std::chrono::year` covers only ±32,767, so a value far outside prints wrongly; arithmetic on dates that could produce one is not offered.

### `FormatTimestamp`

<!--facts-->**Where** [value_cast.cpp:236–253](../../../../../src/common/value_cast.cpp#L236) · **Called by** `AppendHashKey`, `Value::ToString` · **Calls** `FormatDate` · **Runs in the tests** 3<!--/facts-->

Microseconds to text, with a fraction only if there is one. C++ division rounds towards zero, so times before 1970 need a correction: −1 µs is 23:59:59.999999 of the day before, not 00:00:00 of the day itself.

### `ParseValue`

<!--facts-->**Where** [value_cast.cpp:255–301](../../../../../src/common/value_cast.cpp#L255) · **Called by** `Binder::BindInsert`, `Cast`, `CopyTable`, `RowWriter::CarryOut` · **Calls** `CastValue`, `DecimalFit`, `DecimalParse`, `DecimalScale`, `IsFloating`, `IsNumeric`, `ParseValue::operator()`, `Status::InvalidArgument`, `Status::OutOfRange` and 6 more · **Runs in the tests** 53<!--/facts-->

Text to a value of a given type, for `CAST` from strings and for defaults kept in the catalog.

1. Trim blanks.
2. BOOLEAN: `true`, `t`, `1`, `false`, `f`, `0`, in any case.
3. Numbers: allow a leading `+`. A DECIMAL is parsed exactly. An integer type tries `from_chars` first, which keeps all 64 bits; if there is a point or exponent, or it does not fit, it falls back to `strtod` and rounds.
4. `strtod` accepts hexadecimal and `nan`, which SQL does not, so other characters are refused first. It also reads the decimal point from the C locale. A program that calls `setlocale` with a comma locale would break this; see finding R-12 in [chapter 20](../../../20_weaknesses_and_future_improvements.md).
5. Everything else: `CastValue` from a string.

**Lifetime:** a string result borrows from `text`.

### `ValueText`

<!--facts-->**Where** [value_cast.cpp:303–306](../../../../../src/common/value_cast.cpp#L303) · **Called by** `Cast`, `DefaultText` · **Calls** `IsVariableLength`, `Value::AsString`, `Value::IsNull`, `Value::ToString`, `Value::type` · **Runs in the tests** 23<!--/facts-->

The inverse: text that `ParseValue` reads back as the same value. For a BLOB it is the bytes, unlike `ToString`.

### `IsAssignable`

<!--facts-->**Where** [value_cast.cpp:308–316](../../../../../src/common/value_cast.cpp#L308) · **Called by** `Binder::BindDefault`, `Binder::BindInsert`, `Binder::BindUpdate`, `IsCastable` · **Calls** `IsNumeric`, `IsVariableLength` · **Runs in the tests** 136,190<!--/facts-->

Whether a value of one type may be stored in a column of another: same type, number to number, string to string, date or timestamp, and between those two. Strings are *not* accepted for numbers: `INSERT INTO t VALUES ('5')` into an INTEGER column is an error, while `CAST('5' AS INTEGER)` works.

### `CastValue`

<!--facts-->**Where** [value_cast.cpp:318–384](../../../../../src/common/value_cast.cpp#L318) · **Called by** `AggregateState::Add`, `Binder::ConvertLiteral`, `Cast`, `CoerceRow`, `ConvertBound`, `DatePart`, `DecimalArithmetic`, `DefaultText`, `EqualityIndexKey` and 6 more · **Calls** `DecimalFit`, `DecimalRescale`, `DecimalScale`, `FromInt64`, `IsFloating`, `IsNumeric`, `IsVariableLength`, `MakeIntegral`, `OutOfRangeFor` and 24 more · **Runs in the tests** 569,663<!--/facts-->

Converts one value, or says why not.

**Flow**

1. NULL becomes a NULL of the target type.
2. To DECIMAL: exact, then `DecimalFit` to the declared precision and scale.
3. Same type: unchanged.
4. From a string: retag for other string types, parse for DATE and TIMESTAMP. Numbers are not parsed here; that is `ParseValue`.
5. Number to number. To floating: the nearest value, and an error if a FLOAT overflows to infinity. From floating: round half away from zero, then check the range with a condition written so that NaN fails it. From DECIMAL: round and check. Between integers: check.
6. DATE to TIMESTAMP: midnight. The other way: the day, rounding down for times before 1970.
7. Anything else: `kTypeMismatch`.

**Errors:** `kOutOfRange` and `kInvalidArgument` are user errors. **Allocation:** none on success. **Lifetime:** a string result borrows.

**What it does not do:** check `VARCHAR(n)`. The executor does, when storing.

### `AppendHashKey`

<!--facts-->**Where** [value_cast.cpp:386–408](../../../../../src/common/value_cast.cpp#L386) · **Called by** `AggregateExecutor::Init`, `DistinctExecutor::Next`, `ExpressionEvaluator::Evaluate`, `HashJoinExecutor::MakeKey`, `KeySet::TextOf`, `SetOpExecutor::KeyOf`, `SubqueryRunner::Get`, `SubqueryRunner::Run`, `WindowExecutor::Arrange` · **Calls** `DecimalHashText`, `DoubleHashText`, `FormatTimestamp`, `IsFloating`, `IsVariableLength`, `Value::AsInteger`, `Value::AsString`, `Value::GetDouble`, `Value::IsNull` and 2 more · **Runs in the tests** 8,629<!--/facts-->

Appends bytes that are equal exactly when SQL calls two values equal. Used for `GROUP BY`, `DISTINCT`, hash joins and set operations.

- NULL is `\x01`; any value starts with `\x02`. So NULLs group together, as `GROUP BY` wants. A join must exclude them itself.
- Each text has its length in front, so that ('a', 'bc') and ('ab', 'c') differ.
- Numbers use the texts of `decimal.cpp`, so 1, 1.0 and 1.00 are one key. A DATE uses the text of its midnight, to match an equal TIMESTAMP.

**Cost:** builds a string per value, usually several allocations. This is the main cost of hashing in Slate, and it is simple to get right, which is the point.

### `LowerIndexBound`

<!--facts-->**Where** [value_cast.cpp:410–413](../../../../../src/common/value_cast.cpp#L410) · **Called by** `IndexScanExecutor::Init` · **Calls** `ConvertBound` · **Runs in the tests** 72<!--/facts-->

`ConvertBound` for a lower end.

### `UpperIndexBound`

<!--facts-->**Where** [value_cast.cpp:414–417](../../../../../src/common/value_cast.cpp#L414) · **Called by** `IndexScanExecutor::Init` · **Calls** `ConvertBound` · **Runs in the tests** 54<!--/facts-->

`ConvertBound` for an upper end.

### `EqualityIndexKey`

<!--facts-->**Where** [value_cast.cpp:419–437](../../../../../src/common/value_cast.cpp#L419) · **Called by** `IndexScanExecutor::Init` · **Calls** `CastValue`, `Status::code`, `Value::AsFloat`, `Value::Compare`, `Value::Double`, `Value::IsNull`, `Value::type` · **Runs in the tests** 7,304<!--/facts-->

The key to look up for `column = value`, or nothing if no stored value can be equal.

1. NULL: nothing.
2. Same type, except DECIMAL, whose scale may differ: the value itself.
3. A FLOAT for a DECIMAL column is first widened, to match how `Compare` treats it.
4. Cast. Out of range means that nothing can match, not an error: `WHERE id = 99999999999` on INTEGER is simply false.
5. If the cast changed the number, as 1.5 to 2 does, nothing can match either.

## Tests

`sql_correctness_test` (numbers, dates, casts, bounds), `key_codec_test`, and the comparison scripts. About 80% of the lines run; the rest are mostly error paths and rarely used type pairs.
