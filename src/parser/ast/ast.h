// The abstract syntax tree.
//
// ALLOCATION: every node comes from an Arena owned by the ParseResult. ASTs are
// allocate-many / free-all-at-once, which is the textbook arena case -- it is
// several times faster to build, node pointers are plain `T*` with no refcount
// traffic, and teardown is a handful of deallocations.
//
// The cost is that nodes must be trivially destructible, which is why lists are
// arena-allocated spans rather than std::vector members. Arena::Make static_asserts
// this, so a node that violates it fails to compile rather than leaking.
//
// The AST is PURE SYNTAX. `SELECT nosuchcolumn FROM nosuchtable` parses
// perfectly; deciding it is meaningless belongs to the binder, which has the
// catalog. Keeping that line sharp is what lets the parser be a total function
// from text to tree.
#pragma once

#include <slate/value.h>

#include "../token.h"

#include <span>
#include <string_view>

namespace slate {

enum class NodeType : uint8_t {
  // Expressions
  kLiteral, kColumnRef, kStar, kParameter,
  kBinaryOp, kUnaryOp, kIsNull, kBetween, kInList, kCase, kCast, kFunctionCall,
  kSubquery, kExists, kInSubquery,
  // Statements
  kSelectStmt, kInsertStmt, kUpdateStmt, kDeleteStmt,
  kCreateTableStmt, kDropTableStmt, kCreateIndexStmt, kTransactionStmt, kExplainStmt,
  // Fragments
  kTableRef, kJoinRef,
};

struct SourceLocation {
  uint32_t line = 1;
  uint32_t column = 1;
};

struct Node {
  NodeType type;
  SourceLocation loc;
};

// --- expressions ----------------------------------------------------------

struct Expr : Node {};

struct LiteralExpr : Expr {
  Value value;                 // borrows from the SQL buffer for strings
};

struct ColumnRefExpr : Expr {
  std::string_view table;      // empty when unqualified
  std::string_view column;
};

struct StarExpr : Expr {
  std::string_view table;      // for `t.*`; empty for bare `*`
};

struct ParameterExpr : Expr {
  uint32_t index = 0;          // 1-based, in order of appearance
};

enum class BinaryOp : uint8_t {
  kAdd, kSubtract, kMultiply, kDivide, kModulo, kConcat,
  kEquals, kNotEquals, kLess, kLessEqual, kGreater, kGreaterEqual,
  kAnd, kOr, kLike,
};
const char* BinaryOpName(BinaryOp op) noexcept;

struct BinaryOpExpr : Expr {
  BinaryOp op;
  Expr* left = nullptr;
  Expr* right = nullptr;
};

enum class UnaryOp : uint8_t { kNegate, kNot };
const char* UnaryOpName(UnaryOp op) noexcept;

struct UnaryOpExpr : Expr {
  UnaryOp op;
  Expr* operand = nullptr;
};

struct IsNullExpr : Expr {
  Expr* operand = nullptr;
  bool negated = false;        // IS NOT NULL
};

struct BetweenExpr : Expr {
  Expr* value = nullptr;
  Expr* lower = nullptr;
  Expr* upper = nullptr;
  bool negated = false;
};

struct InListExpr : Expr {
  Expr* value = nullptr;
  std::span<Expr*> items;
  bool negated = false;
};

struct CaseExpr : Expr {
  struct Branch {
    Expr* when;
    Expr* then;
  };
  Expr* operand = nullptr;     // CASE x WHEN ...; null for CASE WHEN ...
  std::span<Branch> branches;
  Expr* else_result = nullptr;
};

// COUNT(x), SUM(x), COUNT(*), ...
//
// The parser does not know which names are aggregates -- that is the binder's
// business, and keeping the parser catalog-free is what makes it fuzzable. It
// records a call and moves on.
struct FunctionCallExpr : Expr {
  std::string_view name;
  std::span<Expr*> arguments;
  bool star = false;        // COUNT(*)
  bool distinct = false;    // COUNT(DISTINCT x)
};

struct SelectStmt;

// A SELECT used as an expression.
//
// Three shapes, kept as distinct node types because they have different
// cardinality rules and the binder must enforce them:
//
//   kSubquery    scalar: must yield at most ONE row and ONE column
//   kExists      EXISTS (SELECT ...): truth of "any row at all"
//   kInSubquery  x IN (SELECT ...): membership, one column
struct SubqueryExpr : Expr {
  SelectStmt* query = nullptr;
};

struct ExistsExpr : Expr {
  SelectStmt* query = nullptr;
  bool negated = false;
};

struct InSubqueryExpr : Expr {
  Expr* value = nullptr;
  SelectStmt* query = nullptr;
  bool negated = false;
};

struct CastExpr : Expr {
  Expr* operand = nullptr;
  TypeId target = TypeId::kInvalid;
  uint32_t length = 0;
};

// --- FROM clause ----------------------------------------------------------

struct TableRef : Node {};

struct BaseTableRef : TableRef {
  std::string_view table;
  std::string_view alias;      // empty when none
};

enum class JoinType : uint8_t { kInner, kLeft, kRight, kFull, kCross };
const char* JoinTypeName(JoinType type) noexcept;

struct JoinRef : TableRef {
  JoinType join_type = JoinType::kInner;
  TableRef* left = nullptr;
  TableRef* right = nullptr;
  Expr* condition = nullptr;   // null for CROSS JOIN
};

// --- statements -----------------------------------------------------------

struct Statement : Node {};

struct SelectItem {
  Expr* expr = nullptr;
  std::string_view alias;
};

struct OrderByItem {
  Expr* expr = nullptr;
  bool descending = false;
  bool nulls_first = true;
};

struct SelectStmt : Statement {
  std::span<SelectItem> select_list;
  bool distinct = false;
  TableRef* from = nullptr;             // null for `SELECT 1`
  Expr* where = nullptr;
  std::span<Expr*> group_by;
  Expr* having = nullptr;
  std::span<OrderByItem> order_by;
  Expr* limit = nullptr;
  Expr* offset = nullptr;
};

struct InsertStmt : Statement {
  std::string_view table;
  std::span<std::string_view> columns;  // empty means all, in schema order
  std::span<std::span<Expr*>> rows;     // VALUES (..), (..)
  SelectStmt* source = nullptr;         // INSERT ... SELECT
};

struct UpdateStmt : Statement {
  struct Assignment {
    std::string_view column;
    Expr* value;
  };
  std::string_view table;
  std::span<Assignment> assignments;
  Expr* where = nullptr;
};

struct DeleteStmt : Statement {
  std::string_view table;
  Expr* where = nullptr;
};

struct ColumnDef {
  std::string_view name;
  TypeId type = TypeId::kInvalid;
  uint32_t length = 0;
  bool nullable = true;
  bool primary_key = false;
  bool unique = false;
  Expr* default_value = nullptr;
};

struct CreateTableStmt : Statement {
  std::string_view table;
  std::span<ColumnDef> columns;
  std::span<std::string_view> primary_key;   // table-level PRIMARY KEY (a, b)
  bool if_not_exists = false;
};

struct DropTableStmt : Statement {
  std::string_view table;
  bool if_exists = false;
};

struct CreateIndexStmt : Statement {
  std::string_view index;
  std::string_view table;
  std::span<std::string_view> columns;
  bool unique = false;
};

enum class TransactionAction : uint8_t { kBegin, kCommit, kRollback };

struct TransactionStmt : Statement {
  TransactionAction action = TransactionAction::kBegin;
};

struct ExplainStmt : Statement {
  Statement* statement = nullptr;
  bool analyze = false;
};

}  // namespace slate
