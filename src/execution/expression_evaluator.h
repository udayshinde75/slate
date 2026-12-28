// Evaluates a BoundExpr against a row.
//
// THREE-VALUED LOGIC IS THE WHOLE DIFFICULTY. SQL predicates yield TRUE, FALSE
// or UNKNOWN, and UNKNOWN is not FALSE:
//
//   NULL = NULL     -> UNKNOWN, not TRUE
//   NULL <> NULL    -> UNKNOWN, not TRUE
//   TRUE OR UNKNOWN -> TRUE      (OR can short-circuit past ignorance)
//   FALSE AND UNKNOWN -> FALSE   (AND likewise)
//   NOT UNKNOWN     -> UNKNOWN
//
// A WHERE clause keeps a row only when the predicate is TRUE, so UNKNOWN and
// FALSE both reject -- which is why treating UNKNOWN as FALSE *looks* right
// until a NOT appears above it.
#pragma once

#include <slate/status.h>
#include <slate/value.h>

#include "../planner/bound_expression.h"
#include "../storage/tuple/tuple.h"

#include <deque>
#include <map>
#include <span>
#include <string>
#include <vector>

namespace slate {

// A subquery's materialised result.
struct SubqueryResult {
  std::vector<Value> values;             // one per row, single column
  std::vector<std::string> storage;      // owns any strings among them
  bool has_rows = false;
  bool has_null = false;                 // matters for IN and NOT IN
};

// SQL's boolean, which has three values rather than two.
enum class Trilean : uint8_t { kFalse = 0, kTrue = 1, kUnknown = 2 };

Trilean TrileanAnd(Trilean a, Trilean b) noexcept;
Trilean TrileanOr(Trilean a, Trilean b) noexcept;
Trilean TrileanNot(Trilean a) noexcept;

// A row being evaluated. Column references index into it by position, which is
// what binding bought us.
struct EvalContext {
  const Schema* schema = nullptr;

  // The row being evaluated, as materialised values.
  //
  // Deliberately NOT a TupleRef: a tuple's strings point into a buffer pool
  // page, and by the time an expression above a scan runs, that page's pin is
  // long gone. Operators copy values out at the scan and pass them by span
  // thereafter, so nothing here can outlive a latch.
  std::span<const Value> row_values;

  std::span<const Value> parameters;

  // How many leading values in `row_values` are grouping keys. Aggregate
  // references are offset past them.
  size_t group_key_count = 0;

  // Where computed strings live.
  //
  // `||` produces a string that exists nowhere else: not in a page, not in the
  // plan, not in the input row. It needs an owner that outlives the returned
  // Value, and the caller is the only one who knows how long that is -- so the
  // caller supplies it. A deque, not a vector, because every Value borrows and
  // reallocation would invalidate those views (see BUG-multirow-varchar.md).
  std::deque<std::string>* string_arena = nullptr;

  // Results of the statement's subqueries, keyed by plan pointer.
  //
  // Evaluated ONCE before the main plan runs, because these are uncorrelated:
  // the inner query does not see the outer row, so re-running it per row would
  // produce the same answer at N times the cost. This cache is what makes
  // `WHERE id IN (SELECT ...)` a single extra query rather than one per row.
  const std::map<const void*, SubqueryResult>* subquery_results = nullptr;
};

class ExpressionEvaluator {
 public:
  // Returns the value the expression produces for this row. A NULL result is a
  // Value with IsNull() true, not an error.
  static Result<Value> Evaluate(const BoundExpr* expr, const EvalContext& context);

  // Evaluates a predicate. Convenience for the common case, and the place the
  // "only TRUE passes" rule lives.
  static Result<Trilean> EvaluatePredicate(const BoundExpr* expr, const EvalContext& context);
  static bool Passes(Trilean value) noexcept { return value == Trilean::kTrue; }

  // Compares two values under SQL semantics. Returns UNKNOWN if either is NULL.
  static Trilean CompareValues(BinaryOp op, const Value& left, const Value& right);

  // SQL LIKE: `%` matches any sequence, `_` matches exactly one character.
  //
  // Iterative with backtracking rather than recursive: a pattern of many `%`
  // against a long string is a classic stack-overflow and quadratic-blowup
  // vector, and `WHERE name LIKE '%a%a%a%a%a%'` is something a user can type.
  [[nodiscard]] static bool MatchesLike(std::string_view text, std::string_view pattern);
};

}  // namespace slate
