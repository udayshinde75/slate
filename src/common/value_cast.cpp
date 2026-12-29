#include "value_cast.h"

#include "decimal.h"
#include "macros.h"

#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>

namespace slate {
namespace {

constexpr int64_t kMicrosPerSecond = 1'000'000;
constexpr int64_t kMicrosPerDay = 86'400 * kMicrosPerSecond;


Status OutOfRangeFor(const Value& value, TypeId target) {
  return Status::OutOfRange(value.ToString() + " is out of range for " + TypeName(target));
}

Result<Value> FromInt64(int64_t number, const Value& original, TypeId target) {
  if (target == TypeId::kBigInt) return Value::BigInt(number);
  if (number < std::numeric_limits<int32_t>::min() ||
      number > std::numeric_limits<int32_t>::max()) {
    return OutOfRangeFor(original, target);
  }
  return Value::Integer(static_cast<int32_t>(number));
}

// Exactly `digits` decimal digits from the front of `text`.
bool TakeDigits(std::string_view* text, size_t digits, int* out) {
  if (text->size() < digits) return false;
  int value = 0;
  for (size_t i = 0; i < digits; ++i) {
    const char c = (*text)[i];
    if (c < '0' || c > '9') return false;
    value = value * 10 + (c - '0');
  }
  text->remove_prefix(digits);
  *out = value;
  return true;
}
bool TakeChar(std::string_view* text, char wanted) {
  if (text->empty() || text->front() != wanted) return false;
  text->remove_prefix(1);
  return true;
}

std::optional<int32_t> TakeDate(std::string_view* text) {
  int year = 0;
  int month = 0;
  int day = 0;
  if (!TakeDigits(text, 4, &year) || !TakeChar(text, '-') || !TakeDigits(text, 2, &month) ||
      !TakeChar(text, '-') || !TakeDigits(text, 2, &day)) {
    return std::nullopt;
  }
  const std::chrono::year_month_day date{std::chrono::year{year},
                                         std::chrono::month{static_cast<unsigned>(month)},
                                         std::chrono::day{static_cast<unsigned>(day)}};
  if (!date.ok()) return std::nullopt;   // 30 February
  return static_cast<int32_t>(std::chrono::sys_days{date}.time_since_epoch().count());
}

// Largest and smallest value of an integer type, as doubles that are exact or
// one past the end, so comparisons against them are never rounded the wrong way.
double TypeFloor(TypeId type) {
  return type == TypeId::kInteger ? -2147483648.0 : -9223372036854775808.0;
}
double TypeCeiling(TypeId type) {   // exclusive
  return type == TypeId::kInteger ? 2147483648.0 : 9223372036854775808.0;
}

Value MakeIntegral(int64_t number, TypeId target) {
  return target == TypeId::kInteger ? Value::Integer(static_cast<int32_t>(number))
                                    : Value::BigInt(number);
}

Result<Value> ToDecimal(const Value& value, int max_scale) {
  switch (value.type()) {
    case TypeId::kDecimal: return value;
    case TypeId::kDouble:  return DecimalFromDouble(value.AsDouble(), max_scale);
    // By its own shortest text: widened to a double, 0.1 is 0.10000000149011612.
    case TypeId::kFloat:   return DecimalParse(value.ToString(), max_scale);
    default: {
      SLATE_ASSIGN_OR_RETURN(const int64_t number, value.GetBigInt());
      return DecimalFromInteger(number);
    }
  }
}

Result<IndexBound> ConvertBound(const Value& value, bool inclusive, TypeId target,
                                uint32_t length, bool lower) {
  IndexBound out;
  out.inclusive = inclusive;
  if (value.IsNull()) {   // comparing with NULL is never true
    out.kind = IndexBound::Kind::kNothing;
    return out;
  }
  const auto beyond = [&](bool value_is_above) {
    // Every stored value is on one side of this bound: all of them, or none.
    out.kind = value_is_above == lower ? IndexBound::Kind::kNothing
                                       : IndexBound::Kind::kUnbounded;
    return out;
  };

  const auto rounding = lower ? DecimalRounding::kUp : DecimalRounding::kDown;
  if (target == TypeId::kDecimal && IsNumeric(value.type())) {
    Value exact = value;
    if (IsFloating(value.type())) {
      SLATE_ASSIGN_OR_RETURN(const double number, value.GetDouble());
      if (std::isnan(number)) {
        out.kind = IndexBound::Kind::kNothing;
        return out;
      }
      const auto written = DecimalFromDouble(number);
      if (!written.ok()) return beyond(number > 0);
      exact = written.value();
      // More digits than a DECIMAL holds, so it was rounded, either way.
      if (exact.Compare(value) != 0) out.inclusive = true;
    } else {
      SLATE_ASSIGN_OR_RETURN(exact, ToDecimal(value, kMaxDecimalDigits));
    }
    auto rounded = DecimalRescale(exact, DecimalScale(length), rounding);
    if (rounded.ok()) rounded = DecimalFit(rounded.value(), length);
    if (!rounded.ok()) return beyond(exact.AsDecimal() > 0);
    if (DecimalCompare(rounded.value(), exact) != 0) out.inclusive = true;
    out.value = rounded.value();
    return out;
  }

  if (IsIntegral(target) && value.type() == TypeId::kDecimal) {
    SLATE_ASSIGN_OR_RETURN(const Value whole, DecimalRescale(value, 0, rounding));
    const Int128 number = whole.AsDecimal();
    if (number >= static_cast<Int128>(TypeCeiling(target))) return beyond(true);
    if (number < static_cast<Int128>(TypeFloor(target))) return beyond(false);
    if (DecimalCompare(whole, value) != 0) out.inclusive = true;
    out.value = MakeIntegral(static_cast<int64_t>(number), target);
    return out;
  }

  if (IsIntegral(target) && IsNumeric(value.type())) {
    if (IsFloating(value.type())) {
      SLATE_ASSIGN_OR_RETURN(const double number, value.GetDouble());
      if (std::isnan(number)) {
        out.kind = IndexBound::Kind::kNothing;
        return out;
      }
      const double whole = lower ? std::ceil(number) : std::floor(number);
      if (whole >= TypeCeiling(target)) return beyond(true);
      if (whole < TypeFloor(target)) return beyond(false);
      if (whole != number) out.inclusive = true;
      out.value = MakeIntegral(static_cast<int64_t>(whole), target);
      return out;
    }
    SLATE_ASSIGN_OR_RETURN(const int64_t number, value.GetBigInt());
    if (target == TypeId::kInteger) {
      if (number > std::numeric_limits<int32_t>::max()) return beyond(true);
      if (number < std::numeric_limits<int32_t>::min()) return beyond(false);
    }
    out.value = MakeIntegral(number, target);
    return out;
  }

  if (IsFloating(target) && IsNumeric(value.type())) {
    // Rounding to the column's precision can cross the bound. Widening it to the
    // rounded value, inclusive, only ever examines a row too many, and the
    // filter above the scan drops it.
    SLATE_ASSIGN_OR_RETURN(const double number, value.GetDouble());
    if (target == TypeId::kFloat) {
      const auto narrowed = static_cast<float>(number);
      if (static_cast<double>(narrowed) != number) out.inclusive = true;
      out.value = Value::Float(narrowed);
    } else {
      if (!IsFloating(value.type())) out.inclusive = true;
      out.value = Value::Double(number);
    }
    return out;
  }

  // A TIMESTAMP bound on a DATE column: the day, inclusive, never excludes a match.
  if (target == TypeId::kDate && value.type() == TypeId::kTimestamp) out.inclusive = true;
  SLATE_ASSIGN_OR_RETURN(out.value, CastValue(value, target));
  return out;
}

}  // namespace

std::optional<int32_t> ParseDate(std::string_view text) {
  const auto days = TakeDate(&text);
  return text.empty() ? days : std::nullopt;
}

std::optional<int64_t> ParseTimestamp(std::string_view text) {
  const auto days = TakeDate(&text);
  if (!days.has_value()) return std::nullopt;
  const int64_t midnight = static_cast<int64_t>(*days) * kMicrosPerDay;
  if (text.empty()) return midnight;
  if (!TakeChar(&text, ' ') && !TakeChar(&text, 'T')) return std::nullopt;

  int hour = 0;
  int minute = 0;
  int second = 0;
  int64_t micros = 0;
  if (!TakeDigits(&text, 2, &hour) || !TakeChar(&text, ':') || !TakeDigits(&text, 2, &minute)) {
    return std::nullopt;
  }
  if (TakeChar(&text, ':')) {
    if (!TakeDigits(&text, 2, &second)) return std::nullopt;
    if (TakeChar(&text, '.')) {
      if (text.empty() || text.size() > 6) return std::nullopt;
      int64_t scale = kMicrosPerSecond / 10;
      for (const char c : text) {
        if (c < '0' || c > '9') return std::nullopt;
        micros += (c - '0') * scale;
        scale /= 10;
      }
      text = {};
    }
  }
  if (!text.empty() || hour > 23 || minute > 59 || second > 59) return std::nullopt;
  return midnight + (hour * 3600LL + minute * 60LL + second) * kMicrosPerSecond + micros;
}

std::string FormatDate(int32_t days) {
  const std::chrono::year_month_day date{std::chrono::sys_days{std::chrono::days{days}}};
  std::array<char, 32> buffer{};
  std::snprintf(buffer.data(), buffer.size(), "%04d-%02u-%02u", static_cast<int>(date.year()),
                static_cast<unsigned>(date.month()), static_cast<unsigned>(date.day()));
  return buffer.data();
}

std::string FormatTimestamp(int64_t micros) {
  int64_t days = micros / kMicrosPerDay;
  int64_t rest = micros % kMicrosPerDay;
  if (rest < 0) {   // before 1970: the day started earlier, not later
    rest += kMicrosPerDay;
    --days;
  }
  const int64_t seconds = rest / kMicrosPerSecond;
  std::array<char, 32> buffer{};
  std::snprintf(buffer.data(), buffer.size(), " %02d:%02d:%02d", static_cast<int>(seconds / 3600),
                static_cast<int>(seconds / 60 % 60), static_cast<int>(seconds % 60));
  std::string out = FormatDate(static_cast<int32_t>(days)) + buffer.data();
  if (const int64_t fraction = rest % kMicrosPerSecond; fraction != 0) {
    std::snprintf(buffer.data(), buffer.size(), ".%06d", static_cast<int>(fraction));
    out += buffer.data();
  }
  return out;
}

Result<Value> ParseValue(std::string_view text, TypeId target, uint32_t length) {
  const auto malformed = [&] {
    return Status::InvalidArgument("'" + std::string{text} + "' is not a valid " +
                                   TypeName(target));
  };
  // Surrounding blanks mean nothing in a number.
  std::string_view trimmed = text;
  while (!trimmed.empty() && trimmed.front() == ' ') trimmed.remove_prefix(1);
  while (!trimmed.empty() && trimmed.back() == ' ') trimmed.remove_suffix(1);

  if (target == TypeId::kBoolean) {
    std::string lower;
    for (const char c : trimmed) lower += (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
    if (lower == "true" || lower == "t" || lower == "1") return Value::Boolean(true);
    if (lower == "false" || lower == "f" || lower == "0") return Value::Boolean(false);
    return malformed();
  }
  if (IsNumeric(target)) {
    if (trimmed.size() > 1 && trimmed.front() == '+' && trimmed[1] != '-') {
      trimmed.remove_prefix(1);
    }
    if (trimmed.empty()) return malformed();
    if (target == TypeId::kDecimal) {
      auto parsed = DecimalParse(trimmed, length == 0 ? kMaxDecimalDigits : DecimalScale(length));
      if (parsed.ok()) return DecimalFit(parsed.value(), length);
      return parsed.status().code() == StatusCode::kOutOfRange ? parsed.status() : malformed();
    }
    if (!IsFloating(target)) {
      int64_t whole = 0;
      const auto [end, error] =
          std::from_chars(trimmed.data(), trimmed.data() + trimmed.size(), whole);
      if (error == std::errc{} && end == trimmed.data() + trimmed.size()) {
        return CastValue(Value::BigInt(whole), target);
      }
    }
    // strtod rather than from_chars, which some standard libraries lack for
    // floating point. It accepts hex and "nan", which SQL does not.
    if (trimmed.find_first_not_of("0123456789.eE+-") != std::string_view::npos) return malformed();
    const std::string terminated{trimmed};
    char* end = nullptr;
    const double number = std::strtod(terminated.c_str(), &end);
    if (end != terminated.c_str() + terminated.size()) return malformed();
    if (std::isinf(number)) return Status::OutOfRange(terminated + " is out of range");
    return CastValue(Value::Double(number), target);
  }
  return CastValue(Value::Varchar(text), target);
}

std::string ValueText(const Value& value) {
  if (!value.IsNull() && IsVariableLength(value.type())) return std::string{value.AsString()};
  return value.ToString();
}

bool IsAssignable(TypeId from, TypeId to) noexcept {
  if (from == to || from == TypeId::kInvalid) return true;
  if (IsNumeric(from) && IsNumeric(to)) return true;
  if (IsVariableLength(from)) {
    return IsVariableLength(to) || to == TypeId::kDate || to == TypeId::kTimestamp;
  }
  return (from == TypeId::kDate && to == TypeId::kTimestamp) ||
         (from == TypeId::kTimestamp && to == TypeId::kDate);
}

Result<Value> CastValue(const Value& value, TypeId target, uint32_t length) {
  if (value.IsNull()) return Value::Null(target);
  const TypeId from = value.type();
  if (target == TypeId::kDecimal && IsNumeric(from)) {
    const auto exact = ToDecimal(value, length == 0 ? kMaxDecimalDigits : DecimalScale(length));
    if (!exact.ok()) return OutOfRangeFor(value, target);
    return DecimalFit(exact.value(), length);
  }
  if (from == target) return value;

  if (IsVariableLength(from)) {
    const std::string_view text = value.AsString();
    switch (target) {
      case TypeId::kVarchar: return Value::Varchar(text);
      case TypeId::kText:    return Value::Text(text);
      case TypeId::kBlob:    return Value::Blob(text);
      case TypeId::kDate: {
        const auto days = ParseDate(text);
        if (days.has_value()) return Value::Date(*days);
        return Status::InvalidArgument("'" + std::string{text} + "' is not a date (YYYY-MM-DD)");
      }
      case TypeId::kTimestamp: {
        const auto micros = ParseTimestamp(text);
        if (micros.has_value()) return Value::Timestamp(*micros);
        return Status::InvalidArgument("'" + std::string{text} +
                                       "' is not a timestamp (YYYY-MM-DD HH:MM:SS)");
      }
      default: break;
    }
  } else if (IsNumeric(from) && IsNumeric(target)) {
    if (IsFloating(target)) {
      SLATE_ASSIGN_OR_RETURN(const double number, value.GetDouble());
      if (target == TypeId::kDouble) return Value::Double(number);
      const auto narrowed = static_cast<float>(number);
      if (std::isinf(narrowed) && !std::isinf(number)) return OutOfRangeFor(value, target);
      return Value::Float(narrowed);
    }
    if (IsFloating(from)) {
      SLATE_ASSIGN_OR_RETURN(const double number, value.GetDouble());
      const double rounded = std::round(number);
      // Written so that NaN fails it.
      if (!(rounded >= TypeFloor(target) && rounded < TypeCeiling(target))) {
        return OutOfRangeFor(value, target);
      }
      return MakeIntegral(static_cast<int64_t>(rounded), target);
    }
    if (from == TypeId::kDecimal) {
      SLATE_ASSIGN_OR_RETURN(const Value rounded, DecimalRescale(value, 0));
      const Int128 number = rounded.AsDecimal();
      if (number < std::numeric_limits<int64_t>::min() ||
          number > std::numeric_limits<int64_t>::max()) {
        return OutOfRangeFor(value, target);
      }
      return FromInt64(static_cast<int64_t>(number), value, target);
    }
    SLATE_ASSIGN_OR_RETURN(const int64_t number, value.GetBigInt());
    return FromInt64(number, value, target);
  } else if (from == TypeId::kDate && target == TypeId::kTimestamp) {
    return Value::Timestamp(static_cast<int64_t>(value.AsInteger()) * kMicrosPerDay);
  } else if (from == TypeId::kTimestamp && target == TypeId::kDate) {
    const int64_t micros = value.AsBigInt();
    const int64_t days = micros / kMicrosPerDay - (micros % kMicrosPerDay < 0 ? 1 : 0);
    return Value::Date(static_cast<int32_t>(days));
  }
  return Status::TypeMismatch(std::string{"cannot convert "} + TypeName(from) + " to " +
                              TypeName(target));
}

void AppendHashKey(const Value& value, std::string* out) {
  if (value.IsNull()) {
    *out += '\x01';
    return;
  }
  *out += '\x02';
  std::string text;
  if (IsVariableLength(value.type())) {
    text = value.AsString();
  } else if (value.type() == TypeId::kDate) {   // equal to midnight of that day
    text = FormatTimestamp(static_cast<int64_t>(value.AsInteger()) * kMicrosPerDay);
  } else if (IsFloating(value.type())) {
    text = DoubleHashText(value.GetDouble().value());
  } else if (value.type() == TypeId::kDecimal) {
    text = DecimalHashText(value);
  } else {
    text = value.ToString();
  }
  // Length first, or ('a', 'bc') and ('ab', 'c') would be the same key.
  *out += std::to_string(text.size());
  *out += ':';
  *out += text;
}

Result<IndexBound> LowerIndexBound(const Value& value, bool inclusive, TypeId target,
                                   uint32_t length) {
  return ConvertBound(value, inclusive, target, length, /*lower=*/true);
}
Result<IndexBound> UpperIndexBound(const Value& value, bool inclusive, TypeId target,
                                   uint32_t length) {
  return ConvertBound(value, inclusive, target, length, /*lower=*/false);
}

Result<std::optional<Value>> EqualityIndexKey(const Value& original, TypeId target,
                                              uint32_t length) {
  if (original.IsNull()) return std::optional<Value>{};
  if (original.type() == target && target != TypeId::kDecimal) {
    return std::optional<Value>{original};
  }
  // A FLOAT compares as the double it widens to, not as the text it prints.
  const Value value = original.type() == TypeId::kFloat && target == TypeId::kDecimal
                          ? Value::Double(static_cast<double>(original.AsFloat()))
                          : original;
  auto converted = CastValue(value, target, length);
  if (!converted.ok()) {
    if (converted.status().code() == StatusCode::kOutOfRange) return std::optional<Value>{};
    return std::move(converted).status();
  }
  // Rounded on the way in, so nothing stored can equal the original.
  if (value.Compare(converted.value()) != 0) return std::optional<Value>{};
  return std::optional<Value>{converted.value()};
}

}  // namespace slate
