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
#include <optional>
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
  // Descriptions of queries used as tables. They have columns but no storage.
  std::vector<std::unique_ptr<TableInfo>> derived_tables;
  std::unique_ptr<LogicalOp> plan;
  std::vector<std::string> output_names;      // column headers for a SELECT
  uint32_t parameter_count = 0;
  // What the statement touches, which is what has to be locked before it runs.
  std::set<table_oid_t> tables_read;
  std::set<table_oid_t> tables_written;
  std::set<uint32_t> views_read;
  // For every table the statement can write to, by itself or through a foreign
  // key, the CHECKs its rows must meet.
  std::map<table_oid_t, std::vector<BoundCheck>> checks;
  // The SQL of the views and CHECKs in use. The plan points into it.
  std::vector<std::unique_ptr<ParseResult>> parsed;
  bool explain = false;                       // EXPLAIN: show the plan, do not run it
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

  // An error if some view no longer makes sense. For after a table has changed.
  static Status CheckViews(Catalog* catalog);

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
  // Leaves the result's columns in output_columns_.
  Result<std::unique_ptr<LogicalOp>> BindSelect(const SelectStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindPlainSelect(const SelectStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindSetOperation(const SelectStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindInsert(const InsertStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindUpdate(const UpdateStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindDelete(const DeleteStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindCreateTable(const CreateTableStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindDropTable(const DropTableStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindCreateIndex(const CreateIndexStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindDropIndex(const DropIndexStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindAlterTable(const AlterTableStmt* stmt);
  // A constant that can be stored in the column.
  Result<const BoundExpr*> BindDefault(const ColumnDef& def);
  Result<std::unique_ptr<LogicalOp>> BindTransaction(const TransactionStmt* stmt);

  // --- constraints and views (binder_constraints.cpp) -----------------------
  Result<std::unique_ptr<LogicalOp>> BindCreateView(const CreateViewStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindDropView(const DropViewStmt* stmt);
  Result<std::unique_ptr<LogicalOp>> BindView(const ViewInfo* view, std::string name);
  static Result<BoundStatement> BindViewAlone(const ViewInfo* view, Catalog* catalog);
  // An error if a view reads the table and, unless `name` is empty, mentions it.
  Status CheckNoViewUses(const TableInfo* table, std::string_view name);

  Result<BoundCheck> BindCheck(TableInfo* table, const CheckInfo& check);
  // Adds to the two lists. `own_keys` are the keys of a table being created.
  Status BindConstraints(std::span<const ConstraintDef> definitions, TableInfo* table,
                         const std::vector<LogicalCreateTable::Key>* own_keys,
                         std::vector<CheckInfo>* checks,
                         std::vector<ForeignKeyInfo>* foreign_keys);
  Result<ForeignKeyInfo> BindForeignKey(const ConstraintDef& definition, std::string name,
                                        TableInfo* table,
                                        const std::vector<LogicalCreateTable::Key>* own_keys);
  Status BindAlterConstraints(const AlterTableStmt* stmt, LogicalAlterTable* alter);

  // Records what writing to a table takes: its CHECKs, and the tables its foreign
  // keys make the statement read or change. `columns` are those an UPDATE sets.
  enum class Write : uint8_t { kInsert, kUpdate, kDelete };
  Status BindWriteRules(TableInfo* table, Write write,
                        const std::vector<column_id_t>& columns = {});

  Result<std::unique_ptr<LogicalOp>> BindFrom(const TableRef* ref);

  // The window functions met so far. `op` is there only while binding the parts of
  // a query that may have them: its select list and ORDER BY.
  struct Windows {
    std::unique_ptr<LogicalWindow> op;
    std::vector<std::string> window_forms;     // one for each of op->windows
    std::vector<std::string> function_forms;   // one for each of op->functions
    // Their column is only the function's number until the row's width is known.
    std::vector<BoundColumnRef*> references;
    bool inside = false;                       // binding one, which cannot hold another
  };

  // Everything that belongs to one SELECT. Binding a query inside another swaps
  // in a fresh one, or the inner query's names, groups and aggregates would mix
  // with the outer's.
  struct QueryState {
    std::vector<ScopeEntry> scope;
    LogicalAggregate* aggregate = nullptr;
    std::vector<std::string> group_key_forms;
    std::vector<std::string> aggregate_forms;
    std::vector<TypeId> group_key_types;
    bool in_aggregate_argument = false;
    Windows windows;
  };
  void SwapState(QueryState* other);

  // The link from a subquery to the query around it.
  struct Correlation {
    QueryState* outer = nullptr;        // the enclosing query, while it is set aside
    Correlation* parent = nullptr;      // the enclosing query's own link
    std::vector<BoundExpr*> values;     // what this one reads from it
    std::vector<std::string> forms;
    size_t refs = 0;                    // how often
  };
  enum class Nested : uint8_t {
    kSubquery,   // may read the row of the query around it
    kDerived,    // may read what the query around it may, but not that query's tables
    kIsolated,   // sees nothing outside itself
  };
  Result<std::unique_ptr<LogicalOp>> BindNested(const SelectStmt* stmt, Nested kind,
                                                std::vector<Column>* columns,
                                                std::vector<BoundExpr*>* outer_values = nullptr);
  // Binds a query as a table called `name` and adds it to the scope.
  Result<std::unique_ptr<LogicalOp>> BindDerived(const SelectStmt* query, std::string name,
                                                 std::span<const std::string_view> columns,
                                                 Nested kind);
  Status CheckNameIsFree(std::string_view name) const;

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
  // Null when no table of this query has such a column.
  Result<BoundColumnRef*> BindLocalColumn(const ColumnRefExpr* expr);
  // Looks in the enclosing query, or returns `not_found`.
  Result<BoundExpr*> BindOuterColumn(const ColumnRefExpr* expr, Status not_found);
  // The column of the one table in scope that `expr` names, if it names one.
  std::optional<column_id_t> OwnColumn(const Expr* expr, const TableInfo* table) const;
  Result<BoundExpr*> BindFunctionCall(const FunctionCallExpr* expr);
  Result<BoundExpr*> BindScalarFunction(const FunctionCallExpr* expr);
  Result<BoundExpr*> BindWindowFunction(const FunctionCallExpr* expr);
  Result<LogicalWindow::Function> DescribeWindowFunction(const FunctionCallExpr* expr);
  // What COUNT, SUM and the rest are to compute, and the type of the answer.
  Result<LogicalAggregate::Aggregate> DescribeAggregate(const FunctionCallExpr* expr);

  // Binds an inner SELECT in a FRESH scope, so its names resolve against its
  // own FROM clause rather than the outer query's. Restoring the outer scope
  // afterwards is what keeps an uncorrelated subquery uncorrelated.
  Result<BoundExpr*> BindSubquery(const SelectStmt* query, SubqueryKind kind,
                                  const Expr* value, bool negated);

  // True when this expression contains an aggregate anywhere inside it.
  enum class CallKind : uint8_t { kAggregate, kWindow };
  [[nodiscard]] static bool Contains(const Expr* expr, CallKind kind);
  [[nodiscard]] static bool ContainsAggregate(const Expr* expr) {
    return Contains(expr, CallKind::kAggregate);
  }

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
  // As above, but refuses the catalog's own tables: changing one through SQL
  // would lose or corrupt every table it describes.
  Result<TableInfo*> ResolveWritableTable(std::string_view name);

  // `ORDER BY 2` and `ORDER BY total` name something in the select list rather
  // than an expression of their own. Returns what they stand for, or `expr`
  // itself. `columns_first` is GROUP BY's rule: a real column wins over an alias.
  Result<const Expr*> ResolveOutputReference(const Expr* expr, const SelectStmt* stmt,
                                             bool columns_first);

  // Gives a string literal the type of the DATE or TIMESTAMP it is compared with,
  // so that `day < '2026-01-01'` compares dates.
  Status ConvertLiteral(TypeId target, BoundExpr* expr) const;

  // True when an expression has the same value for every row, so that it can be
  // worked out before a scan starts.
  [[nodiscard]] static bool IsRowIndependent(const BoundExpr* expr);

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

  std::vector<const CommonTable*> common_tables_;   // WITH entries in effect
  Correlation* correlation_ = nullptr;
  std::vector<Column> output_columns_;
  std::map<std::pair<table_oid_t, Write>, std::vector<column_id_t>> rules_seen_;
  std::map<std::pair<table_oid_t, Write>, bool> write_seen_;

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
  Windows windows_;
  size_t view_depth_ = 0;   // how many views the query being bound is inside of
};

}  // namespace slate
