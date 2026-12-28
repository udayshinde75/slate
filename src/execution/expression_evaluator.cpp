#include "expression_evaluator.h"

#include "../common/macros.h"

#include <cmath>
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
    default: return false;
  }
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
    if (p < pattern.size() && (pattern[p] == '_' || pattern[p] == text[t])) {
      ++t;
      ++p;
    } else if (p < pattern.size() && pattern[p] == '%') {
      // Remember this `%` and try matching it against nothing first.
      star_pattern = p;
      star_text = t;
      ++p;
    } else if (star_pattern != std::string_view::npos) {
      // Mismatch: let the last `%` swallow one more character and retry.
      p = star_pattern + 1;
      ++star_text;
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

  int cmp = 0;
  if (IsVariableLength(left.type()) && IsVariableLength(right.type())) {
    const std::string_view a = left.AsString();
    const std::string_view b = right.AsString();
    cmp = a.compare(b) < 0 ? -1 : (a == b ? 0 : 1);
  } else {
    double a = 0;
    double b = 0;
    if (!AsDouble(left, &a) || !AsDouble(right, &b)) {
      // The binder rejects incomparable pairs, so reaching here means a type
      // the evaluator does not handle rather than a user error.
      return Trilean::kUnknown;
    }
    cmp = a < b ? -1 : (a > b ? 1 : 0);
  }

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
      if (context.subquery_results == nullptr) {
        return Status{StatusCode::kInternalError, "subquery results were not supplied"};
      }
      auto found = context.subquery_results->find(subquery->plan);
      if (found == context.subquery_results->end()) {
        return Status{StatusCode::kInternalError, "no result for this subquery"};
      }
      const SubqueryResult& result = found->second;

      switch (subquery->subquery_kind) {
        case SubqueryKind::kExists:
          return Value::Boolean(subquery->negated ? !result.has_rows : result.has_rows);

        case SubqueryKind::kScalar:
          // A scalar subquery over no rows is NULL, not an error. Over several
          // rows it IS an error, and that is checked when the result is
          // materialised rather than here.
          return result.values.empty() ? Value{} : result.values.front();

        case SubqueryKind::kIn: {
          SLATE_ASSIGN_OR_RETURN(const Value value, Evaluate(subquery->value, context));
          if (value.IsNull()) return Value::Null(TypeId::kBoolean);

          bool found_match = false;
          for (const Value& candidate : result.values) {
            if (CompareValues(BinaryOp::kEquals, value, candidate) == Trilean::kTrue) {
              found_match = true;
              break;
            }
          }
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
          return Value::Boolean(MatchesLike(left.AsString(), right.AsString()));
        }

        case BinaryOp::kConcat: {
          // NULL || anything is NULL, per the standard. Treating it as an empty
          // string is a common and wrong shortcut -- it silently turns a missing
          // value into a present one.
          if (left.IsNull() || right.IsNull()) return Value::Null(TypeId::kVarchar);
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
          // Integer arithmetic stays integral; only a real type promotes.
          if (expr->type == TypeId::kInteger) {
            return Value::Integer(static_cast<int32_t>(result));
          }
          if (expr->type == TypeId::kBigInt) {
            return Value::BigInt(static_cast<int64_t>(result));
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
      double value = 0;
      if (!AsDouble(operand, &value)) {
        return Status{StatusCode::kInternalError, "cannot negate a non-numeric value"};
      }
      if (expr->type == TypeId::kInteger) return Value::Integer(static_cast<int32_t>(-value));
      if (expr->type == TypeId::kBigInt) return Value::BigInt(static_cast<int64_t>(-value));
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
