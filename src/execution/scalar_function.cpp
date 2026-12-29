#include "scalar_function.h"

#include "../common/decimal.h"
#include "../common/macros.h"
#include "../common/utf8.h"
#include "../common/value_cast.h"

#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace slate {
namespace {

Result<Value> OwnString(std::string text, const EvalContext& context) {
  if (context.string_arena == nullptr) {
    return Status{StatusCode::kInternalError, "a string function needs somewhere to put its result"};
  }
  context.string_arena->push_back(std::move(text));
  return Value::Varchar(context.string_arena->back());
}

// ASCII only: other letters are left as they are rather than half-converted.
std::string MapCase(std::string_view text, bool upper) {
  std::string out{text};
  for (char& c : out) {
    if (upper && c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    if (!upper && c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
  }
  return out;
}

Result<Value> Cast(const Value& value, const BoundFunction* cast, const EvalContext& context) {
  const TypeId target = cast->type;
  const TypeId from = value.type();
  if (IsVariableLength(target)) {
    std::string text = ValueText(value);
    if (cast->length > 0) text.resize(Utf8Offset(text, cast->length));   // VARCHAR(n) cuts
    SLATE_ASSIGN_OR_RETURN(const Value owned, OwnString(std::move(text), context));
    return CastValue(owned, target);
  }
  if (IsVariableLength(from)) return ParseValue(value.AsString(), target, cast->length);
  if (from == TypeId::kBoolean && IsNumeric(target)) {
    return CastValue(Value::BigInt(value.AsBoolean() ? 1 : 0), target, cast->length);
  }
  if (target == TypeId::kBoolean && IsIntegral(from)) {
    SLATE_ASSIGN_OR_RETURN(const int64_t number, value.GetBigInt());
    return Value::Boolean(number != 0);
  }
  return CastValue(value, target, cast->length);
}

Result<Value> RoundDecimal(const Value& value, int64_t digits) {
  if (digits >= value.scale()) return value;
  if (digits >= 0) return DecimalRescale(value, static_cast<int>(digits));
  // To tens, hundreds and so on: move the point, round there, and move it back.
  if (value.scale() - digits > kMaxDecimalDigits) return Value::Decimal(0, 0);
  const Value moved =
      Value::Decimal(value.AsDecimal(), static_cast<uint8_t>(value.scale() - digits));
  SLATE_ASSIGN_OR_RETURN(const Value rounded, DecimalRescale(moved, 0));
  SLATE_ASSIGN_OR_RETURN(const Value scaled, DecimalRescale(rounded, static_cast<int>(-digits)));
  return Value::Decimal(scaled.AsDecimal(), 0);
}

Result<Value> Round(const Value& value, int64_t digits) {
  if (value.type() == TypeId::kDecimal) return RoundDecimal(value, digits);
  if (!IsFloating(value.type())) {
    SLATE_ASSIGN_OR_RETURN(const int64_t number, value.GetBigInt());
    if (digits >= 0) return Value::BigInt(number);
    if (digits < -18) return Value::BigInt(0);
    int64_t unit = 1;
    for (int64_t i = digits; i < 0; ++i) unit *= 10;
    const int64_t rest = number % unit;
    int64_t result = number - rest;
    const bool away = rest >= unit / 2 || rest <= -(unit / 2);
    if (away && __builtin_add_overflow(result, rest < 0 ? -unit : unit, &result)) {
      return Status::OutOfRange("ROUND result out of range");
    }
    return Value::BigInt(result);
  }
  SLATE_ASSIGN_OR_RETURN(const double number, value.GetDouble());
  if (digits > 300) return Value::Double(number);
  if (digits < -308) return Value::Double(0);
  const double scale = std::pow(10.0, static_cast<double>(digits < 0 ? -digits : digits));
  if (digits < 0) return Value::Double(std::round(number / scale) * scale);
  const double scaled = number * scale;
  // Too large to have that many decimals, so it is already as round as it gets.
  if (!std::isfinite(scaled)) return Value::Double(number);
  return Value::Double(std::round(scaled) / scale);
}

Result<Value> DatePart(ScalarFunction part, const Value& value) {
  SLATE_ASSIGN_OR_RETURN(const Value date, CastValue(value, TypeId::kDate));
  const std::chrono::year_month_day day{
      std::chrono::sys_days{std::chrono::days{date.AsInteger()}}};
  switch (part) {
    case ScalarFunction::kYear:  return Value::BigInt(static_cast<int>(day.year()));
    case ScalarFunction::kMonth: return Value::BigInt(static_cast<unsigned>(day.month()));
    default:                     return Value::BigInt(static_cast<unsigned>(day.day()));
  }
}

Result<Value> Substring(std::string_view text, const std::vector<Value>& arguments,
                        const EvalContext& context) {
  // Positions count from 1, and the range may start before the string: the part
  // of it that lies outside is simply empty.
  SLATE_ASSIGN_OR_RETURN(int64_t start, arguments[1].GetBigInt());
  int64_t end = std::numeric_limits<int64_t>::max();
  if (arguments.size() == 3) {
    SLATE_ASSIGN_OR_RETURN(const int64_t length, arguments[2].GetBigInt());
    if (length < 0) return Status::InvalidArgument("SUBSTR length cannot be negative");
    if (__builtin_add_overflow(start, length, &end)) end = std::numeric_limits<int64_t>::max();
  }
  if (start < 1) start = 1;
  if (end <= start) return OwnString("", context);
  const std::string_view rest = text.substr(Utf8Offset(text, static_cast<size_t>(start - 1)));
  return OwnString(
      std::string{rest.substr(0, Utf8Offset(rest, static_cast<size_t>(end - start)))}, context);
}

}  // namespace

Result<Value> EvaluateFunction(const BoundFunction* function, const EvalContext& context) {
  // The two that do not evaluate, or do not mind, every argument.
  if (function->function == ScalarFunction::kCoalesce) {
    for (const BoundExpr* argument : function->arguments) {
      SLATE_ASSIGN_OR_RETURN(const Value value, ExpressionEvaluator::Evaluate(argument, context));
      if (!value.IsNull()) return value;
    }
    return Value::Null(function->type);
  }
  if (function->function == ScalarFunction::kNullIf) {
    SLATE_ASSIGN_OR_RETURN(const Value value,
                           ExpressionEvaluator::Evaluate(function->arguments[0], context));
    SLATE_ASSIGN_OR_RETURN(const Value other,
                           ExpressionEvaluator::Evaluate(function->arguments[1], context));
    const bool equal =
        ExpressionEvaluator::CompareValues(BinaryOp::kEquals, value, other) == Trilean::kTrue;
    return equal ? Value::Null(function->type) : value;
  }

  std::vector<Value> arguments;
  for (const BoundExpr* argument : function->arguments) {
    SLATE_ASSIGN_OR_RETURN(const Value value, ExpressionEvaluator::Evaluate(argument, context));
    if (value.IsNull()) return Value::Null(function->type);
    arguments.push_back(value);
  }
  const Value& first = arguments[0];

  // The binder checks argument types too, but it cannot see a parameter's.
  const auto need_string = [&](const Value& value) {
    return IsVariableLength(value.type())
               ? Status::Ok()
               : Status::TypeMismatch(std::string{ScalarFunctionName(function->function)} +
                                      " needs a string, got " + TypeName(value.type()));
  };
  const auto need_number = [&](const Value& value) {
    return IsNumeric(value.type())
               ? Status::Ok()
               : Status::TypeMismatch(std::string{ScalarFunctionName(function->function)} +
                                      " needs a number, got " + TypeName(value.type()));
  };

  switch (function->function) {
    case ScalarFunction::kCast:
      return Cast(first, function, context);
    case ScalarFunction::kUpper:
    case ScalarFunction::kLower:
      SLATE_RETURN_IF_ERROR(need_string(first));
      return OwnString(MapCase(first.AsString(), function->function == ScalarFunction::kUpper),
                       context);
    case ScalarFunction::kLength:
      SLATE_RETURN_IF_ERROR(need_string(first));
      return Value::BigInt(static_cast<int64_t>(first.type() == TypeId::kBlob
                                                    ? first.AsString().size()
                                                    : Utf8Count(first.AsString())));
    case ScalarFunction::kSubstr:
      SLATE_RETURN_IF_ERROR(need_string(first));
      return Substring(first.AsString(), arguments, context);
    case ScalarFunction::kTrim: {
      SLATE_RETURN_IF_ERROR(need_string(first));
      std::string_view text = first.AsString();
      while (!text.empty() && text.front() == ' ') text.remove_prefix(1);
      while (!text.empty() && text.back() == ' ') text.remove_suffix(1);
      return OwnString(std::string{text}, context);
    }
    case ScalarFunction::kReplace: {
      for (const Value& argument : arguments) SLATE_RETURN_IF_ERROR(need_string(argument));
      const std::string_view text = first.AsString();
      const std::string_view from = arguments[1].AsString();
      if (from.empty()) return first;
      std::string out;
      size_t at = 0;
      for (size_t found; (found = text.find(from, at)) != std::string_view::npos;
           at = found + from.size()) {
        out.append(text.substr(at, found - at));
        out.append(arguments[2].AsString());
      }
      out.append(text.substr(at));
      return OwnString(std::move(out), context);
    }
    case ScalarFunction::kAbs: {
      SLATE_RETURN_IF_ERROR(need_number(first));
      if (IsFloating(first.type())) {
        SLATE_ASSIGN_OR_RETURN(const double number, first.GetDouble());
        return Value::Double(std::fabs(number));
      }
      if (first.type() == TypeId::kDecimal) {
        return first.AsDecimal() < 0 ? DecimalNegate(first) : first;
      }
      SLATE_ASSIGN_OR_RETURN(const int64_t number, first.GetBigInt());
      if (number == std::numeric_limits<int64_t>::min()) {
        return Status::OutOfRange("ABS result out of range");
      }
      return Value::BigInt(number < 0 ? -number : number);
    }
    case ScalarFunction::kRound: {
      SLATE_RETURN_IF_ERROR(need_number(first));
      int64_t digits = 0;
      if (arguments.size() == 2) {
        SLATE_ASSIGN_OR_RETURN(digits, arguments[1].GetBigInt());
      }
      return Round(first, digits);
    }
    case ScalarFunction::kFloor:
    case ScalarFunction::kCeil: {
      SLATE_RETURN_IF_ERROR(need_number(first));
      if (first.type() == TypeId::kDecimal) {
        return DecimalRescale(first, 0, function->function == ScalarFunction::kFloor
                                            ? DecimalRounding::kDown
                                            : DecimalRounding::kUp);
      }
      if (!IsFloating(first.type())) return CastValue(first, TypeId::kBigInt);
      SLATE_ASSIGN_OR_RETURN(const double number, first.GetDouble());
      return Value::Double(function->function == ScalarFunction::kFloor ? std::floor(number)
                                                                        : std::ceil(number));
    }
    case ScalarFunction::kYear:
    case ScalarFunction::kMonth:
    case ScalarFunction::kDay:
      return DatePart(function->function, first);
    case ScalarFunction::kCoalesce:
    case ScalarFunction::kNullIf:
      break;   // handled above
  }
  return Status{StatusCode::kInternalError, "unhandled function"};
}

}  // namespace slate
