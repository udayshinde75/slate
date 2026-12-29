// Exact decimal numbers: a whole number of up to 38 digits and how many of them
// come after the point.
//
// Every value carries its own scale, so 1.5 * 2.25 is 3.375 without anyone
// declaring it. A column's DECIMAL(p, s) is applied when a value is stored.
//
// Add, subtract and multiply are exact as long as the result fits 38 digits.
// Past that, digits after the point are rounded away; digits before it never are,
// and a number too large is an error.
#pragma once

#include <slate/status.h>
#include <slate/value.h>

#include <optional>
#include <string>
#include <string_view>

namespace slate {

inline constexpr int kMaxDecimalDigits = 38;

// DECIMAL(p, s) as a column's declared length, so that the catalog has one number
// to keep and (10, 2) reads as 1002. Zero means nothing was declared.
constexpr uint32_t DecimalLength(uint32_t precision, uint32_t scale) noexcept {
  return precision * 100 + scale;
}
constexpr int DecimalScale(uint32_t length) noexcept { return static_cast<int>(length % 100); }
constexpr int DecimalPrecision(uint32_t length) noexcept { return static_cast<int>(length / 100); }

enum class DecimalRounding : uint8_t { kNearest, kDown, kUp };   // half away from zero; floor; ceiling

// The operands must be DECIMAL and not NULL.
Result<Value> DecimalAdd(const Value& a, const Value& b);
Result<Value> DecimalSubtract(const Value& a, const Value& b);
Result<Value> DecimalMultiply(const Value& a, const Value& b);
// At least 17 significant digits where the quotient does not come out even.
Result<Value> DecimalDivide(const Value& a, const Value& b);
Result<Value> DecimalModulo(const Value& a, const Value& b);
Value DecimalNegate(const Value& value) noexcept;
int DecimalCompare(const Value& a, const Value& b) noexcept;

// `value` with exactly `scale` digits after the point. An error if that takes
// more than 38 digits.
Result<Value> DecimalRescale(const Value& value, int scale,
                             DecimalRounding rounding = DecimalRounding::kNearest);
// Rounded to the declared scale and checked against the declared precision.
Result<Value> DecimalFit(const Value& value, uint32_t length);

Value DecimalFromInteger(int64_t number) noexcept;
// The number a double is written as, which is what people mean by it: 0.1 gives
// 0.1 and not 0.1000000000000000055. Digits past `max_scale` are rounded.
Result<Value> DecimalFromDouble(double number, int max_scale = kMaxDecimalDigits);
double DecimalToDouble(const Value& value);   // the nearest one

// Compares with the number the double is written as. That makes `x = 0.1` true of
// a DOUBLE holding 0.1, and gives one order across both types, which indexes and
// hashing rely on. `number` must not be NaN.
int DecimalCompareDouble(const Value& value, double number) noexcept;

// Reads [+-]digits[.digits][e[+-]digits]. Rounds to `max_scale`.
Result<Value> DecimalParse(std::string_view text, int max_scale = kMaxDecimalDigits);
// As above, but nullopt if not one digit too many may be dropped.
std::optional<Value> DecimalParseExact(std::string_view text);

std::string DecimalToString(const Value& value);

// Text that is the same for equal numbers, whatever their scale or type.
std::string DecimalHashText(const Value& value);
std::string DoubleHashText(double number);

}  // namespace slate
