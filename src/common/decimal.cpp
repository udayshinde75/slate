#include "decimal.h"

#include "macros.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <limits>

namespace slate {
namespace {

constexpr int kMinQuotientDigits = 17;

constexpr std::array<UInt128, kMaxDecimalDigits + 1> MakePowers() {
  std::array<UInt128, kMaxDecimalDigits + 1> powers{};
  powers[0] = 1;
  for (size_t i = 1; i < powers.size(); ++i) powers[i] = powers[i - 1] * 10;
  return powers;
}
constexpr auto kPowers = MakePowers();
constexpr UInt128 Power(int exponent) { return kPowers[static_cast<size_t>(exponent)]; }
constexpr UInt128 kLimit = Power(kMaxDecimalDigits);   // the first number that does not fit

UInt128 Magnitude(Int128 value) {
  return value < 0 ? UInt128{0} - static_cast<UInt128>(value) : static_cast<UInt128>(value);
}
Value Make(bool negative, UInt128 magnitude, int scale) {
  const auto number = static_cast<Int128>(magnitude);
  return Value::Decimal(negative ? -number : number, static_cast<uint8_t>(scale));
}
Value Zero(int scale) { return Value::Decimal(0, static_cast<uint8_t>(scale)); }

// Two numbers of 38 digits multiply to 76, which takes 253 bits.
struct Wide {
  UInt128 high = 0;
  UInt128 low = 0;
};
Wide Multiply(UInt128 a, UInt128 b) {
  constexpr UInt128 kLowHalf = ~uint64_t{0};
  const UInt128 a0 = a & kLowHalf;
  const UInt128 a1 = a >> 64;
  const UInt128 b0 = b & kLowHalf;
  const UInt128 b1 = b >> 64;
  const UInt128 low = a0 * b0;
  const UInt128 middle = a1 * b0 + (low >> 64);   // cannot overflow: see any long multiplication
  const UInt128 other = a0 * b1 + (middle & kLowHalf);
  return Wide{a1 * b1 + (middle >> 64) + (other >> 64), (other << 64) | (low & kLowHalf)};
}
int Compare(const Wide& a, const Wide& b) {
  if (a.high != b.high) return a.high < b.high ? -1 : 1;
  return a.low < b.low ? -1 : (a.low > b.low ? 1 : 0);
}
Wide Add(const Wide& a, const Wide& b) {
  Wide sum{a.high + b.high, a.low + b.low};
  if (sum.low < a.low) ++sum.high;
  return sum;
}
Wide Subtract(const Wide& a, const Wide& b) {   // a >= b
  return Wide{a.high - b.high - (a.low < b.low ? 1 : 0), a.low - b.low};
}
// `divisor` is below 2^127, so the running remainder never overflows.
Wide Divide(const Wide& number, UInt128 divisor, UInt128* remainder) {
  if (number.high == 0) {
    *remainder = number.low % divisor;
    return Wide{0, number.low / divisor};
  }
  Wide quotient;
  UInt128 rest = 0;
  for (int bit = 255; bit >= 0; --bit) {
    const UInt128 word = bit >= 128 ? number.high : number.low;
    rest = (rest << 1) | ((word >> (bit % 128)) & 1);
    if (rest >= divisor) {
      rest -= divisor;
      (bit >= 128 ? quotient.high : quotient.low) |= UInt128{1} << (bit % 128);
    }
  }
  *remainder = rest;
  return quotient;
}

int CountDigits(UInt128 number) {   // 0 has none
  return static_cast<int>(std::upper_bound(kPowers.begin(), kPowers.end(), number) -
                          kPowers.begin());
}
int CountDigits(const Wide& number) {
  if (number.high == 0 && number.low < kLimit) return CountDigits(number.low);
  UInt128 rest = 0;
  return kMaxDecimalDigits + CountDigits(Divide(number, kLimit, &rest).low);
}

Status TooLarge() {
  return Status::OutOfRange("the result has more than 38 digits, which DECIMAL cannot hold");
}

// Rounds away as many digits after the point as it takes to fit.
Result<Value> Fit(bool negative, const Wide& number, int scale) {
  if (number.high == 0 && number.low < kLimit && scale <= kMaxDecimalDigits) {
    return Make(negative, number.low, scale);
  }
  const int drop =
      std::max(scale - kMaxDecimalDigits, CountDigits(number) - kMaxDecimalDigits);
  if (drop > scale) return TooLarge();
  UInt128 rest = 0;
  UInt128 rounded = Divide(number, Power(drop), &rest).low;
  if (rest >= Power(drop) - rest) ++rounded;
  scale -= drop;
  if (rounded == kLimit) {   // 99...9.5
    if (scale == 0) return TooLarge();
    rounded /= 10;
    --scale;
  }
  return Make(negative, rounded, scale);
}

Result<Value> AddSigned(const Value& a, bool negate_b, const Value& b) {
  const int scale = std::max(a.scale(), b.scale());
  const Wide x = Multiply(Magnitude(a.AsDecimal()), Power(scale - a.scale()));
  const Wide y = Multiply(Magnitude(b.AsDecimal()), Power(scale - b.scale()));
  const bool x_negative = a.AsDecimal() < 0;
  const bool y_negative = (b.AsDecimal() < 0) != negate_b;
  if (x_negative == y_negative) return Fit(x_negative, Add(x, y), scale);
  return Compare(x, y) >= 0 ? Fit(x_negative, Subtract(x, y), scale)
                            : Fit(y_negative, Subtract(y, x), scale);
}

std::string Digits(UInt128 number) {
  std::string out;
  do {
    out.insert(out.begin(), static_cast<char>('0' + static_cast<int>(number % 10)));
    number /= 10;
  } while (number != 0);
  return out;
}

// A number as text spells it: `digits` times ten to the power `exponent`. No
// leading zeros, so zero has no digits at all.
struct Written {
  bool negative = false;
  std::string digits;
  int exponent = 0;
};
std::optional<Written> Read(std::string_view text) {
  Written out;
  size_t at = 0;
  if (at < text.size() && (text[at] == '+' || text[at] == '-')) out.negative = text[at++] == '-';
  bool any = false;
  bool point = false;
  for (; at < text.size(); ++at) {
    const char c = text[at];
    if (c == '.' && !point) {
      point = true;
    } else if (c >= '0' && c <= '9') {
      any = true;
      if (c != '0' || !out.digits.empty()) out.digits += c;
      if (point) --out.exponent;
    } else {
      break;
    }
  }
  if (!any) return std::nullopt;
  if (at < text.size() && (text[at] == 'e' || text[at] == 'E')) {
    ++at;
    const bool down = at < text.size() && text[at] == '-';
    if (at < text.size() && (text[at] == '+' || text[at] == '-')) ++at;
    if (at == text.size()) return std::nullopt;
    int power = 0;
    for (; at < text.size() && text[at] >= '0' && text[at] <= '9'; ++at) {
      power = std::min(power * 10 + (text[at] - '0'), 1'000'000);   // any more is the same
    }
    out.exponent += down ? -power : power;
  }
  if (at != text.size()) return std::nullopt;
  return out;
}

Result<Value> FromWritten(const Written& written, int max_scale, bool* exact) {
  const int count = static_cast<int>(written.digits.size());
  *exact = true;
  int scale = std::clamp(-written.exponent, 0, max_scale);
  if (count == 0) return Zero(scale);

  if (count + written.exponent > kMaxDecimalDigits) return TooLarge();   // before the point
  scale = std::min(scale, kMaxDecimalDigits - std::max(count + written.exponent, 0));
  const int keep = count + written.exponent + scale;   // how many of the digits
  UInt128 number = 0;
  for (int i = 0; i < std::min(keep, count); ++i) {
    number = number * 10 + static_cast<UInt128>(written.digits[static_cast<size_t>(i)] - '0');
  }
  if (keep > count) number *= Power(keep - count);
  if (keep < count) {
    *exact = std::all_of(written.digits.begin() + std::max(keep, 0), written.digits.end(),
                         [](char c) { return c == '0'; });
    if (keep >= 0 && written.digits[static_cast<size_t>(keep)] >= '5') ++number;
  }
  if (number == kLimit) {
    if (scale == 0) return TooLarge();
    number /= 10;
    --scale;
  }
  return Make(written.negative, number, scale);
}

// The shortest digits that mean this double and no other, or all of them for a
// whole number that a BIGINT can hold, to agree with how those two compare.
Written WriteDouble(double number) {
  if (number == std::trunc(number) && std::fabs(number) < 9223372036854775808.0) {
    return *Read(std::to_string(static_cast<int64_t>(number)));
  }
  std::array<char, 64> buffer{};
  const auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), number,
                                          std::chars_format::scientific);
  SLATE_CHECK(error == std::errc{}, "a double takes less than 64 characters");
  return *Read(std::string_view{buffer.data(), static_cast<size_t>(end - buffer.data())});
}

