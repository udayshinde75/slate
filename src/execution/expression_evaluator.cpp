#include "expression_evaluator.h"

#include "../common/decimal.h"
#include "../common/macros.h"
#include "../common/stack_guard.h"
#include "../common/utf8.h"
#include "../common/value_cast.h"
#include "scalar_function.h"

#include <cmath>
#include <limits>
#include <optional>
#include <string>

namespace slate {
namespace {

Trilean FromBool(bool value) { return value ? Trilean::kTrue : Trilean::kFalse; }

Trilean ToTrilean(const Value& value) {
  if (value.IsNull()) return Trilean::kUnknown;
  if (value.type() != TypeId::kBoolean) return Trilean::kUnknown;
  return FromBool(value.AsBoolean());
}

Value FromTrilean(Trilean value) {
  return value == Trilean::kUnknown ? Value::Null(TypeId::kBoolean)
                                    : Value::Boolean(value == Trilean::kTrue);
}

// Both sides as doubles, for mixed-type numeric comparison and arithmetic.
bool AsDouble(const Value& value, double* out) {
  switch (value.type()) {
    case TypeId::kInteger: *out = static_cast<double>(value.AsInteger()); return true;
    case TypeId::kBigInt:  *out = static_cast<double>(value.AsBigInt()); return true;
    case TypeId::kFloat:   *out = static_cast<double>(value.AsFloat()); return true;
    case TypeId::kDouble:  *out = value.AsDouble(); return true;
    case TypeId::kDecimal: *out = DecimalToDouble(value); return true;
    default: return false;
  }
}

Result<Value> DecimalArithmetic(BinaryOp op, const Value& left, const Value& right) {
  SLATE_ASSIGN_OR_RETURN(const Value a, CastValue(left, TypeId::kDecimal));
  SLATE_ASSIGN_OR_RETURN(const Value b, CastValue(right, TypeId::kDecimal));
  switch (op) {
    case BinaryOp::kAdd:      return DecimalAdd(a, b);
    case BinaryOp::kSubtract: return DecimalSubtract(a, b);
    case BinaryOp::kMultiply: return DecimalMultiply(a, b);
    case BinaryOp::kDivide:   return DecimalDivide(a, b);
    case BinaryOp::kModulo:   return DecimalModulo(a, b);
    default: return Status{StatusCode::kInternalError, "unhandled binary operator"};
  }
}

// In integers throughout. Going through double would lose every digit past 2^53,
// and an overflow would come back as a plausible number instead of an error.
Result<Value> IntegerArithmetic(BinaryOp op, const Value& left, const Value& right, TypeId type) {
  SLATE_ASSIGN_OR_RETURN(const int64_t a, left.GetBigInt());
  SLATE_ASSIGN_OR_RETURN(const int64_t b, right.GetBigInt());
  int64_t result = 0;
  bool overflow = false;
  switch (op) {
    case BinaryOp::kAdd:      overflow = __builtin_add_overflow(a, b, &result); break;
    case BinaryOp::kSubtract: overflow = __builtin_sub_overflow(a, b, &result); break;
    case BinaryOp::kMultiply: overflow = __builtin_mul_overflow(a, b, &result); break;
    case BinaryOp::kDivide:
      if (b == 0) return Status{StatusCode::kDivideByZero, "division by zero"};
      // The one quotient that does not fit, and the CPU traps on it.
      overflow = b == -1 && a == std::numeric_limits<int64_t>::min();
      if (!overflow) result = a / b;
      break;
    case BinaryOp::kModulo:
      if (b == 0) return Status{StatusCode::kDivideByZero, "modulo by zero"};
      result = b == -1 ? 0 : a % b;
      break;
    default:
      return Status{StatusCode::kInternalError, "unhandled binary operator"};
  }
  if (overflow) return Status::OutOfRange("BIGINT out of range");
  return type == TypeId::kInteger ? CastValue(Value::BigInt(result), type)
                                  : Result<Value>{Value::BigInt(result)};
}

// DATE plus or minus days, and the days between two dates.
Result<Value> DateArithmetic(BinaryOp op, const Value& left, const Value& right) {
  const bool dates = left.type() == TypeId::kDate && right.type() == TypeId::kDate;
  const bool days = IsIntegral(left.type() == TypeId::kDate ? right.type() : left.type());
  if (dates ? op != BinaryOp::kSubtract
            : !days || !(op == BinaryOp::kAdd ||
                         (op == BinaryOp::kSubtract && left.type() == TypeId::kDate))) {
    return Status::TypeMismatch("only DATE + days, DATE - days and DATE - DATE are defined");
  }
  SLATE_ASSIGN_OR_RETURN(const int64_t a, left.GetBigInt());
  SLATE_ASSIGN_OR_RETURN(const int64_t b, right.GetBigInt());
  int64_t result = 0;
  if (op == BinaryOp::kAdd ? __builtin_add_overflow(a, b, &result)
                           : __builtin_sub_overflow(a, b, &result)) {
    return Status::OutOfRange("DATE out of range");
  }
  if (dates) return Value::BigInt(result);
  // Years 0000 to 9999, which is what can be written and read back.
  if (result < -719528 || result > 2932896) return Status::OutOfRange("DATE out of range");
  return Value::Date(static_cast<int32_t>(result));
}

}  // namespace

Trilean TrileanAnd(Trilean a, Trilean b) noexcept {
  // FALSE dominates: FALSE AND UNKNOWN is FALSE, because no value of the
  // unknown side could make the conjunction true.
  if (a == Trilean::kFalse || b == Trilean::kFalse) return Trilean::kFalse;
  if (a == Trilean::kUnknown || b == Trilean::kUnknown) return Trilean::kUnknown;
  return Trilean::kTrue;
}

Trilean TrileanOr(Trilean a, Trilean b) noexcept {
  // TRUE dominates, for the mirror-image reason.
  if (a == Trilean::kTrue || b == Trilean::kTrue) return Trilean::kTrue;
  if (a == Trilean::kUnknown || b == Trilean::kUnknown) return Trilean::kUnknown;
  return Trilean::kFalse;
}

Trilean TrileanNot(Trilean a) noexcept {
  switch (a) {
    case Trilean::kTrue:    return Trilean::kFalse;
    case Trilean::kFalse:   return Trilean::kTrue;
    case Trilean::kUnknown: return Trilean::kUnknown;   // NOT UNKNOWN is still UNKNOWN
  }
  return Trilean::kUnknown;
}

bool ExpressionEvaluator::MatchesLike(std::string_view text, std::string_view pattern) {
  // Greedy matching with a single backtrack point.
  //
  // Each `%` records where it was, and a later mismatch rewinds to just after
  // the last one rather than re-exploring every split. That makes the whole
  // match linear in practice, where naive recursion is exponential on patterns
  // like '%a%a%a%a%'.
  size_t t = 0;
  size_t p = 0;
  size_t star_pattern = std::string_view::npos;
  size_t star_text = 0;

  while (t < text.size()) {
    // `%` first: it is a wildcard even where the text itself holds a '%'.
    if (p < pattern.size() && pattern[p] == '%') {
      // Remember this `%` and try matching it against nothing first.
      star_pattern = p;
      star_text = t;
      ++p;
    } else if (p < pattern.size() && pattern[p] == '_') {
      t += Utf8Length(text, t);   // one character, however many bytes
      ++p;
    } else if (p < pattern.size() && pattern[p] == text[t]) {
      ++t;
      ++p;
    } else if (star_pattern != std::string_view::npos) {
      // Mismatch: let the last `%` swallow one more character and retry.
      p = star_pattern + 1;
      star_text += Utf8Length(text, star_text);
      t = star_text;
    } else {
      return false;
    }
  }
  // Trailing `%` match the empty remainder; anything else does not.
  while (p < pattern.size() && pattern[p] == '%') ++p;
  return p == pattern.size();
}

Trilean ExpressionEvaluator::CompareValues(BinaryOp op, const Value& left, const Value& right) {
  // Any NULL operand makes the comparison UNKNOWN. This is the rule that makes
  // `WHERE x = NULL` match nothing, however many NULLs are in the column.
  if (left.IsNull() || right.IsNull()) return Trilean::kUnknown;

  // The binder rejects incomparable pairs, so no answer here means a NaN.
  const std::optional<int> compared = left.Compare(right);
  if (!compared.has_value()) return Trilean::kUnknown;
  const int cmp = *compared;

  switch (op) {
    case BinaryOp::kEquals:       return FromBool(cmp == 0);
    case BinaryOp::kNotEquals:    return FromBool(cmp != 0);
    case BinaryOp::kLess:         return FromBool(cmp < 0);
    case BinaryOp::kLessEqual:    return FromBool(cmp <= 0);
    case BinaryOp::kGreater:      return FromBool(cmp > 0);
    case BinaryOp::kGreaterEqual: return FromBool(cmp >= 0);
    default:                      return Trilean::kUnknown;
  }
}

Result<Trilean> ExpressionEvaluator::EvaluatePredicate(const BoundExpr* expr,
                                                       const EvalContext& context) {
  SLATE_ASSIGN_OR_RETURN(const Value value, Evaluate(expr, context));
  return ToTrilean(value);
}

Result<Value> ExpressionEvaluator::Evaluate(const BoundExpr* expr, const EvalContext& context) {
  if (StackIsLow()) {
    return Status{StatusCode::kInvalidArgument, "the expression is nested too deeply"};
  }
  SLATE_CHECK(expr != nullptr, "cannot evaluate a null expression");

  switch (expr->kind) {
    case BoundExprType::kConstant:
      return static_cast<const BoundConstant*>(expr)->value;

    case BoundExprType::kColumnRef: {
      const auto* column = static_cast<const BoundColumnRef*>(expr);
      if (column->column_index >= context.row_values.size()) {
        return Status{StatusCode::kInternalError,
                      "column " + std::to_string(column->column_index) +
                          " is out of range for a row of " +
                          std::to_string(context.row_values.size())};
      }
      return context.row_values[column->column_index];
    }

    case BoundExprType::kAggregateRef: {
      // Above the aggregate, a row is [group keys..., aggregate results...], so
      // an aggregate reference is a position past the keys.
      const auto* reference = static_cast<const BoundAggregateRef*>(expr);
      const size_t position = context.group_key_count + reference->index;
      if (position >= context.row_values.size()) {
        return Status{StatusCode::kInternalError,
                      "aggregate " + std::to_string(reference->index) +
                          " is out of range for a row of " +
                          std::to_string(context.row_values.size())};
      }
      return context.row_values[position];
    }

    case BoundExprType::kSubquery: {
      const auto* subquery = static_cast<const BoundSubquery*>(expr);
      if (context.subqueries == nullptr) {
        return Status{StatusCode::kInternalError, "nothing was supplied to run subqueries"};
      }
      Value value;
      if (subquery->subquery_kind == SubqueryKind::kIn) {
        SLATE_ASSIGN_OR_RETURN(value, Evaluate(subquery->value, context));
      }
      SLATE_ASSIGN_OR_RETURN(const SubqueryResult* const found,
                             context.subqueries->Get(subquery, context));
      const SubqueryResult& result = *found;

      switch (subquery->subquery_kind) {
        case SubqueryKind::kExists:
          return Value::Boolean(subquery->negated ? !result.has_rows : result.has_rows);

        case SubqueryKind::kScalar: {
          // Over no rows it is NULL, not an error. Over several it IS an error,
          // which running it has already reported.
          if (result.values.empty()) return Value::Null(subquery->type);
          const Value& only = result.values.front();
          if (only.IsNull() || !IsVariableLength(only.type()) ||
              context.string_arena == nullptr) {
            return only;
          }
          // The result can be discarded before the row that uses it.
          context.string_arena->emplace_back(only.AsString());
          return Value::Varchar(context.string_arena->back());
        }

        case SubqueryKind::kIn: {
          // Over no rows even NULL is not in it: there is nothing to compare with.
          if (!result.has_rows) return Value::Boolean(subquery->negated);
          if (value.IsNull()) return Value::Null(TypeId::kBoolean);

          std::string key;
          AppendHashKey(value, &key);
          const bool found_match = result.keys.contains(key);
          // The NULL rule, same as IN (list): a NULL in the result set means a
          // non-match is UNKNOWN rather than FALSE, because the NULL might have
          // been the match. So `x NOT IN (SELECT ...)` returns nothing when the
          // subquery yields any NULL -- the single most surprising thing about
          // NOT IN, and a common source of silently empty results.
          Trilean verdict = found_match ? Trilean::kTrue
                                        : (result.has_null ? Trilean::kUnknown
                                                           : Trilean::kFalse);
          if (subquery->negated) verdict = TrileanNot(verdict);
          return verdict == Trilean::kUnknown ? Value::Null(TypeId::kBoolean)
                                              : Value::Boolean(verdict == Trilean::kTrue);
        }
      }
      return Status{StatusCode::kInternalError, "unhandled subquery kind"};
    }

    case BoundExprType::kParameter: {
      const auto* parameter = static_cast<const BoundParameter*>(expr);
      if (parameter->index == 0 || parameter->index > context.parameters.size()) {
        return Status{StatusCode::kInvalidArgument,
                      "parameter ?" + std::to_string(parameter->index) + " was not supplied"};
      }
      return context.parameters[parameter->index - 1];
    }

    case BoundExprType::kBinaryOp: {
      const auto* binary = static_cast<const BoundBinaryOp*>(expr);

      // AND and OR short-circuit, which matters for more than speed: it is what
      // lets `WHERE x IS NOT NULL AND f(x)` avoid evaluating f on a NULL.
      if (binary->op == BinaryOp::kAnd || binary->op == BinaryOp::kOr) {
        SLATE_ASSIGN_OR_RETURN(const Value left_value, Evaluate(binary->left, context));
        const Trilean left = ToTrilean(left_value);
        if (binary->op == BinaryOp::kAnd && left == Trilean::kFalse) {
          return Value::Boolean(false);
        }
        if (binary->op == BinaryOp::kOr && left == Trilean::kTrue) {
          return Value::Boolean(true);
        }
        SLATE_ASSIGN_OR_RETURN(const Value right_value, Evaluate(binary->right, context));
        const Trilean right = ToTrilean(right_value);
        return FromTrilean(binary->op == BinaryOp::kAnd ? TrileanAnd(left, right)
                                                        : TrileanOr(left, right));
      }

      SLATE_ASSIGN_OR_RETURN(const Value left, Evaluate(binary->left, context));
      SLATE_ASSIGN_OR_RETURN(const Value right, Evaluate(binary->right, context));

      switch (binary->op) {
        case BinaryOp::kEquals:
        case BinaryOp::kNotEquals:
        case BinaryOp::kLess:
        case BinaryOp::kLessEqual:
        case BinaryOp::kGreater:
        case BinaryOp::kGreaterEqual:
          return FromTrilean(CompareValues(binary->op, left, right));

        case BinaryOp::kLike: {
          if (left.IsNull() || right.IsNull()) return Value::Null(TypeId::kBoolean);
          // The binder checks this too, but it cannot see a parameter's type.
          if (!IsVariableLength(left.type()) || !IsVariableLength(right.type())) {
            return Status::TypeMismatch("LIKE needs strings");
          }
          return Value::Boolean(MatchesLike(left.AsString(), right.AsString()));
        }

        case BinaryOp::kConcat: {
          // NULL || anything is NULL, per the standard. Treating it as an empty
          // string is a common and wrong shortcut -- it silently turns a missing
          // value into a present one.
          if (left.IsNull() || right.IsNull()) return Value::Null(TypeId::kVarchar);
          if (!IsVariableLength(left.type()) || !IsVariableLength(right.type())) {
            return Status::TypeMismatch("|| needs strings");
          }
          if (context.string_arena == nullptr) {
            return Status{StatusCode::kInternalError,
                          "|| needs a string arena; the caller did not supply one"};
          }
          context.string_arena->emplace_back();
          std::string& result = context.string_arena->back();
          result.reserve(left.AsString().size() + right.AsString().size());
          result.append(left.AsString());
          result.append(right.AsString());
          return Value::Varchar(result);
        }

        default: {
          // Arithmetic. NULL propagates rather than erroring.
          if (left.IsNull() || right.IsNull()) return Value::Null(expr->type);
          if (left.type() == TypeId::kDate || right.type() == TypeId::kDate) {
            return DateArithmetic(binary->op, left, right);
          }
          // The values' types, and the expression's too: CASE ... THEN 1.5 ELSE 5
          // is a DECIMAL even where it yields the 5. A parameter's type is known
          // only now.
          if (IsNumeric(left.type()) && IsNumeric(right.type()) && !IsFloating(left.type()) &&
              !IsFloating(right.type()) && !IsFloating(expr->type)) {
            return IsIntegral(left.type()) && IsIntegral(right.type()) &&
                           expr->type != TypeId::kDecimal
                       ? IntegerArithmetic(binary->op, left, right, expr->type)
                       : DecimalArithmetic(binary->op, left, right);
          }
          double a = 0;
          double b = 0;
          if (!AsDouble(left, &a) || !AsDouble(right, &b)) {
            return Status{StatusCode::kInternalError, "arithmetic on a non-numeric value"};
          }
          double result = 0;
          switch (binary->op) {
            case BinaryOp::kAdd:      result = a + b; break;
            case BinaryOp::kSubtract: result = a - b; break;
            case BinaryOp::kMultiply: result = a * b; break;
            case BinaryOp::kDivide:
              // Division by zero is an ERROR in SQL, not infinity or NULL.
              if (b == 0) return Status{StatusCode::kDivideByZero, "division by zero"};
              result = a / b;
              break;
            case BinaryOp::kModulo:
              if (b == 0) return Status{StatusCode::kDivideByZero, "modulo by zero"};
              result = std::fmod(a, b);
              break;
            default:
              return Status{StatusCode::kInternalError, "unhandled binary operator"};
          }
          if (std::isinf(result) && !std::isinf(a) && !std::isinf(b)) {
            return Status::OutOfRange("DOUBLE out of range");
          }
          return Value::Double(result);
        }
      }
    }

    case BoundExprType::kUnaryOp: {
      const auto* unary = static_cast<const BoundUnaryOp*>(expr);
      SLATE_ASSIGN_OR_RETURN(const Value operand, Evaluate(unary->operand, context));
      if (unary->op == UnaryOp::kNot) return FromTrilean(TrileanNot(ToTrilean(operand)));
      if (operand.IsNull()) return Value::Null(expr->type);
      if (operand.type() == TypeId::kDecimal) return DecimalNegate(operand);
      if (IsIntegral(operand.type())) {
        return IntegerArithmetic(BinaryOp::kSubtract, Value::Integer(0), operand, expr->type);
      }
      double value = 0;
      if (!AsDouble(operand, &value)) {
        return Status{StatusCode::kInternalError, "cannot negate a non-numeric value"};
      }
      return Value::Double(-value);
    }

    case BoundExprType::kIsNull: {
      const auto* is_null = static_cast<const BoundIsNull*>(expr);
      SLATE_ASSIGN_OR_RETURN(const Value operand, Evaluate(is_null->operand, context));
      // IS NULL is the one operator that never returns UNKNOWN -- it exists
      // precisely to convert ignorance into a definite answer.
      return Value::Boolean(is_null->negated ? !operand.IsNull() : operand.IsNull());
    }

    case BoundExprType::kBetween: {
      const auto* between = static_cast<const BoundBetween*>(expr);
      SLATE_ASSIGN_OR_RETURN(const Value value, Evaluate(between->value, context));
      SLATE_ASSIGN_OR_RETURN(const Value lower, Evaluate(between->lower, context));
      SLATE_ASSIGN_OR_RETURN(const Value upper, Evaluate(between->upper, context));
      const Trilean in_range =
          TrileanAnd(CompareValues(BinaryOp::kGreaterEqual, value, lower),
                     CompareValues(BinaryOp::kLessEqual, value, upper));
      return FromTrilean(between->negated ? TrileanNot(in_range) : in_range);
    }

    case BoundExprType::kInList: {
      const auto* in_list = static_cast<const BoundInList*>(expr);
      SLATE_ASSIGN_OR_RETURN(const Value value, Evaluate(in_list->value, context));

      // `x IN (1, NULL)` is TRUE when x is 1, and UNKNOWN otherwise -- never
      // FALSE, because the NULL might have been a match. Tracking "saw an
      // unknown" is what gets that right.
      Trilean result = Trilean::kFalse;
      for (const BoundExpr* item : in_list->items) {
        SLATE_ASSIGN_OR_RETURN(const Value candidate, Evaluate(item, context));
        const Trilean equal = CompareValues(BinaryOp::kEquals, value, candidate);
        if (equal == Trilean::kTrue) {
          result = Trilean::kTrue;
          break;
        }
        if (equal == Trilean::kUnknown) result = Trilean::kUnknown;
      }
      return FromTrilean(in_list->negated ? TrileanNot(result) : result);
    }

    case BoundExprType::kOuterRef: {
      const auto* outer = static_cast<const BoundOuterRef*>(expr);
      if (outer->index >= context.outer_values.size()) {
        return Status{StatusCode::kInternalError, "no value for an enclosing query's column"};
      }
      return context.outer_values[outer->index];
    }

    case BoundExprType::kFunction:
      return EvaluateFunction(static_cast<const BoundFunction*>(expr), context);

    case BoundExprType::kCase: {
      const auto* case_expr = static_cast<const BoundCase*>(expr);
      Value operand;
      const bool has_operand = case_expr->operand != nullptr;
      if (has_operand) {
        SLATE_ASSIGN_OR_RETURN(operand, Evaluate(case_expr->operand, context));
      }
      for (const BoundCase::Branch& branch : case_expr->branches) {
        SLATE_ASSIGN_OR_RETURN(const Value when, Evaluate(branch.when, context));
        const Trilean matched = has_operand ? CompareValues(BinaryOp::kEquals, operand, when)
                                            : ToTrilean(when);
        // Only TRUE takes the branch: an UNKNOWN condition falls through, the
        // same rule WHERE uses.
        if (matched == Trilean::kTrue) return Evaluate(branch.then, context);
      }
      if (case_expr->else_result != nullptr) return Evaluate(case_expr->else_result, context);
      return Value::Null(expr->type);   // no branch matched and no ELSE
    }
  }
  return Status{StatusCode::kInternalError, "unhandled expression kind"};
}

}  // namespace slate
