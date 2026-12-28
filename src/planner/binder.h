// The binder: AST + catalog -> logical plan.
//
// This is where SQL stops being text and starts being a question about actual
// tables. Its responsibilities, in order:
//
//   1. scope construction  -- each FROM entry contributes a named scope
//   2. name resolution     -- t.name becomes {table 0, column 2, VARCHAR}
//   3. type checking       -- with explicit casts inserted, so the executor
//                             never has to think about types
//   4. constant folding    -- WHERE 1 = 1 becomes TRUE
//   5. DDL validation      -- duplicate columns, unknown types, absent tables
//   6. star expansion, alias resolution, ORDER BY ordinals
//
// The parser deliberately knows nothing about the catalog, so everything that
// requires knowing whether a table exists happens here and only here.
#pragma once

#include <slate/status.h>

#include "../catalog/catalog.h"
#include "../common/arena.h"
#include "../parser/parser.h"
#include "logical_plan.h"

#include <map>
#include <set>
#include <memory>
#include <string>
#include <vector>

namespace slate {

struct BoundStatement {
  Arena arena;                                // owns every BoundExpr

  // Plans for subqueries appearing in this statement. Held here rather than in
  // the BoundExpr because arena nodes must stay trivially destructible.
  std::vector<std::unique_ptr<LogicalOp>> subquery_plans;
  std::unique_ptr<LogicalOp> plan;
  std::vector<std::string> output_names;      // column headers for a SELECT
  uint32_t parameter_count = 0;
};

class Binder {
 public:
  // `catalog` and the ParseResult must both outlive the returned statement:
  // bound plans hold TableInfo pointers and string views into the SQL.
  static Result<BoundStatement> Bind(const ParseResult& parsed, Catalog* catalog);

  // Forces index selection regardless of cost.
  //
  // For TESTS, which need to exercise index mechanics on tables far too small
  // for an index to win on merit -- a 5-row table fits in one page, so a scan
  // genuinely is cheaper and the cost model rightly says so. Without this, the
  // only way to test an index scan would be to build a table large enough to
  // justify one, making the suite slow, or to weaken the model until it made
  // wrong choices, which is worse.
  static Result<BoundStatement> BindForcingIndexes(const ParseResult& parsed,
                                                   Catalog* catalog);

 private:
  Binder(BoundStatement* out, Catalog* catalog, bool force_indexes = false)
      : out_(out), catalog_(catalog), force_indexes_(force_indexes) {}

  // One entry per table visible in the current FROM clause.
  struct ScopeEntry {
    std::string name;          // alias when present, otherwise the table name
    TableInfo* table = nullptr;
    uint32_t index = 0;

    // Where this table's columns begin in a joined row.
    //
    // A join concatenates its inputs, so the second table's column 0 lives at
    // position (width of the first table). Resolving to a flat offset here
    // means the executor never asks which table a column came from -- it is
    // always just an index.
    column_id_t column_offset = 0;

    // Set when this table is on the nullable side of an outer join, so
    // `t.col IS NULL` can be true for a column declared NOT NULL.
    bool nullable_side = false;
  };

