// Logical operators: what to compute, not how.
//
// A SELECT binds into a fixed pipeline, and that order IS SQL's logical
// evaluation order:
//
//   Get -> Filter(WHERE) -> Aggregate -> Filter(HAVING) -> Projection
//       -> Distinct -> Sort -> Limit
//
// Writing it down explicitly resolves most of the confusion about why HAVING
// can see aggregates and WHERE cannot: WHERE runs before grouping exists.
#pragma once

#include "../catalog/catalog.h"
#include "bound_expression.h"

#include <memory>
#include <span>
#include <string>
#include <vector>

namespace slate {

enum class LogicalOpType : uint8_t {
  kGet, kIndexScan, kFilter, kProjection, kSort, kLimit, kDistinct, kAggregate, kJoin,
  kDerived, kSetOp, kWindow,
  kInsert, kUpdate, kDelete, kCreateTable, kDropTable, kCreateIndex, kDropIndex, kAlterTable, kTransaction,
  kCreateView, kDropView,
};

struct LogicalOp {
  LogicalOpType kind;
  std::vector<std::unique_ptr<LogicalOp>> children;

  explicit LogicalOp(LogicalOpType type) : kind(type) {}
  virtual ~LogicalOp() = default;
};

// A table scan. `table` is borrowed from the catalog and must outlive the plan.
struct LogicalGet : LogicalOp {
  LogicalGet() : LogicalOp(LogicalOpType::kGet) {}
  TableInfo* table = nullptr;
  uint32_t table_index = 0;
};

// A join of two inputs.
//
// The output row is the left row's columns followed by the right row's, and
// that concatenation is why the binder assigns each scope entry a COLUMN
// OFFSET: a reference to the second table's first column becomes a position
// past the end of the first table, so the executor never has to know which
// table a column came from.
struct LogicalJoin : LogicalOp {
  LogicalJoin() : LogicalOp(LogicalOpType::kJoin) {}
  JoinType join_type = JoinType::kInner;
  BoundExpr* condition = nullptr;   // null for CROSS JOIN
  size_t left_columns = 0;          // width of the left input, for NULL padding
  size_t right_columns = 0;

  // Equijoin keys, extracted from the condition when it is a conjunction of
  // `left.a = right.b` terms.
  //
  // Their presence is what makes a HASH join possible: build a table on the
  // right key, probe with the left, and the join becomes O(n + m) instead of
  // O(n * m). An inequality or an arbitrary expression has no such structure,
  // which is why nested-loop had to exist first and must remain.
  std::vector<BoundExpr*> left_keys;
  std::vector<BoundExpr*> right_keys;

  [[nodiscard]] bool can_hash() const { return !left_keys.empty(); }
};

// An index lookup instead of a scan.
//
// Chosen by the planner when a WHERE clause has an equality on an indexed
// column. Everything above it is unchanged -- the same Filter, Projection and
// Sort operators run on top -- which is the point of separating logical shape
// from physical access.
struct LogicalIndexScan : LogicalOp {
  LogicalIndexScan() : LogicalOp(LogicalOpType::kIndexScan) {}
  TableInfo* table = nullptr;
  IndexInfo* index = nullptr;

  // Equality lookup: one value per indexed column, in order.
  std::vector<BoundExpr*> key_values;

  // Range bounds on the FIRST indexed column, when this is a range scan.
  //
  // Only the first column, deliberately: `(a, b)` sorted by a then b means a
  // range on `a` is one contiguous run of leaves, but a range on `b` is not --
  // it is scattered across every distinct `a`. Ranging on anything but the
  // leading column would need a different access path entirely.
  BoundExpr* lower = nullptr;
  BoundExpr* upper = nullptr;
  bool lower_inclusive = false;
  bool upper_inclusive = false;

  [[nodiscard]] bool is_range() const { return lower != nullptr || upper != nullptr; }

  // INDEX-ONLY: every column the query needs is in the index, so the heap row
  // is never fetched.
  //
  // The largest single saving an index can offer -- it removes one random page
  // read PER MATCHING ROW, which is most of what a non-covering index scan
  // costs. It is also the reason a "covering index" is worth adding columns to
  // an index for.
  bool index_only = false;

