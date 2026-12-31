# `src/common/decimal.cpp`

Exact arithmetic on numbers of up to 38 digits. The results are compared with Python's `decimal` by `scripts/checks/compare_decimals.py`.

**The common difficulty** is that intermediate results are larger than the answers. Two 38-digit numbers multiply to 76 digits, about 253 bits, and no built-in type is that wide. So the file has its own 256-bit unsigned integer, does the work there, and rounds back to 38 digits at the end. Signs are handled apart: everything internal works on magnitudes.

All functions are pure and safe from any thread. Those that build strings allocate; the arithmetic does not, except for error messages.

## Types

### `Wide`

<!--facts-->**Where** [decimal.cpp:37–40](../../../../../src/common/decimal.cpp#L37)<!--/facts-->

A 256-bit unsigned integer in two 128-bit halves.

### `Written`

<!--facts-->**Where** [decimal.cpp:140–144](../../../../../src/common/decimal.cpp#L140)<!--/facts-->

A number as text spells it: sign, digits without leading zeros, and a power of ten. `1.50e3` is digits `150`, exponent 1. Zero has no digits. It is the meeting point between text, doubles and decimals.

## Internal helpers

| Function | Defined | What it does |
|---|---|---|
| `MakePowers` | [decimal.cpp:17–22](../../../../../src/common/decimal.cpp#L17) | 10⁰ to 10³⁸, at compile time. |
| `Power` | [decimal.cpp:24](../../../../../src/common/decimal.cpp#L24) | One of them. No bounds check beyond the array's own. |
| `Magnitude` | [decimal.cpp:27–29](../../../../../src/common/decimal.cpp#L27) | Absolute value as unsigned. Works for the most negative number, because the subtraction is done unsigned. |
| `Make` | [decimal.cpp:30–33](../../../../../src/common/decimal.cpp#L30) | A DECIMAL from sign, magnitude and scale. |
| `Zero` | [decimal.cpp:34](../../../../../src/common/decimal.cpp#L34) | A zero of a given scale. |
| `Compare` | [decimal.cpp:52–55](../../../../../src/common/decimal.cpp#L52) | Orders two `Wide`s: high half first. |
| `Add` | [decimal.cpp:56–60](../../../../../src/common/decimal.cpp#L56) | 256-bit addition; a carry happened if the low half came out smaller than an operand. |
| `Subtract` | [decimal.cpp:61–63](../../../../../src/common/decimal.cpp#L61) | 256-bit subtraction, for a ≥ b. |
| `TooLarge` | [decimal.cpp:94–96](../../../../../src/common/decimal.cpp#L94) | The error for more than 38 digits. |
| `Digits` | [decimal.cpp:129–136](../../../../../src/common/decimal.cpp#L129) | Decimal digits of a 128-bit number. Inserts at the front of a string, so quadratic, but in at most 39 digits. |

### `Multiply`

<!--facts-->**Where** [decimal.cpp:41–51](../../../../../src/common/decimal.cpp#L41) · **Called by** `AddSigned`, `DecimalCompare`, `DecimalCompareDouble`, `DecimalDivide`, `DecimalModulo`, `DecimalMultiply`, `DecimalRescale` · **Runs in the tests** 350,832<!--/facts-->

128 × 128 → 256 bits by long multiplication with 64-bit "digits". With a = a₁·2⁶⁴ + a₀ and b likewise:

a·b = a₁b₁·2¹²⁸ + (a₁b₀ + a₀b₁)·2⁶⁴ + a₀b₀

Each partial product fits 128 bits. The middle sums cannot overflow, because (2⁶⁴ − 1)² + 2(2⁶⁴ − 1) = 2¹²⁸ − 1 exactly. That is why the code adds the carries one at a time and not all the products at once.

### `Divide`

<!--facts-->**Where** [decimal.cpp:65–82](../../../../../src/common/decimal.cpp#L65) · **Called by** `CountDigits`, `DecimalDivide`, `DecimalModulo`, `Fit` · **Runs in the tests** 12<!--/facts-->

256 ÷ 128 bits. If the high half is zero, the built-in division does it. Otherwise it is binary long division: 256 steps of shift, compare, subtract.

**Precondition:** the divisor is below 2¹²⁷, so that shifting the remainder left never loses a bit. Every divisor here is below 10³⁸. **Cost:** constant, a few hundred nanoseconds on the slow path. Knuth's algorithm D with 64-bit digits would take 4 steps and not 256; worthwhile only if a workload divides many very long decimals.

### `CountDigits`

<!--facts-->**Where** [decimal.cpp:84–87](../../../../../src/common/decimal.cpp#L84), [decimal.cpp:88–92](../../../../../src/common/decimal.cpp#L88) · **Called by** `DecimalCompareDouble`, `DecimalDivide`, `Fit` · **Calls** `Divide` · **Runs in the tests** 305,806, 3<!--/facts-->

How many decimal digits a number has: for 128 bits, a binary search in the powers; for `Wide`, a division by 10³⁸ first. Zero has none.

### `Fit`

<!--facts-->**Where** [decimal.cpp:99–116](../../../../../src/common/decimal.cpp#L99) · **Called by** `AddSigned`, `DecimalMultiply` · **Calls** `CountDigits`, `Divide`, `Make`, `Power`, `TooLarge` · **Runs in the tests** 951<!--/facts-->

Turns a wide result into a DECIMAL.

1. If it has at most 38 digits and the scale is at most 38, it is exact. Done.
2. Otherwise `drop` is how many digits must go. If that is more than there are after the point, digits before the point would be lost: an error.
3. Divide by 10^drop and round half away from zero. `rest >= Power(drop) - rest` tests "at least half" without doubling, which might overflow.
4. Rounding 99…9.5 up gives 10³⁸, one digit too many. Drop one more zero, or fail if the scale is already 0.

### `AddSigned`

<!--facts-->**Where** [decimal.cpp:118–127](../../../../../src/common/decimal.cpp#L118) · **Called by** `DecimalAdd`, `DecimalSubtract` · **Calls** `Add`, `Compare`, `Fit`, `Magnitude`, `Multiply`, `Power`, `Subtract`, `Value::AsDecimal`, `Value::scale` · **Runs in the tests** 942<!--/facts-->

Addition and subtraction of numbers with any signs and scales. Scale both up to the larger scale in 256 bits, then add if the signs agree, or subtract the smaller from the larger and take its sign.

### `Read`

<!--facts-->**Where** [decimal.cpp:145–177](../../../../../src/common/decimal.cpp#L145) · **Called by** `DecimalParse`, `DecimalParseExact`, `WriteDouble` · **Calls** `Stack::Close`, `Stack::Open` · **Runs in the tests** 609,929<!--/facts-->

Parses `[+-]digits[.digits][e[+-]digits]` into a `Written`. Leading zeros are dropped but still move the exponent. The exponent is capped at a million, so `1e999999999999` cannot overflow an `int`. Returns nothing if any character is left over or if there is no digit.

### `FromWritten`

<!--facts-->**Where** [decimal.cpp:179–204](../../../../../src/common/decimal.cpp#L179) · **Called by** `DecimalFromDouble`, `DecimalParse`, `DecimalParseExact` · **Calls** `Make`, `Power`, `TooLarge`, `Zero` · **Runs in the tests** 5,704<!--/facts-->

A `Written` to a DECIMAL with at most `max_scale` digits after the point, reporting whether anything but zeros was dropped.

1. Refuse if there are more than 38 digits before the point.
2. Choose the scale: what was written, within `max_scale`, and small enough that all digits fit 38.
3. `keep` is how many of the written digits survive. Convert them; append zeros if more are needed.
4. Round on the first dropped digit. `keep` can be negative, when the number is far smaller than the last place kept; then it is simply zero.

### `WriteDouble`

<!--facts-->**Where** [decimal.cpp:208–217](../../../../../src/common/decimal.cpp#L208) · **Called by** `DecimalCompareDouble`, `DecimalFromDouble`, `DoubleHashText` · **Calls** `Read` · **Runs in the tests** 604,230<!--/facts-->

The shortest decimal text that means this double, by `std::to_chars` in scientific form. Whole numbers below 2⁶³ are written out in full instead, so that a DOUBLE and a BIGINT that compare equal also give the same digits. Two exits in one function, and the comment says why. The precondition is a finite number.

### `HashText`

<!--facts-->**Where** [decimal.cpp:219–233](../../../../../src/common/decimal.cpp#L219) · **Called by** `DecimalHashText`, `DoubleHashText` · **Runs in the tests** 1,248<!--/facts-->

The same text for equal numbers, whatever their scale or type: strip trailing zeros into the exponent, then write small whole numbers plainly. 1.50 and 1.5 both become `15e-1`; 100 and 1e2 both `100`.

## Public functions

### `DecimalAdd`

<!--facts-->**Where** [decimal.cpp:237–243](../../../../../src/common/decimal.cpp#L237) · **Called by** `AggregateState::Add`, `AggregateState::Merge`, `DecimalArithmetic` · **Calls** `AddSigned`, `Magnitude`, `Value::AsDecimal`, `Value::Decimal`, `Value::scale` · **Runs in the tests** 973<!--/facts-->

Fast path: with equal scales, add the 128-bit integers directly, which cannot overflow, since each is below 10³⁸ and the sum below 2¹²⁷. If the sum still fits, done. Otherwise `AddSigned`.

### `DecimalSubtract`

<!--facts-->**Where** [decimal.cpp:245](../../../../../src/common/decimal.cpp#L245) · **Called by** `DecimalArithmetic` · **Calls** `AddSigned` · **Runs in the tests** 4<!--/facts-->

`AddSigned` with the second sign flipped. It has no fast path, for no visible reason; subtraction is as common as addition.

### `DecimalMultiply`

<!--facts-->**Where** [decimal.cpp:247–250](../../../../../src/common/decimal.cpp#L247) · **Called by** `DecimalArithmetic` · **Calls** `Fit`, `Magnitude`, `Multiply`, `Value::AsDecimal`, `Value::scale` · **Runs in the tests** 9<!--/facts-->

Multiply the magnitudes, add the scales, let `Fit` round. 1.5 × 2.25 = 15 × 225 with scale 1 + 2 = 3.375.

### `DecimalDivide`

<!--facts-->**Where** [decimal.cpp:252–297](../../../../../src/common/decimal.cpp#L252) · **Called by** `AggregateState::Finish`, `DecimalArithmetic` · **Calls** `Add`, `CountDigits`, `Divide`, `Magnitude`, `Make`, `Multiply`, `Power`, `TooLarge`, `Value::AsDecimal` and 3 more · **Runs in the tests** 7<!--/facts-->

The hard one, because most quotients never end.

1. Division by zero is an error with its own code. Zero divided by anything is zero.
2. `whole` estimates the digits before the point, to within one.
3. The result gets at least 17 significant digits, at least the larger scale of the operands, and at most 38 digits in all.
4. Shift the dividend by a power of ten, so that whole-number division gives a quotient of the wanted scale. A shift beyond 38 needs two multiplications. A negative shift is applied to the divisor.
5. Divide and round half away from zero.
6. If the quotient has too many digits, because the estimate was one short, try again with one digit fewer.
7. Remove trailing zeros down to the operands' scale: 10.00 / 4 is 2.50 and not 2.5000000000000000.

**Example.** 1 / 3: `whole` = 1 − 1 + 1 = 1, scale = max(0, 17 − 1 + 1) = 17, dividend 10¹⁷, quotient 33333333333333333, result 0.33333333333333333.

**Why 17?** It is the number of digits that identifies a double, so DECIMAL division is never less precise than DOUBLE division. *Inferred:* the constant is named but not explained.

### `DecimalModulo`

<!--facts-->**Where** [decimal.cpp:299–308](../../../../../src/common/decimal.cpp#L299) · **Called by** `DecimalArithmetic` · **Calls** `Divide`, `Magnitude`, `Make`, `Multiply`, `Power`, `Value::AsDecimal`, `Value::scale` · **Runs in the tests** 3<!--/facts-->

The remainder, with the sign of the dividend, as `%` in C++ and `MOD` in SQL. Scales both up to the same scale. If the scaled divisor does not fit 38 digits, the dividend must be the smaller of the two and is its own remainder.

### `DecimalNegate`

<!--facts-->**Where** [decimal.cpp:310–312](../../../../../src/common/decimal.cpp#L310) · **Called by** `EvaluateFunction`, `ExpressionEvaluator::Evaluate` · **Calls** `Value::AsDecimal`, `Value::Decimal`, `Value::scale` · **Runs in the tests** 65,426<!--/facts-->

Flips the sign. Cannot overflow, since the magnitude is below 10³⁸.

### `DecimalCompare`

<!--facts-->**Where** [decimal.cpp:314–322](../../../../../src/common/decimal.cpp#L314) · **Called by** `ConvertBound`, `Value::Compare` · **Calls** `Compare`, `Magnitude`, `Multiply`, `Power`, `Value::AsDecimal`, `Value::scale` · **Runs in the tests** 190,375<!--/facts-->

−1, 0 or 1. Equal scales or different signs are settled by comparing the integers; otherwise both are scaled up in 256 bits. No rounding is involved, so the order is exact.

### `DecimalRescale`

<!--facts-->**Where** [decimal.cpp:324–341](../../../../../src/common/decimal.cpp#L324) · **Called by** `CastValue`, `ConvertBound`, `DecimalFit`, `EvaluateFunction`, `RoundDecimal` · **Calls** `Magnitude`, `Make`, `Multiply`, `Power`, `TooLarge`, `Value::AsDecimal`, `Value::scale` · **Runs in the tests** 2,699<!--/facts-->

The same number with exactly `scale` digits after the point. Adding digits may not fit, which is an error. Removing digits rounds in the asked-for way. The last line's comment, "it lost a digit, so one more fits", is why no check is needed there.

### `DecimalFit`

<!--facts-->**Where** [decimal.cpp:343–352](../../../../../src/common/decimal.cpp#L343) · **Called by** `CastValue`, `ConvertBound`, `EncodeKey`, `ParseValue`, `Tuple::Build` · **Calls** `DecimalPrecision`, `DecimalRescale`, `DecimalScale`, `DecimalToString`, `Magnitude`, `Power`, `Status::OutOfRange`, `TypeText`, `Value::AsDecimal` · **Runs in the tests** 4,568<!--/facts-->

What a column does to a value: round to its scale, then refuse if its precision cannot hold the result. A declared length of 0 changes nothing.

### `DecimalFromInteger`

<!--facts-->**Where** [decimal.cpp:354](../../../../../src/common/decimal.cpp#L354) · **Called by** `AggregateState::Finish`, `ToDecimal`, `Value::Compare` · **Calls** `Value::Decimal` · **Runs in the tests** 149,241<!--/facts-->

A BIGINT as a DECIMAL of scale 0. Always fits.

### `DecimalFromDouble`

<!--facts-->**Where** [decimal.cpp:356–360](../../../../../src/common/decimal.cpp#L356) · **Called by** `ConvertBound`, `ToDecimal` · **Calls** `FromWritten`, `Status::OutOfRange`, `WriteDouble` · **Runs in the tests** 6<!--/facts-->

The number the double is *written* as: 0.1 gives 0.1 and not 0.1000000000000000055. That is what people mean, and it makes DECIMAL and DOUBLE compare in one consistent order. Refuses infinities and NaN.

### `DecimalToDouble`

<!--facts-->**Where** [decimal.cpp:362–372](../../../../../src/common/decimal.cpp#L362) · **Called by** `AsDouble`, `Value::GetDouble` · **Calls** `DecimalToString`, `Magnitude`, `Power`, `Value::AsDecimal`, `Value::scale` · **Runs in the tests** 4,622<!--/facts-->

The nearest double. If both the number (below 2⁵³) and the power of ten (up to 10²²) are exact as doubles, one division rounds once and is correct. Otherwise the text goes through `strtod`, which rounds correctly but allocates.

### `DecimalCompareDouble`

<!--facts-->**Where** [decimal.cpp:374–397](../../../../../src/common/decimal.cpp#L374) · **Called by** `Value::Compare` · **Calls** `Compare`, `CountDigits`, `Magnitude`, `Multiply`, `Power`, `Value::AsDecimal`, `Value::scale`, `WriteDouble` · **Runs in the tests** 603,603<!--/facts-->

Compares with the text form of the double, without rounding.

1. Infinities and signs first.
2. Then the number of digits before the point, which decides most cases.
3. Otherwise line the digits up and compare in 256 bits.

It is `noexcept` but builds strings, so running out of memory inside it ends the process.

### `DecimalParse`

<!--facts-->**Where** [decimal.cpp:399–406](../../../../../src/common/decimal.cpp#L399) · **Called by** `ParseValue`, `ToDecimal`, `Value::ParseDecimal` · **Calls** `FromWritten`, `Read`, `Status::InvalidArgument` · **Runs in the tests** 7<!--/facts-->

Text to DECIMAL, rounded to `max_scale`. An error for malformed text or too many digits.

### `DecimalParseExact`

<!--facts-->**Where** [decimal.cpp:408–415](../../../../../src/common/decimal.cpp#L408) · **Called by** `Parser::ParsePrefix` · **Calls** `FromWritten`, `Read` · **Runs in the tests** 5,692<!--/facts-->

The same, but gives nothing if a digit other than zero would be lost. The parser uses it to decide whether a literal can be a DECIMAL.

### `DecimalToString`

<!--facts-->**Where** [decimal.cpp:417–426](../../../../../src/common/decimal.cpp#L417) · **Called by** `DecimalFit`, `DecimalToDouble`, `Value::ToString` · **Calls** `Digits`, `Magnitude`, `Value::AsDecimal`, `Value::scale` · **Runs in the tests** 135<!--/facts-->

Digits, a point in the right place, leading zeros if needed: (5, 3) is `0.005`.

### `DecimalHashText`

<!--facts-->**Where** [decimal.cpp:428–430](../../../../../src/common/decimal.cpp#L428) · **Called by** `AppendHashKey` · **Calls** `Digits`, `HashText`, `Magnitude`, `Value::AsDecimal`, `Value::scale` · **Runs in the tests** 627<!--/facts-->

`HashText` of a DECIMAL, for grouping and hash joins.

### `DoubleHashText`

<!--facts-->**Where** [decimal.cpp:432–436](../../../../../src/common/decimal.cpp#L432) · **Called by** `AppendHashKey` · **Calls** `HashText`, `WriteDouble` · **Runs in the tests** 621<!--/facts-->

`HashText` of a double, so that `x = 0.1` finds the same group whichever type holds the 0.1. Handles NaN and infinities by name.

## What could be better

- `DecimalSubtract` could share `DecimalAdd`'s fast path.
- `Divide`'s 256-step loop.
- The hash text allocates strings for every row of a grouped query. A canonical pair of integer and exponent could be hashed directly.
