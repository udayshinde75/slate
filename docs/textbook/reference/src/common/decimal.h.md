# `src/common/decimal.h`

**Why it exists.** Binary floating point cannot represent 0.1, so sums of money come out wrong by a hair. DECIMAL stores a whole number and how many of its digits come after the point: 19.99 is (1999, 2). Up to 38 digits, because 10³⁸ is the largest power of ten below 2¹²⁷, the limit of a signed 128-bit integer. **Used by** `value.cpp`, `value_cast.cpp`, the evaluator, the aggregates, the scalar functions, the key codec and the parser. The arithmetic is in [`decimal.cpp`](decimal.cpp.md).

**Decision: every value carries its own scale.** *Verified* in the header comment. 1.5 × 2.25 is then 3.375 without anyone declaring it, and a column's `DECIMAL(p, s)` is applied when a value is stored. The alternative, used by many engines, is to compute a result type for every expression from the types of its operands. That is better for columnar execution, where one scale serves a whole column, and more complicated for a row engine.

### `DecimalRounding`

<!--facts-->**Where** [decimal.h:31](../../../../../src/common/decimal.h#L31)<!--/facts-->

`kNearest` (half away from zero), `kDown` (towards −∞) and `kUp` (towards +∞). The last two exist for index bounds, `FLOOR` and `CEIL`.

### `DecimalLength`

<!--facts-->**Where** [decimal.h:25–27](../../../../../src/common/decimal.h#L25) · **Called by** `Parser::ParseTypeName` · **Runs in the tests** 23<!--/facts-->

Packs (p, s) into one number: `p * 100 + s`. A column has only one length field in the catalog, so `DECIMAL(10, 2)` is stored as 1002. Zero means that nothing was declared.

### `DecimalScale`

<!--facts-->**Where** [decimal.h:28](../../../../../src/common/decimal.h#L28) · **Called by** `CastValue`, `ConvertBound`, `DecimalFit`, `DecodeKey`, `ParseValue`, `Schema::Create`, `TupleRef::GetValue`, `TypeText` · **Runs in the tests** 327,841<!--/facts-->

The `s` of a packed length: `length % 100`.

### `DecimalPrecision`

<!--facts-->**Where** [decimal.h:29](../../../../../src/common/decimal.h#L29) · **Called by** `DecimalFit`, `Schema::Create`, `TypeText` · **Runs in the tests** 2,812<!--/facts-->

The `p` of a packed length: `length / 100`.