  // Which index key column supplies each table column, when index_only.
  // `size_t(-1)` means the column is not in the index and must not be read.
  std::vector<size_t> projected_key_positions;

  // Walk the index backwards, so rows arrive in descending key order. Set only
  // when an ORDER BY ... DESC can be served by this index.
  bool descending = false;
};

struct LogicalFilter : LogicalOp {
  LogicalFilter() : LogicalOp(LogicalOpType::kFilter) {}
  BoundExpr* predicate = nullptr;
};

struct LogicalProjection : LogicalOp {
  LogicalProjection() : LogicalOp(LogicalOpType::kProjection) {}
  std::vector<BoundExpr*> expressions;
  std::vector<std::string> names;    // output column names, for the result set

  // How many of `expressions` the user actually asked for.
  //
  // ORDER BY may name a column the SELECT list does not, and that value has to
  // survive the projection for the sort above to read it. The extra columns are
  // appended here and trimmed at the top of the plan, which is the standard
  // trick -- and the reason `ORDER BY` on an unselected column works at all.
  size_t visible_columns = 0;
};

// GROUP BY plus the aggregates computed per group.
//
// Emits one row per group: the grouping keys first, then the aggregate results.
// Everything above it -- HAVING, the select list -- addresses that row by
// position, which is why aggregates are resolved to indices during binding.
struct LogicalAggregate : LogicalOp {
  LogicalAggregate() : LogicalOp(LogicalOpType::kAggregate) {}

  struct Aggregate {
    AggregateKind kind;
    BoundExpr* argument = nullptr;   // null for COUNT(*)
    bool distinct = false;
    TypeId type = TypeId::kInvalid;
  };

  std::vector<BoundExpr*> group_keys;
  std::vector<Aggregate> aggregates;
};

struct LogicalSort : LogicalOp {
  LogicalSort() : LogicalOp(LogicalOpType::kSort) {}
  struct SortKey {
    BoundExpr* expr;
    bool descending;
  };
  std::vector<SortKey> keys;
};

enum class WindowFunction : uint8_t {
  kAggregate, kRowNumber, kRank, kDenseRank, kPercentRank, kCumeDist, kNtile,
  kLag, kLead, kFirstValue, kLastValue, kNthValue,
};
const char* WindowFunctionName(WindowFunction function) noexcept;

// Adds a column for each function to the rows it reads, and keeps their order.
struct LogicalWindow : LogicalOp {
  LogicalWindow() : LogicalOp(LogicalOpType::kWindow) {}

  // A way of dividing and ordering the rows. Functions that agree share it.
  struct Window {
    std::vector<BoundExpr*> partition_by;
    std::vector<LogicalSort::SortKey> order_by;
  };
  struct Function {
    WindowFunction kind = WindowFunction::kAggregate;
    LogicalAggregate::Aggregate aggregate{};   // for kAggregate
    std::vector<BoundExpr*> arguments;
    TypeId type = TypeId::kInvalid;
    size_t window = 0;
    WindowFrame frame;                         // its offsets are the two below
    int64_t start_offset = 0;
    int64_t end_offset = 0;
  };
  std::vector<Window> windows;
  std::vector<Function> functions;
};

struct LogicalLimit : LogicalOp {
  LogicalLimit() : LogicalOp(LogicalOpType::kLimit) {}
  int64_t limit = -1;    // -1 means none
  int64_t offset = 0;
};

struct LogicalDistinct : LogicalOp {
  LogicalDistinct() : LogicalOp(LogicalOpType::kDistinct) {}
};

// A query used as a table: a subquery in FROM, or a WITH entry. Passes on the
// query's own columns and leaves behind any it carried only for its ORDER BY.
struct LogicalDerived : LogicalOp {
  LogicalDerived() : LogicalOp(LogicalOpType::kDerived) {}
  std::vector<std::string> names;
};

struct LogicalSetOp : LogicalOp {
  LogicalSetOp() : LogicalOp(LogicalOpType::kSetOp) {}
  SetOp op = SetOp::kUnion;
  bool all = false;
  std::vector<std::string> names;
  std::vector<TypeId> types;   // what both sides' values are converted to
};

struct LogicalInsert : LogicalOp {
  LogicalInsert() : LogicalOp(LogicalOpType::kInsert) {}
  TableInfo* table = nullptr;