  Result<std::unique_ptr<LogicalOp>> BindStatement(const Statement* statement);
  Result<std::unique_ptr<LogicalOp>> BindSelect(const SelectStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindInsert(const InsertStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindUpdate(const UpdateStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindDelete(const DeleteStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindCreateTable(const CreateTableStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindDropTable(const DropTableStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindCreateIndex(const CreateIndexStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindTransaction(const TransactionStmt* stmt);

  Result<std::unique_ptr<LogicalOp>> BindFrom(const TableRef* ref);

  // Replaces a scan with an index lookup when the predicate allows it.
  //
  // Deliberately narrow: only a conjunction of equalities covering ALL of an
  // index's columns qualifies. A partial-prefix match or a range scan is a
  // real improvement and a separate change; guessing wrong here means a slower
  // plan, so the rule stays one that is easy to verify.
  std::unique_ptr<LogicalOp> TryIndexScan(TableInfo* table, const Expr* predicate);

  // An unbounded index scan chosen purely for the order it emits.
  std::unique_ptr<LogicalOp> TryOrderedIndexScan(TableInfo* table,
                                                 std::span<const OrderByItem> order_by);

  // True when `plan` already emits rows in the requested order, so the Sort
  // above it can be dropped.
  // Every column of `table` that an expression references. Used to decide
  // whether an index covers a query -- which requires knowing about columns in
  // the WHERE and ORDER BY too, not just the select list.
  void CollectReferencedColumns(const Expr* expr, TableInfo* table,
                                std::set<column_id_t>* out) const;

  // Every column a BOUND expression reads.
  //
  // Used for the covering check beneath an aggregate. Working from the bound
  // tree rather than the AST is the safe direction: a bound column reference
  // is already resolved to a position, so nothing can be missed by failing to
  // recognise a syntactic form. Missing one would produce a WRONG ANSWER, not
  // a slow query, which is why this does not re-walk the AST.
  static void CollectBoundColumns(const BoundExpr* expr, std::set<column_id_t>* out);

  [[nodiscard]] bool SortIsRedundant(const LogicalOp* plan,
                                     std::span<const OrderByItem> order_by) const;

  // Collects `column = constant` conjuncts from a predicate.
  void CollectEqualities(const Expr* predicate, TableInfo* table,
                         std::map<column_id_t, const Expr*>* out) const;

  // One side of a range: `column < value`, `column >= value`, and so on.
  struct RangeBound {
    const Expr* value = nullptr;
    bool inclusive = false;
  };
  struct ColumnRange {
    RangeBound lower;
    RangeBound upper;
  };
  void CollectRanges(const Expr* predicate, TableInfo* table,
                     std::map<column_id_t, ColumnRange>* out) const;

  // A range bound found in a predicate: `column < value` and friends.

  Result<BoundExpr*> BindExpr(const Expr* expr);
  Result<BoundExpr*> BindColumnRef(const ColumnRefExpr* expr);
  Result<BoundExpr*> BindFunctionCall(const FunctionCallExpr* expr);

  // Binds an inner SELECT in a FRESH scope, so its names resolve against its
  // own FROM clause rather than the outer query's. Restoring the outer scope
  // afterwards is what keeps an uncorrelated subquery uncorrelated.
  Result<BoundExpr*> BindSubquery(const SelectStmt* query, SubqueryKind kind,
                                  const Expr* value, bool negated);

  // True when this expression contains an aggregate anywhere inside it.
  [[nodiscard]] static bool ContainsAggregate(const Expr* expr);

  // Is this expression one of the GROUP BY keys? Compared structurally via the
  // printed form, which is exact enough for the expressions SQL allows as keys
  // and far simpler than a hand-written tree comparison.
  [[nodiscard]] bool IsGroupingKey(const Expr* expr) const;

  // Widens both sides to a common type where SQL allows it. Returns kInvalid
  // when the pair has no sensible common type, which is a bind error.
  [[nodiscard]] static TypeId CommonType(TypeId left, TypeId right);
  [[nodiscard]] static bool IsComparisonOp(BinaryOp op);
  [[nodiscard]] static bool IsLogicalOp(BinaryOp op);

  // Evaluates an expression whose operands are all constants. Used for LIMIT
  // and OFFSET, which must be known before execution begins.
  [[nodiscard]] static Result<int64_t> ConstantInteger(const BoundExpr* expr);

  Result<TableInfo*> ResolveTable(std::string_view name);

  // Total columns visible in the current scope.
  [[nodiscard]] size_t ScopeWidth() const;

  // Splits a join condition into equijoin key pairs where possible.
  //
  // Only `left.a = right.b` conjuncts qualify: each side must reference exactly
  // one input, and they must be different inputs. `a.x = a.y` is a filter, not
  // a join key, and treating it as one would build a hash table on a constant.
  void ExtractJoinKeys(const BoundExpr* condition, size_t left_width,
                       std::vector<BoundExpr*>* left_keys,
                       std::vector<BoundExpr*>* right_keys) const;

  // Which side of a join an expression reads: -1 neither, 0 left, 1 right,
  // 2 both.
  [[nodiscard]] static int JoinSideOf(const BoundExpr* expr, size_t left_width);

  template <typename T>
  T* Make(BoundExprType kind, TypeId type) {
    T* node = out_->arena.Make<T>();
    node->kind = kind;
    node->type = type;
    return node;
  }

  BoundStatement* out_;
  Catalog* catalog_;
  bool force_indexes_ = false;
  std::vector<ScopeEntry> scope_;

  // Set while binding a query that groups. When non-null, a bare column
  // reference that is not a grouping key is an ERROR rather than a silent pick
  // of some arbitrary row -- which is the behaviour that makes MySQL's
  // historical default so notorious.
  LogicalAggregate* aggregate_ = nullptr;
  std::vector<std::string> group_key_forms_;
  std::vector<std::string> aggregate_forms_;
  std::vector<TypeId> group_key_types_;

  // Set while binding an aggregate's ARGUMENT. Inside SUM(pay), `pay` is
  // exactly what belongs there -- the grouped-column rule applies to bare
  // columns in the select list, not to aggregate inputs. Without this the
  // binder rejects every aggregate over a non-grouped column, which is most of
  // them.
  bool in_aggregate_argument_ = false;
};

}  // namespace slate