std::string HashText(bool negative, std::string digits, int exponent) {
  while (!digits.empty() && digits.back() == '0') {
    digits.pop_back();
    ++exponent;
  }
  if (digits.empty()) return "0";
  if (exponent >= 0 && static_cast<int>(digits.size()) + exponent <= 19) {   // as an integer is
    digits.append(static_cast<size_t>(exponent), '0');
    exponent = 0;
  }
  std::string out = negative ? "-" : "";
  out += digits;
  if (exponent != 0) out += "e" + std::to_string(exponent);
  return out;
}

}  // namespace

Result<Value> DecimalAdd(const Value& a, const Value& b) {
  if (a.scale() == b.scale()) {
    const Int128 sum = a.AsDecimal() + b.AsDecimal();   // each below 10^38, so no overflow
    if (Magnitude(sum) < kLimit) return Value::Decimal(sum, static_cast<uint8_t>(a.scale()));
  }
  return AddSigned(a, false, b);
}

Result<Value> DecimalSubtract(const Value& a, const Value& b) { return AddSigned(a, true, b); }

Result<Value> DecimalMultiply(const Value& a, const Value& b) {
  return Fit((a.AsDecimal() < 0) != (b.AsDecimal() < 0),
             Multiply(Magnitude(a.AsDecimal()), Magnitude(b.AsDecimal())), a.scale() + b.scale());
}

