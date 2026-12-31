# `src/common/value.cpp`

Out-of-line members of [`Value`](../../include/slate/value.h.md): checked reads, comparison, printing.

### `TypeName`

<!--facts-->**Where** [value.cpp:38–54](../../../../../src/common/value.cpp#L38) · **Called by** `Binder::BindCheck`, `Binder::BindDefault`, `Binder::BindExpr`, `Binder::BindForeignKey`, `Binder::BindFrom`, `Binder::BindInsert`, `Binder::BindPlainSelect`, `Binder::BindScalarFunction`, `Binder::BindSetOperation` and 13 more · **Runs in the tests** 84<!--/facts-->

The SQL name of a type. A `switch` without `default`, so a new type is a compiler warning here.

### `TypeText`

<!--facts-->**Where** [value.cpp:56–62](../../../../../src/common/value.cpp#L56) · **Called by** `DecimalFit`, `PrintBound`, `PrintExpr`, `RunDotCommand`, `Schema::ToString`, `ToSExpression` · **Calls** `DecimalPrecision`, `DecimalScale`, `TypeName` · **Runs in the tests** 24<!--/facts-->

The type with what was declared: `VARCHAR(20)`, `DECIMAL(10,2)`. A length of 0 leaves the brackets out.

### `FormatFloating`

<!--facts-->**Where** [value.cpp:19–23](../../../../../src/common/value.cpp#L19) · **Called by** `Value::ToString` · **Runs in the tests** 38<!--/facts-->

The shortest text that reads back as the same number, by `std::to_chars`. The comment gives the reason: `std::to_string` prints six decimals and turns 0.0000001 into 0.000000.

### `CompareIntegerToDouble`

<!--facts-->**Where** [value.cpp:27–34](../../../../../src/common/value.cpp#L27) · **Called by** `Value::Compare` · **Runs in the tests** 45,009<!--/facts-->

Orders a 64-bit integer against a double without converting the integer, which would round it above 2⁵³. For example, 9007199254740993 and 9007199254740992.0 look equal after conversion.

1. If the double is outside the range of an `int64_t`, that decides it.
2. Compare the integer with the double's whole part, which is exact.
3. If they are equal, the double's fraction decides.

NaN is excluded by the caller.

### `Value::ParseDecimal`

<!--facts-->**Where** [value.cpp:64](../../../../../src/common/value.cpp#L64) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `DecimalParse` · **Runs in the tests** 1<!--/facts-->

Forwards to `DecimalParse`. A member so that users of the public API need no internal header.

### `Value::GetBigInt`

<!--facts-->**Where** [value.cpp:66–77](../../../../../src/common/value.cpp#L66) · **Called by** `AggregateState::Add`, `Binder::ConstantInteger`, `Cast`, `CastValue`, `ConvertBound`, `DateArithmetic`, `EvaluateFunction`, `IntegerArithmetic`, `Round` and 5 more · **Calls** `Status::InvalidArgument`, `Status::TypeMismatch`, `TypeName` · **Runs in the tests** 11,019,597<!--/facts-->

A checked read of anything stored as an integer: BOOLEAN, INTEGER, BIGINT, DATE and TIMESTAMP. NULL is `kInvalidArgument`, other types `kTypeMismatch`.

### `Value::GetDouble`

<!--facts-->**Where** [value.cpp:79–94](../../../../../src/common/value.cpp#L79) · **Called by** `AggregateState::Add`, `AppendHashKey`, `CastValue`, `ConvertBound`, `EvaluateFunction`, `Round`, `Value::Compare` · **Calls** `DecimalToDouble`, `Status::InvalidArgument`, `Status::TypeMismatch`, `TypeName`, `Value::GetBigInt` · **Runs in the tests** 939,757<!--/facts-->

A checked read of any number as a double, rounding large integers and decimals. Calls `GetBigInt` for the rest and rewrites its error.

### `Value::GetString`

<!--facts-->**Where** [value.cpp:96–100](../../../../../src/common/value.cpp#L96) · **Called by** `Tuple::Build` · **Calls** `IsVariableLength`, `Status::InvalidArgument`, `Status::TypeMismatch`, `TypeName` · **Runs in the tests** 219,250<!--/facts-->

A checked read of a string. The view borrows from wherever the value does.

### `Value::Compare`

<!--facts-->**Where** [value.cpp:102–162](../../../../../src/common/value.cpp#L102) · **Called by** `ConvertBound`, `EqualityIndexKey`, `ExpressionEvaluator::CompareValues` · **Calls** `CastValue`, `CompareIntegerToDouble`, `DecimalCompare`, `DecimalCompareDouble`, `DecimalFromInteger`, `IsFloating`, `IsVariableLength`, `Value::GetBigInt`, `Value::GetDouble` · **Runs in the tests** 6,232,604<!--/facts-->

SQL comparison. Returns nothing for UNKNOWN; otherwise −1, 0 or 1.

**Flow**

1. If either side is NULL: UNKNOWN. The comment calls this "the source of most wrong-answer bugs in hobby engines", which is why it lives in one place.
2. Two strings: byte order. In UTF-8 that is also code point order. There are no collations.
3. A DECIMAL on either side: put it on the left, then compare with another DECIMAL, a double, or an integer turned into a DECIMAL. All exact.
4. A floating type on either side: compare as doubles, except that a BIGINT goes through `CompareIntegerToDouble`. NaN gives UNKNOWN.
5. A DATE and a TIMESTAMP: the DATE becomes midnight of that day.
6. Otherwise both are integers of some kind.

**Why the order of the cases matters.** Indexes, hashing and comparison must agree about equality across types, or an index scan and a table scan would give different answers. `sql_correctness_test` has tests for exactly that.

**Complexity:** O(1) except for strings, O(shorter length), and DECIMAL against double, which formats text. **Edge cases:** a BOOLEAN compares as 0 or 1 with integers here; whether SQL may write that is the binder's decision.

### `Value::Identical`

<!--facts-->**Where** [value.cpp:164–180](../../../../../src/common/value.cpp#L164) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `IsVariableLength`, `Value::AsDecimal` · **Runs in the tests** 7<!--/facts-->

Bitwise equality of type, NULL flag and contents, with floats compared by `memcmp`. So −0.0 and 0.0 differ, and a NaN equals itself. Not SQL equality; the header warns about that.

### `Value::ToString`

<!--facts-->**Where** [value.cpp:182–199](../../../../../src/common/value.cpp#L182) · **Called by** `AppendHashKey`, `ApplyToIndexes`, `OutOfRangeFor`, `PrintBound`, `PrintExpr`, `PrintResult`, `QueryResult::ToString`, `RowWriter::Violation`, `RunDotCommand` and 3 more · **Calls** `DecimalToString`, `FormatDate`, `FormatFloating`, `FormatTimestamp` · **Runs in the tests** 1,099,656<!--/facts-->

Text for people. NULL prints as `NULL`, and a BLOB only as its length, so the text is not a key: `AppendHashKey` in `value_cast.cpp` exists for that.