  // One row per VALUES entry, already ordered to match the table's schema.
  // Empty for INSERT ... SELECT, where the rows come from `children[0]`.
  std::vector<std::vector<BoundExpr*>> rows;

  // Which target column each SELECT output column feeds, in order. Needed
  // because `INSERT INTO t (b, a) SELECT x, y` maps the query's first column to
  // the table's second.
  std::vector<column_id_t> target_columns;

  // For INSERT ... SELECT, what each column not in target_columns receives. The
  // strings belong to the table's schema.
  std::vector<Value> defaults;

  [[nodiscard]] bool from_select() const { return !children.empty(); }
};

struct LogicalUpdate : LogicalOp {
  LogicalUpdate() : LogicalOp(LogicalOpType::kUpdate) {}
  TableInfo* table = nullptr;
  std::vector<column_id_t> columns;
  std::vector<BoundExpr*> values;
};

struct LogicalDelete : LogicalOp {
  LogicalDelete() : LogicalOp(LogicalOpType::kDelete) {}
  TableInfo* table = nullptr;
};

struct LogicalCreateTable : LogicalOp {
  LogicalCreateTable() : LogicalOp(LogicalOpType::kCreateTable) {}
  std::string table;
  Schema schema;
  // PRIMARY KEY and UNIQUE, each enforced by an index of its own.
  struct Key {
    std::string index;
    std::vector<column_id_t> columns;
    bool primary = false;
  };
  std::vector<Key> keys;
  // Per column, its DEFAULT or null. The executor works them out, once, and the
  // catalog keeps the results.
  std::vector<const BoundExpr*> defaults;
  std::vector<CheckInfo> checks;
  // One that refers to this very table has kInvalidTableOid for its target.
  std::vector<ForeignKeyInfo> foreign_keys;
  bool already_exists = false;   // IF NOT EXISTS, and it does: nothing to do
};

struct LogicalDropTable : LogicalOp {
  LogicalDropTable() : LogicalOp(LogicalOpType::kDropTable) {}
  std::string table;   // empty when IF EXISTS found nothing to drop
};

struct LogicalCreateIndex : LogicalOp {
  LogicalCreateIndex() : LogicalOp(LogicalOpType::kCreateIndex) {}
  std::string index;
  TableInfo* table = nullptr;
  std::vector<column_id_t> columns;
  bool unique = false;
  bool already_exists = false;
};

struct LogicalDropIndex : LogicalOp {
  LogicalDropIndex() : LogicalOp(LogicalOpType::kDropIndex) {}
  std::string index;   // empty when IF EXISTS found nothing to drop
};

struct LogicalCreateView : LogicalOp {
  LogicalCreateView() : LogicalOp(LogicalOpType::kCreateView) {}
  std::string view;
  std::string definition;
  bool already_exists = false;
};

struct LogicalDropView : LogicalOp {
  LogicalDropView() : LogicalOp(LogicalOpType::kDropView) {}
  std::string view;   // empty when IF EXISTS found nothing to drop
};

// A CHECK, resolved against its table's columns.
struct BoundCheck {
  std::string name;
  const BoundExpr* condition = nullptr;
};

struct LogicalAlterTable : LogicalOp {
  LogicalAlterTable() : LogicalOp(LogicalOpType::kAlterTable) {}
  TableInfo* table = nullptr;
  AlterAction action = AlterAction::kAddColumn;
  Schema schema;                            // afterwards; not for kRenameTable
  std::string new_name;                     // kRenameTable
  const BoundExpr* default_value = nullptr; // kAddColumn, may be null
  column_id_t dropped = 0;                  // kDropColumn

  // All the table's constraints afterwards, and which of them are new: the rows
  // already there have to meet those too.
  std::vector<CheckInfo> checks;
  std::vector<ForeignKeyInfo> foreign_keys;
  std::vector<BoundCheck> new_checks;
  size_t old_foreign_keys = 0;              // the rest of `foreign_keys` are new
};

struct LogicalTransaction : LogicalOp {
  LogicalTransaction() : LogicalOp(LogicalOpType::kTransaction) {}
  TransactionAction action = TransactionAction::kBegin;
};

std::string ToSExpression(const LogicalOp* op);

}  // namespace slate