Result<Value> DecimalDivide(const Value& a, const Value& b) {
  const UInt128 x = Magnitude(a.AsDecimal());
  const UInt128 y = Magnitude(b.AsDecimal());
  if (y == 0) return Status{StatusCode::kDivideByZero, "division by zero"};
  const int least = std::max(a.scale(), b.scale());
  if (x == 0) return Zero(least);

  // The quotient has this many digits before the point, or one fewer. Negative
  // counts the zeros after it.
  const int whole = (CountDigits(x) - a.scale()) - (CountDigits(y) - b.scale()) + 1;
  int scale = std::clamp(std::max(least, kMinQuotientDigits - whole + 1), 0, kMaxDecimalDigits);
  scale = std::min(scale, std::max(kMaxDecimalDigits - whole + 1, 0));
  for (;; --scale) {
    const int shift = scale + b.scale() - a.scale();
    // x is below 10^38 and so is ten to the power of a shift, except that dividing
    // a tiny number by a tinier one shifts further.
    UInt128 rest = 0;
    UInt128 divisor = y;
    Wide number{0, x};
    if (shift < 0) {
      if (CountDigits(y) - shift > kMaxDecimalDigits) return Value::Decimal(0, 0);
      divisor = y * Power(-shift);
    } else if (shift <= kMaxDecimalDigits) {
      number = Multiply(x, Power(shift));
    } else {
      const Wide once = Multiply(x, Power(shift - kMaxDecimalDigits));
      if (once.high != 0) {
        if (scale == 0) return TooLarge();
        continue;
      }
      number = Multiply(once.low, kLimit);
    }
    Wide quotient = Divide(number, divisor, &rest);
    if (rest >= divisor - rest) quotient = Add(quotient, Wide{0, 1});
    if (quotient.high != 0 || quotient.low >= kLimit) {
      if (scale == 0) return TooLarge();
      continue;
    }
    // 10.00 / 4 is 2.50, not 2.5000000000000000.
    while (scale > least && quotient.low % 10 == 0) {
      quotient.low /= 10;
      --scale;
    }
    return Make((a.AsDecimal() < 0) != (b.AsDecimal() < 0), quotient.low, scale);
  }
}

Result<Value> DecimalModulo(const Value& a, const Value& b) {
  if (b.AsDecimal() == 0) return Status{StatusCode::kDivideByZero, "modulo by zero"};
  const int scale = std::max(a.scale(), b.scale());
  const Wide divisor = Multiply(Magnitude(b.AsDecimal()), Power(scale - b.scale()));
  // Then b was the one scaled up, a was not, and a is the smaller.
  if (divisor.high != 0 || divisor.low >= kLimit) return a;
  UInt128 rest = 0;
  (void)Divide(Multiply(Magnitude(a.AsDecimal()), Power(scale - a.scale())), divisor.low, &rest);
  return Make(a.AsDecimal() < 0, rest, scale);
}

Value DecimalNegate(const Value& value) noexcept {
  return Value::Decimal(-value.AsDecimal(), static_cast<uint8_t>(value.scale()));
}

int DecimalCompare(const Value& a, const Value& b) noexcept {
  const Int128 x = a.AsDecimal();
  const Int128 y = b.AsDecimal();
  if (a.scale() == b.scale() || (x < 0) != (y < 0)) return x < y ? -1 : (x > y ? 1 : 0);
  const int scale = std::max(a.scale(), b.scale());
  const int order = Compare(Multiply(Magnitude(x), Power(scale - a.scale())),
                            Multiply(Magnitude(y), Power(scale - b.scale())));
  return x < 0 ? -order : order;
}

