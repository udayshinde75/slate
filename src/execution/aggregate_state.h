// What COUNT, SUM, AVG, MIN and MAX remember while they read values. Shared by
// GROUP BY and by window functions.
#pragma once

#include "../common/decimal.h"
#include "../common/macros.h"
#include "../common/value_cast.h"
#include "executor.h"

#include <limits>
#include <string>

namespace slate {

// Orders two values as ORDER BY ASC does: below 0, 0 or above. NULLs come first,
// as they do in an index, so that an ordered scan and a sort agree.
inline int CompareForSort(const Value& a, const Value& b) {
  if (a.IsNull() || b.IsNull()) {
    return static_cast<int>(b.IsNull()) - static_cast<int>(a.IsNull());
  }
  if (ExpressionEvaluator::CompareValues(BinaryOp::kLess, a, b) == Trilean::kTrue) return -1;
  if (ExpressionEvaluator::CompareValues(BinaryOp::kGreater, a, b) == Trilean::kTrue) return 1;
  return 0;
}

struct AggregateState {
  using Spec = LogicalAggregate::Aggregate;

  uint64_t count = 0;

  // `value` is not NULL: every aggregate but COUNT(*) skips those.
  Status Add(const Spec& spec, const Value& value) {
    ++count;
    switch (spec.kind) {
      case AggregateKind::kCount:
      case AggregateKind::kCountStar:
        return Status::Ok();
      case AggregateKind::kSum:
      case AggregateKind::kAvg:
        if (spec.type == TypeId::kDecimal) {
          SLATE_ASSIGN_OR_RETURN(const Value number, CastValue(value, TypeId::kDecimal));
          SLATE_ASSIGN_OR_RETURN(decimal_sum, DecimalAdd(decimal_sum, number));
        } else if (spec.kind == AggregateKind::kSum && spec.type == TypeId::kBigInt) {
          // Exactly: a double cannot hold every BIGINT.
          SLATE_ASSIGN_OR_RETURN(const int64_t integer, value.GetBigInt());
          integer_sum += integer;
        } else {
          SLATE_ASSIGN_OR_RETURN(const double number, value.GetDouble());
          sum += number;
        }
        return Status::Ok();
      case AggregateKind::kMin:
      case AggregateKind::kMax:
        Offer(spec, value);
        return Status::Ok();
    }
    return Status::Ok();
  }

  // As if every value `other` has seen had been added here.
  Status Merge(const Spec& spec, const AggregateState& other) {
    count += other.count;
    sum += other.sum;
    integer_sum += other.integer_sum;
    if (spec.type == TypeId::kDecimal && spec.kind != AggregateKind::kMin &&
        spec.kind != AggregateKind::kMax) {
      SLATE_ASSIGN_OR_RETURN(decimal_sum, DecimalAdd(decimal_sum, other.decimal_sum));
    }
    if (other.has_extreme) Offer(spec, other.Extreme());
    return Status::Ok();
  }

  // A string in the answer belongs to `row`.
  Result<Value> Finish(const Spec& spec, Row* row) const {
    if (spec.kind == AggregateKind::kCount || spec.kind == AggregateKind::kCountStar) {
      return Value::BigInt(static_cast<int64_t>(count));
    }
    // Over no rows, everything but COUNT is NULL, SUM included.
    if (count == 0) return Value::Null(spec.type);
    if (spec.kind == AggregateKind::kMin || spec.kind == AggregateKind::kMax) {
      return is_text ? row->Own(text) : extreme;
    }
    if (spec.type == TypeId::kDecimal) {
      if (spec.kind == AggregateKind::kSum) return decimal_sum;
      return DecimalDivide(decimal_sum, DecimalFromInteger(static_cast<int64_t>(count)));
    }
    if (spec.kind == AggregateKind::kAvg) {
      return Value::Double(sum / static_cast<double>(count));
    }
    if (spec.type != TypeId::kBigInt) return Value::Double(sum);
    if (integer_sum > std::numeric_limits<int64_t>::max() ||
        integer_sum < std::numeric_limits<int64_t>::min()) {
      return Status::OutOfRange("SUM is out of range for BIGINT");
    }
    return Value::BigInt(static_cast<int64_t>(integer_sum));
  }

 private:
  [[nodiscard]] Value Extreme() const { return is_text ? Value::Varchar(text) : extreme; }

  void Offer(const Spec& spec, const Value& value) {
    const BinaryOp better =
        spec.kind == AggregateKind::kMin ? BinaryOp::kLess : BinaryOp::kGreater;
    if (has_extreme &&
        ExpressionEvaluator::CompareValues(better, value, Extreme()) != Trilean::kTrue) {
      return;
    }
    has_extreme = true;
    is_text = IsVariableLength(value.type());
    if (is_text) {
      text = std::string{value.AsString()};
    } else {
      extreme = value;
    }
  }

  double sum = 0;
  Int128 integer_sum = 0;
  Value decimal_sum = DecimalFromInteger(0);
  // A string is kept apart from the Value that would point at it, so that a state
  // can be copied.
  Value extreme;
  std::string text;
  bool is_text = false;
  bool has_extreme = false;
};

}  // namespace slate
