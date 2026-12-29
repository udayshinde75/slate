#include <slate/value.h>

#include "decimal.h"
#include "macros.h"
#include "value_cast.h"

#include <array>
#include <charconv>
#include <cmath>
#include <cstring>
#include <optional>

namespace slate {
namespace {

// The shortest text that reads back as the same number. std::to_string prints
// six decimals, which turns 0.0000001 into 0.000000.
template <typename T>
std::string FormatFloating(T number) {
  std::array<char, 64> buffer{};
  const auto [end, error] = std::to_chars(buffer.data(), buffer.data() + buffer.size(), number);
  return error == std::errc{} ? std::string{buffer.data(), end} : std::to_string(number);
}

// Where an integer falls relative to a double, without rounding the integer:
// above 2^53 a double cannot tell neighbouring integers apart.
int CompareIntegerToDouble(int64_t integer, double real) {
  if (real >= 9223372036854775808.0) return -1;
  if (real < -9223372036854775808.0) return 1;
  const double whole = std::trunc(real);
  const auto other = static_cast<int64_t>(whole);
  if (integer != other) return integer < other ? -1 : 1;
  return real > whole ? -1 : (real < whole ? 1 : 0);
}

}  // namespace

const char* TypeName(TypeId type) noexcept {
  switch (type) {
    case TypeId::kInvalid:   return "INVALID";
    case TypeId::kBoolean:   return "BOOLEAN";
    case TypeId::kInteger:   return "INTEGER";
    case TypeId::kBigInt:    return "BIGINT";
    case TypeId::kFloat:     return "FLOAT";
    case TypeId::kDouble:    return "DOUBLE";
    case TypeId::kDate:      return "DATE";
    case TypeId::kTimestamp: return "TIMESTAMP";
    case TypeId::kVarchar:   return "VARCHAR";
    case TypeId::kText:      return "TEXT";
    case TypeId::kBlob:      return "BLOB";
    case TypeId::kDecimal:   return "DECIMAL";
  }
  return "UNKNOWN";
}

std::string TypeText(TypeId type, uint32_t length) {
  std::string out = TypeName(type);
  if (length == 0) return out;
  if (type != TypeId::kDecimal) return out + "(" + std::to_string(length) + ")";
  return out + "(" + std::to_string(DecimalPrecision(length)) + "," +
         std::to_string(DecimalScale(length)) + ")";
}

Result<Value> Value::ParseDecimal(std::string_view text) { return DecimalParse(text); }

Result<int64_t> Value::GetBigInt() const {
  if (is_null_) return Status::InvalidArgument("value is NULL");
  switch (type_) {
    case TypeId::kBoolean:   return static_cast<int64_t>(b_);
    case TypeId::kInteger:
    case TypeId::kDate:      return static_cast<int64_t>(i32_);
    case TypeId::kBigInt:
    case TypeId::kTimestamp: return i64_;
    default:
      return Status::TypeMismatch(std::string{"cannot read "} + TypeName(type_) + " as an integer");
  }
}

Result<double> Value::GetDouble() const {
  if (is_null_) return Status::InvalidArgument("value is NULL");
  switch (type_) {
    case TypeId::kFloat:  return static_cast<double>(f_);
    case TypeId::kDouble: return d_;
    case TypeId::kDecimal: return DecimalToDouble(*this);
    default: {
      auto as_int = GetBigInt();
      if (!as_int.ok()) {
        return Status::TypeMismatch(std::string{"cannot read "} + TypeName(type_) +
                                    " as a floating point value");
      }
      return static_cast<double>(as_int.value());
    }
  }
}

Result<std::string_view> Value::GetString() const {
  if (is_null_) return Status::InvalidArgument("value is NULL");
  if (IsVariableLength(type_)) return std::string_view{str_.data, str_.size};
  return Status::TypeMismatch(std::string{"cannot read "} + TypeName(type_) + " as a string");
}

std::optional<int> Value::Compare(const Value& other) const {
  // SQL three-valued logic: any comparison involving NULL is UNKNOWN, not
  // false. This single rule is the source of most wrong-answer bugs in hobby
  // engines, so it lives in exactly one place.
  if (is_null_ || other.is_null_) return std::nullopt;

  if (IsVariableLength(type_) && IsVariableLength(other.type_)) {
    const std::string_view a{str_.data, str_.size};
    const std::string_view b{other.str_.data, other.str_.size};
    const int c = a.compare(b);
    return c < 0 ? -1 : (c > 0 ? 1 : 0);
  }

  if (type_ == TypeId::kDecimal || other.type_ == TypeId::kDecimal) {
    if (type_ != TypeId::kDecimal) {
      const std::optional<int> reversed = other.Compare(*this);
      return reversed.has_value() ? std::optional<int>{-*reversed} : std::nullopt;
    }
    if (other.type_ == TypeId::kDecimal) return DecimalCompare(*this, other);
    if (IsFloating(other.type_)) {
      const double number = other.GetDouble().value();
      if (std::isnan(number)) return std::nullopt;
      return DecimalCompareDouble(*this, number);
    }
    const auto integer = other.GetBigInt();
    if (!integer.ok()) return std::nullopt;
    return DecimalCompare(*this, DecimalFromInteger(integer.value()));
  }

  // Promote to double when either side is floating point, otherwise compare as
  // integers so large int64 values keep full precision.
  const bool floating = type_ == TypeId::kFloat || type_ == TypeId::kDouble ||
                        other.type_ == TypeId::kFloat || other.type_ == TypeId::kDouble;
  if (floating) {
    auto a = GetDouble();
    auto b = other.GetDouble();
    if (!a.ok() || !b.ok()) return std::nullopt;
    const double x = a.value();
    const double y = b.value();
    if (std::isnan(x) || std::isnan(y)) return std::nullopt;
    if (type_ == TypeId::kBigInt) return CompareIntegerToDouble(i64_, y);
    if (other.type_ == TypeId::kBigInt) return -CompareIntegerToDouble(other.i64_, x);
    return x < y ? -1 : (x > y ? 1 : 0);
  }

  // A DATE counts days and a TIMESTAMP microseconds; compare them as instants.
  if (type_ != other.type_ && (type_ == TypeId::kTimestamp || other.type_ == TypeId::kTimestamp) &&
      (type_ == TypeId::kDate || other.type_ == TypeId::kDate)) {
    const Value& date = type_ == TypeId::kDate ? *this : other;
    const auto instant = CastValue(date, TypeId::kTimestamp);
    if (!instant.ok()) return std::nullopt;
    return type_ == TypeId::kDate ? instant.value().Compare(other) : Compare(instant.value());
  }

  auto a = GetBigInt();
  auto b = other.GetBigInt();
  if (!a.ok() || !b.ok()) return std::nullopt;
  const int64_t x = a.value();
  const int64_t y = b.value();
  return x < y ? -1 : (x > y ? 1 : 0);
}

bool Value::Identical(const Value& other) const {
  if (type_ != other.type_ || is_null_ != other.is_null_) return false;
  if (is_null_) return true;
  if (IsVariableLength(type_)) {
    return std::string_view{str_.data, str_.size} ==
           std::string_view{other.str_.data, other.str_.size};
  }
  switch (type_) {
    case TypeId::kBoolean: return b_ == other.b_;
    case TypeId::kFloat:   return std::memcmp(&f_, &other.f_, sizeof(f_)) == 0;
    case TypeId::kDouble:  return std::memcmp(&d_, &other.d_, sizeof(d_)) == 0;
    case TypeId::kInteger:
    case TypeId::kDate:    return i32_ == other.i32_;
    case TypeId::kDecimal: return scale_ == other.scale_ && AsDecimal() == other.AsDecimal();
    default:               return i64_ == other.i64_;
  }
}

std::string Value::ToString() const {
  if (is_null_) return "NULL";
  switch (type_) {
    case TypeId::kBoolean: return b_ ? "true" : "false";
    case TypeId::kInteger: return std::to_string(i32_);
    case TypeId::kDate:    return FormatDate(i32_);
    case TypeId::kBigInt:  return std::to_string(i64_);
    case TypeId::kTimestamp: return FormatTimestamp(i64_);
    case TypeId::kFloat:   return FormatFloating(f_);
    case TypeId::kDouble:  return FormatFloating(d_);
    case TypeId::kVarchar:
    case TypeId::kText:    return std::string{str_.data, str_.size};
    case TypeId::kBlob:    return "<blob " + std::to_string(str_.size) + " bytes>";
    case TypeId::kDecimal: return DecimalToString(*this);
    case TypeId::kInvalid: return "<invalid>";
  }
  return "<unknown>";
}

}  // namespace slate
