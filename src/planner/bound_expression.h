// Bound expressions: the AST after names are resolved and types are known.
//
// A DIFFERENT TYPE from the AST's Expr, deliberately. It is tempting to
// annotate the AST in place, but a distinct bound tree means the planner cannot
// accidentally see an unresolved node -- the type system enforces that binding
// actually happened, rather than a comment asking politely.
//
// Arena-allocated like the AST, for the same reason: allocate many, free once.
#pragma once

#include <slate/config.h>
#include <slate/value.h>

#include "../parser/ast/ast.h"

#include <span>
#include <string>

namespace slate {

// Defined in logical_plan.h, which includes this header -- so only a pointer.
struct LogicalOp;

enum class BoundExprType : uint8_t {
  kConstant, kColumnRef, kBinaryOp, kUnaryOp, kIsNull, kBetween, kInList, kCase, kParameter,
  kAggregateRef, kSubquery,
};

struct BoundExpr {
  BoundExprType kind;
  TypeId type = TypeId::kInvalid;   // the type this expression evaluates to
  bool nullable = true;
};

struct BoundConstant : BoundExpr {
  Value value;
};

// A column, resolved to a position rather than a name.
//
// `table_index` is which FROM entry it came from, and `column_index` is the
// ordinal within that table's schema. After binding, nothing downstream ever
// needs to look at a string again -- which is what makes execution a matter of
// array indexing rather than hashing.
struct BoundColumnRef : BoundExpr {
  uint32_t table_index = 0;
  column_id_t column_index = 0;
  std::string_view name;            // retained for EXPLAIN and error messages
};

struct BoundBinaryOp : BoundExpr {
  BinaryOp op;
  BoundExpr* left = nullptr;
  BoundExpr* right = nullptr;
};

struct BoundUnaryOp : BoundExpr {
  UnaryOp op;
  BoundExpr* operand = nullptr;
};

struct BoundIsNull : BoundExpr {
  BoundExpr* operand = nullptr;
  bool negated = false;
};

struct BoundBetween : BoundExpr {
  BoundExpr* value = nullptr;
  BoundExpr* lower = nullptr;
  BoundExpr* upper = nullptr;
  bool negated = false;
};

struct BoundInList : BoundExpr {
  BoundExpr* value = nullptr;
  std::span<BoundExpr*> items;
  bool negated = false;
};

struct BoundCase : BoundExpr {
  struct Branch {
    BoundExpr* when;
    BoundExpr* then;
  };
  BoundExpr* operand = nullptr;
  std::span<Branch> branches;
  BoundExpr* else_result = nullptr;
};

enum class AggregateKind : uint8_t { kCount, kCountStar, kSum, kAvg, kMin, kMax };
const char* AggregateKindName(AggregateKind kind) noexcept;

// A reference to an aggregate's OUTPUT, not the aggregate itself.
//
// The aggregation operator computes every aggregate for a group and emits one
// row; expressions above it -- the select list, HAVING -- then read those
// results positionally. So `SELECT COUNT(*) + 1` binds to (+ agg#0 1), and the
// select list never re-computes an aggregate.
struct BoundAggregateRef : BoundExpr {
  uint32_t index = 0;
};

enum class SubqueryKind : uint8_t {
  kScalar,   // (SELECT ...) used as a value; at most one row, one column
  kExists,   // EXISTS (SELECT ...)
  kIn,       // x IN (SELECT ...)
};

// A subquery, with its plan already built.
//
// UNCORRELATED ONLY, for now: the inner query does not reference the outer
// row, so it can be evaluated ONCE and its result reused for every row. A
// correlated subquery would have to run per outer row, which is a different
// execution strategy (and the reason correlated subqueries are slow enough to
// be worth rewriting into joins).
//
// The plan is held by shared_ptr because BoundExpr lives in an arena and must
// stay trivially destructible, while a LogicalOp tree owns unique_ptr children.
struct BoundSubquery : BoundExpr {
  SubqueryKind subquery_kind = SubqueryKind::kScalar;
  BoundExpr* value = nullptr;      // the left side of IN
  bool negated = false;
  const LogicalOp* plan = nullptr;  // owned by BoundStatement::subquery_plans
};

struct BoundParameter : BoundExpr {
  uint32_t index = 0;
};

std::string ToSExpression(const BoundExpr* expr);

}  // namespace slate