Result<Value> DecimalRescale(const Value& value, int scale, DecimalRounding rounding) {
  const bool negative = value.AsDecimal() < 0;
  UInt128 number = Magnitude(value.AsDecimal());
  if (scale >= value.scale()) {
    const Wide wide = Multiply(number, Power(scale - value.scale()));
    if (wide.high != 0 || wide.low >= kLimit) return TooLarge();
    return Make(negative, wide.low, scale);
  }
  const UInt128 unit = Power(value.scale() - scale);
  const UInt128 rest = number % unit;
  number /= unit;
  switch (rounding) {
    case DecimalRounding::kNearest: number += rest >= unit - rest ? 1 : 0; break;
    case DecimalRounding::kDown:    number += rest != 0 && negative ? 1 : 0; break;
    case DecimalRounding::kUp:      number += rest != 0 && !negative ? 1 : 0; break;
  }
  return Make(negative, number, scale);   // it lost a digit, so one more fits
}

Result<Value> DecimalFit(const Value& value, uint32_t length) {
  if (length == 0) return value;
  auto rounded = DecimalRescale(value, DecimalScale(length));
  if (!rounded.ok() ||
      Magnitude(rounded.value().AsDecimal()) >= Power(DecimalPrecision(length))) {
    return Status::OutOfRange(DecimalToString(value) + " is out of range for " +
                              TypeText(TypeId::kDecimal, length));
  }
  return rounded;
}

Value DecimalFromInteger(int64_t number) noexcept { return Value::Decimal(number, 0); }

Result<Value> DecimalFromDouble(double number, int max_scale) {
  bool exact = false;
  if (!std::isfinite(number)) return Status::OutOfRange("DECIMAL cannot hold that number");
  return FromWritten(WriteDouble(number), max_scale, &exact);
}

double DecimalToDouble(const Value& value) {
  const UInt128 number = Magnitude(value.AsDecimal());
  // Both exact, so the division is the only rounding there is.
  if (number < (UInt128{1} << 53) && value.scale() <= 22) {
    const double result =
        static_cast<double>(static_cast<uint64_t>(number)) /
        static_cast<double>(Power(value.scale()));
    return value.AsDecimal() < 0 ? -result : result;
  }
  return std::strtod(DecimalToString(value).c_str(), nullptr);
}

int DecimalCompareDouble(const Value& value, double number) noexcept {
  if (std::isinf(number)) return number > 0 ? -1 : 1;
  const Written other = WriteDouble(number);
  const int sign = value.AsDecimal() < 0 ? -1 : (value.AsDecimal() > 0 ? 1 : 0);
  const int other_sign = other.digits.empty() ? 0 : (other.negative ? -1 : 1);
  if (sign != other_sign) return sign < other_sign ? -1 : 1;
  if (sign == 0) return 0;

  // How many digits before the point (negative: zeros after it) settles most
  // cases, and leaves the rest close enough to line up.
  const UInt128 mine = Magnitude(value.AsDecimal());
  const int my_digits = CountDigits(mine);
  const auto other_digits = static_cast<int>(other.digits.size());
  if (my_digits - value.scale() != other_digits + other.exponent) {
    return (my_digits - value.scale() < other_digits + other.exponent) ? -sign : sign;
  }
  UInt128 theirs = 0;
  for (const char c : other.digits) theirs = theirs * 10 + static_cast<UInt128>(c - '0');
  const int order =
      my_digits < other_digits
          ? Compare(Multiply(mine, Power(other_digits - my_digits)), Wide{0, theirs})
          : Compare(Wide{0, mine}, Multiply(theirs, Power(my_digits - other_digits)));
  return order * sign;
}

Result<Value> DecimalParse(std::string_view text, int max_scale) {
  const auto written = Read(text);
  if (!written.has_value()) {
    return Status::InvalidArgument("'" + std::string{text} + "' is not a valid DECIMAL");
  }
  bool exact = false;
  return FromWritten(*written, max_scale, &exact);
}

std::optional<Value> DecimalParseExact(std::string_view text) {
  const auto written = Read(text);
  if (!written.has_value()) return std::nullopt;
  bool exact = false;
  auto value = FromWritten(*written, kMaxDecimalDigits, &exact);
  if (!value.ok() || !exact) return std::nullopt;
  return value.value();
}

std::string DecimalToString(const Value& value) {
  std::string out = Digits(Magnitude(value.AsDecimal()));
  const auto scale = static_cast<size_t>(value.scale());
  if (scale > 0) {
    if (out.size() <= scale) out.insert(0, scale + 1 - out.size(), '0');
    out.insert(out.size() - scale, 1, '.');
  }
  if (value.AsDecimal() < 0) out.insert(0, 1, '-');
  return out;
}

std::string DecimalHashText(const Value& value) {
  return HashText(value.AsDecimal() < 0, Digits(Magnitude(value.AsDecimal())), -value.scale());
}

std::string DoubleHashText(double number) {
  if (!std::isfinite(number)) return std::isnan(number) ? "nan" : (number < 0 ? "-inf" : "inf");
  Written written = WriteDouble(number);
  return HashText(written.negative, std::move(written.digits), written.exponent);
}

}  // namespace slate
