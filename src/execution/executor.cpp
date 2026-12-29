#include "executor.h"

#include "aggregate_state.h"
#include "window_executor.h"
#include "../common/decimal.h"
#include "../common/macros.h"
#include "../common/value_cast.h"
#include "../index/b_plus_tree.h"

#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <string>

namespace slate {
namespace {

// --- Get: a sequential scan over a table heap -------------------------------
class SeqScanExecutor final : public Executor {
 public:
  SeqScanExecutor(TableInfo* table, const ExecutionContext& context)
      : table_(table), context_(context) {
    for (size_t i = 0; i < table_->schema.column_count(); ++i) {
      names_.push_back(table_->schema.column(static_cast<column_id_t>(i)).name);
    }
  }

  Status Init() override {
    iterator_ = table_->heap->Begin(context_.txn != nullptr ? &context_.txn->context() : nullptr);
    SLATE_RETURN_IF_ERROR(iterator_.status());
    return Status::Ok();
  }

  Result<std::optional<Row>> Next() override {
    // Status first: an iterator that failed also compares equal to End(), and
    // stopping there would pass off part of the table as all of it.
    SLATE_RETURN_IF_ERROR(iterator_.status());
    if (iterator_ == table_->heap->End()) return std::optional<Row>{};

    Row row;
    row.values = std::move(spare_values_);
    row.values.clear();
    const auto columns = static_cast<column_id_t>(table_->schema.column_count());
    row.values.reserve(columns);
    // Strings in a tuple point into the iterator's copy of the page, which it
    // overwrites as it advances -- so every string is copied out here.
    for (column_id_t i = 0; i < columns; ++i) {
      SLATE_ASSIGN_OR_RETURN(Value value, iterator_.tuple().GetValue(table_->schema, i));
      if (!value.IsNull() && IsVariableLength(value.type())) value = row.Own(value.AsString());
      row.values.push_back(value);
    }
    ++iterator_;
    last_rid_ = iterator_.rid();
    return std::optional<Row>{std::move(row)};
  }

  const std::vector<std::string>& output_names() const override { return names_; }

  void TakeBack(Row&& row) override { spare_values_ = std::move(row.values); }

  // The RID of the row most recently returned, which UPDATE and DELETE need.
  [[nodiscard]] RID current_rid() const { return current_rid_; }

  Result<std::optional<std::pair<Row, RID>>> NextWithRid() {
    SLATE_RETURN_IF_ERROR(iterator_.status());
    if (iterator_ == table_->heap->End()) return std::optional<std::pair<Row, RID>>{};
    const RID rid = iterator_.rid();

    Row row;
    const auto columns = static_cast<column_id_t>(table_->schema.column_count());
    for (column_id_t i = 0; i < columns; ++i) {
      SLATE_ASSIGN_OR_RETURN(Value value, iterator_.tuple().GetValue(table_->schema, i));
      if (!value.IsNull() && IsVariableLength(value.type())) value = row.Own(value.AsString());
      row.values.push_back(value);
    }
    ++iterator_;
    return std::optional<std::pair<Row, RID>>{std::make_pair(std::move(row), rid)};
  }

  [[nodiscard]] TableInfo* table() const { return table_; }

 private:
  TableInfo* table_;
  ExecutionContext context_;
  TableIterator iterator_;
  std::vector<Value> spare_values_;   // empty, or a finished row's; see TakeBack
  RID current_rid_{};
  RID last_rid_{};
  std::vector<std::string> names_;
};

// The key a row is stored under in an index.
//
// The tree insists on distinct keys, so a non-unique index appends the RID: rows
// sharing a value then get distinct entries that still sort together, and a
// delete removes exactly one row's entry. Every writer must build keys here, or
// a delete looks for a key that an insert never wrote.
Result<EncodedKey> EncodeIndexEntry(const KeySchema& key_schema, const std::vector<Value>& values,
                                    bool unique, const RID& rid) {
  SLATE_ASSIGN_OR_RETURN(EncodedKey key, EncodeKey(key_schema, values));
  // NULL is not equal to NULL, so a UNIQUE column may hold any number of them.
  const bool has_null =
      std::any_of(values.begin(), values.end(), [](const Value& v) { return v.IsNull(); });
  if (!unique || has_null) AppendRid(rid, &key);
  return key;
}

// How an index on these columns encodes its keys. A KeyColumn's ordinal is the
// position within the KEY, not within the row.
Result<KeySchema> IndexKeySchema(const Schema& schema, const std::vector<column_id_t>& columns) {
  std::vector<KeyColumn> key;
  for (size_t i = 0; i < columns.size(); ++i) {
    const Column& column = schema.column(columns[i]);
    key.push_back(KeyColumn{static_cast<column_id_t>(i), column.type, SortOrder::kAscending,
                            NullOrder::kNullsFirst, column.max_length});
  }
  return KeySchema::Create(std::move(key));
}

// --- Index scan -------------------------------------------------------------
//
// Looks the key up in the B+ tree and fetches the one matching row, instead of
// reading the table. For a selective predicate this is the difference between
// touching one page and touching all of them.
//
// The Filter above it is retained deliberately: an index narrows what is
// examined but does not prove the predicate. A composite index may be chosen
// for a prefix, and the WHERE clause may carry terms the index does not cover.
class IndexScanExecutor final : public Executor {
 public:
  IndexScanExecutor(const LogicalIndexScan* plan, const ExecutionContext& context)
      : plan_(plan), context_(context) {
    for (size_t i = 0; i < plan_->table->schema.column_count(); ++i) {
      names_.push_back(plan_->table->schema.column(static_cast<column_id_t>(i)).name);
    }
  }

  Status Init() override {
    SLATE_ASSIGN_OR_RETURN(key_schema_,
                           IndexKeySchema(plan_->table->schema, plan_->index->key_columns));

    EvalContext eval;
    eval.parameters = context_.parameters;
    eval.string_arena = &strings_;
    eval.subqueries = context_.subqueries;
    eval.outer_values = context_.outer_values;
    // Each value is converted to its COLUMN's type before it is encoded: the
    // index compares bytes, and a BIGINT or DOUBLE literal has different ones.
    std::vector<Value> prefix;
    for (size_t i = 0; i < plan_->key_values.size(); ++i) {
      SLATE_ASSIGN_OR_RETURN(const Value value,
                             ExpressionEvaluator::Evaluate(plan_->key_values[i], eval));
      SLATE_ASSIGN_OR_RETURN(const std::optional<Value> key,
                             EqualityIndexKey(value, key_schema_.columns()[i].type,
                                              key_schema_.columns()[i].length));
      if (!key.has_value()) return Status::Ok();   // nothing stored can equal it
      prefix.push_back(*key);
    }

    if (!prefix.empty()) {
      SLATE_ASSIGN_OR_RETURN(prefix_key_, EncodePartial(prefix));
    }

    // A range scan seeks to its lower bound and walks forward until the upper
    // bound is passed. Both bounds are encoded like keys so the comparison is a
    // memcmp on encoded bytes -- which is the whole reason the key codec
    // guarantees sign(memcmp(encode(a), encode(b))) == sign(compare(a, b)).
    if (plan_->lower != nullptr) {
      SLATE_ASSIGN_OR_RETURN(const Value value, ExpressionEvaluator::Evaluate(plan_->lower, eval));
      SLATE_ASSIGN_OR_RETURN(const IndexBound bound,
                             LowerIndexBound(value, plan_->lower_inclusive,
                                             key_schema_.columns()[prefix.size()].type,
                                             key_schema_.columns()[prefix.size()].length));
      if (bound.kind == IndexBound::Kind::kNothing) return Status::Ok();
      if (bound.kind == IndexBound::Kind::kValue) {
        std::vector<Value> lower_values = prefix;
        lower_values.push_back(bound.value);
        SLATE_ASSIGN_OR_RETURN(lower_key_, EncodePartial(lower_values));
        has_lower_ = true;
        lower_inclusive_ = bound.inclusive;
      }
    }
    if (plan_->upper != nullptr) {
      SLATE_ASSIGN_OR_RETURN(const Value value, ExpressionEvaluator::Evaluate(plan_->upper, eval));
      SLATE_ASSIGN_OR_RETURN(const IndexBound bound,
                             UpperIndexBound(value, plan_->upper_inclusive,
                                             key_schema_.columns()[prefix.size()].type,
                                             key_schema_.columns()[prefix.size()].length));
      if (bound.kind == IndexBound::Kind::kNothing) return Status::Ok();
      if (bound.kind == IndexBound::Kind::kValue) {
        std::vector<Value> upper_values = prefix;
        upper_values.push_back(bound.value);
        SLATE_ASSIGN_OR_RETURN(upper_key_, EncodePartial(upper_values));
        has_upper_ = true;
        upper_inclusive_ = bound.inclusive;
      }
    }

    tree_ = std::make_unique<BPlusTree>(
        BPlusTree::Open(context_.pool, plan_->index->root_page_id, key_schema_));

    // A FULL equality match on a UNIQUE index is a point lookup: at most one
    // entry can match, so Lookup is enough. A partial match, or any match on a
    // non-unique index, is not -- several entries share the prefix -- so it
    // walks the range instead.
    // A point lookup returns only a RID, so an INDEX-ONLY scan cannot use it --
    // it needs the key itself. Falling through to the range walk costs one
    // extra comparison and keeps a single code path producing keys.
    if (plan_->index->is_unique && !plan_->index_only && !plan_->is_range() &&
        prefix.size() == plan_->index->key_columns.size()) {
      auto rid = tree_->Lookup(prefix_key_);
      if (!rid.ok()) {
        if (rid.status().code() == StatusCode::kNotFound) return Status::Ok();
        return std::move(rid).status();
      }
      rids_.push_back(rid.value());
      return Status::Ok();
    }

    // A descending scan walks from the upper bound down to the lower one,
    // which mirrors the ascending case rather than reversing its output --
    // reversing afterwards would mean buffering everything, exactly the cost
    // this exists to avoid.
    if (plan_->descending) return CollectDescending();

    // Seek to the lower bound, or to the start of the equality prefix when
    // there is no lower bound at all. An exclusive bound starts past every entry
    // sharing its value, however many there are.
    EncodedKey start = has_lower_ ? lower_key_ : prefix_key_;
    if (has_lower_ && !lower_inclusive_) start = PastPrefix(std::move(start));

    auto it = start.empty() ? tree_->Begin() : tree_->Seek(start);
    for (; it != tree_->End(); ++it) {
      const std::span<const std::byte> key = it.key();

      if (has_upper_) {
        const int cmp = ComparePrefix(key, upper_key_);
        if (cmp > 0 || (cmp == 0 && !upper_inclusive_)) break;
      }
      // Past the equality prefix means past every row this scan can match --
      // entries are ordered, so there is nothing further to find. With no
      // prefix (an ordered full walk for ORDER BY) there is nothing to leave.
      if (ComparePrefix(key, prefix_key_) != 0) break;

      Collect(it);
    }
    return it.status();   // a failed iterator stops the loop just as the end does
  }

  // Which row Next() returned last. Not for an index-only scan.
  [[nodiscard]] RID current_rid() const { return rids_[position_ - 1]; }

  Result<std::optional<Row>> Next() override {
    if (position_ >= rids_.size()) return std::optional<Row>{};

    // INDEX-ONLY: build the row from the key, never touching the heap. That is
    // one saved random page read per row, which is most of what a non-covering
    // index scan costs.
    if (plan_->index_only && position_ < keys_.size()) {
      const size_t index = position_++;
      Row row;
      std::vector<std::string> decoded_storage;
      SLATE_ASSIGN_OR_RETURN(std::vector<Value> key_values,
                             DecodeKey(key_schema_, keys_[index], &decoded_storage));
      const auto columns = static_cast<column_id_t>(plan_->table->schema.column_count());
      for (column_id_t i = 0; i < columns; ++i) {
        const size_t position = i < plan_->projected_key_positions.size()
                                    ? plan_->projected_key_positions[i]
                                    : static_cast<size_t>(-1);
        if (position == static_cast<size_t>(-1) || position >= key_values.size()) {
          // Not in the index. The planner only chooses index-only when nothing
          // reads such a column, so a NULL here can never be observed -- but a
          // wrong value could, so NULL is the safe filler.
          row.values.push_back(Value{});
          continue;
        }
        Value value = key_values[position];
        // The decoded values borrow from `decoded_storage`, which dies with
        // this call, so strings are re-owned by the row.
        if (!value.IsNull() && IsVariableLength(value.type())) {
          value = row.Own(value.AsString());
        }
        row.values.push_back(value);
      }
      return std::optional<Row>{std::move(row)};
    }

    while (position_ < rids_.size()) {
      auto tuple = plan_->table->heap->GetTuple(rids_[position_++]);
      if (!tuple.ok()) {
        // The index pointed at a row that is gone. Skipped rather than reported,
        // since a stale entry is a maintenance problem, not a query problem --
        // but skipped, not treated as the end: the entries after it are good.
        if (tuple.status().code() == StatusCode::kNotFound) continue;
        return std::move(tuple).status();
      }
      Row row;
      const auto columns = static_cast<column_id_t>(plan_->table->schema.column_count());
      for (column_id_t i = 0; i < columns; ++i) {
        SLATE_ASSIGN_OR_RETURN(Value value, tuple.value().GetValue(plan_->table->schema, i));
        if (!value.IsNull() && IsVariableLength(value.type())) value = row.Own(value.AsString());
        row.values.push_back(value);
      }
      return std::optional<Row>{std::move(row)};
    }
    return std::optional<Row>{};
  }

  const std::vector<std::string>& output_names() const override { return names_; }

 private:
  // Walks the index backwards, applying the same bounds in mirror image.
  Status CollectDescending() {
    // Start at the last entry the scan may return. An inclusive bound starts
    // past all of its duplicates; an exclusive one starts before the first.
    EncodedKey start = has_upper_ ? upper_key_ : prefix_key_;
    if (!start.empty() && (!has_upper_ || upper_inclusive_)) {
      start = PastPrefix(std::move(start));
    }

    auto it = start.empty() ? tree_->Last() : tree_->SeekLast(start);
    for (; it != tree_->End(); --it) {
      const std::span<const std::byte> key = it.key();

      // SeekLast lands ON a unique index's exact match, so an exclusive upper
      // bound still has to skip it.
      if (has_upper_ && !upper_inclusive_ && ComparePrefix(key, upper_key_) == 0) continue;
      if (has_lower_) {
        const int cmp = ComparePrefix(key, lower_key_);
        if (cmp < 0 || (cmp == 0 && !lower_inclusive_)) break;
      }
      if (ComparePrefix(key, prefix_key_) != 0) break;

      Collect(it);
    }
    return it.status();   // a failed iterator stops the loop just as the end does
  }

  void Collect(const IndexIterator& it) {
    rids_.push_back(it.rid());
    // The key itself is the answer for an index-only scan, so it is kept rather
    // than the row it points at. Any RID suffix stays on: DecodeKey reads one
    // value per key column and stops.
    if (plan_->index_only) keys_.emplace_back(it.key().begin(), it.key().end());
  }

  // Encodes a PARTIAL key: fewer values than the index has columns.
  //
  // EncodeKey validates one value per schema column, so a short value list
  // against the full schema fails with "key column N is beyond the supplied
  // values". Every caller that builds a prefix or a range bound needs this.
  Result<EncodedKey> EncodePartial(const std::vector<Value>& values) const {
    if (values.size() == key_schema_.columns().size()) {
      return EncodeKey(key_schema_, values);
    }
    std::vector<KeyColumn> columns;
    for (size_t i = 0; i < values.size(); ++i) columns.push_back(key_schema_.columns()[i]);
    SLATE_ASSIGN_OR_RETURN(KeySchema partial, KeySchema::Create(std::move(columns)));
    return EncodeKey(partial, values);
  }

  // Orders a stored key against a bound, looking only at the columns the bound
  // covers. Zero means the key starts with it.
  //
  // A stored key is usually LONGER than a bound: it carries the index's
  // remaining columns, a RID suffix, or both. Comparing whole keys would sort
  // `(5, x)` after the bound `5` and drop every row where `a <= 5` is met by
  // equality. Each column's encoding is self-delimiting, so a byte prefix is
  // always a whole number of columns.
  static int ComparePrefix(std::span<const std::byte> key, std::span<const std::byte> bound) {
    return CompareKeys(key.first(std::min(key.size(), bound.size())), bound);
  }

  // A key sorting after every stored key that starts with `bound`, and before
  // everything else. What follows a bound is a column's null flag (0x00 or 0x01)
  // or a RID, and no RID is all ones: that is kInvalidPageId.
  static EncodedKey PastPrefix(EncodedKey bound) {
    bound.insert(bound.end(), sizeof(page_id_t), std::byte{0xFF});
    return bound;
  }

  const LogicalIndexScan* plan_;
  ExecutionContext context_;
  KeySchema key_schema_;
  std::unique_ptr<BPlusTree> tree_;   // must outlive iterators taken from it
  EncodedKey prefix_key_;   // the equality prefix; empty when there is none
  EncodedKey lower_key_;
  EncodedKey upper_key_;
  bool has_lower_ = false;
  bool lower_inclusive_ = false;
  bool upper_inclusive_ = false;
  std::deque<std::string> strings_;
  bool has_upper_ = false;
  std::vector<RID> rids_;
  // Encoded keys, kept only for an index-only scan.
  std::vector<std::vector<std::byte>> keys_;
  size_t position_ = 0;
  std::vector<std::string> names_;
};

// --- Filter -----------------------------------------------------------------
class FilterExecutor final : public Executor {
 public:
  FilterExecutor(std::unique_ptr<Executor> child, const BoundExpr* predicate,
                 const Schema* schema, const ExecutionContext& context,
                 size_t group_key_count = 0)
      : child_(std::move(child)),
        predicate_(predicate),
        schema_(schema),
        context_(context),
        group_key_count_(group_key_count) {}

  Status Init() override { return child_->Init(); }

  Result<std::optional<Row>> Next() override {
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, child_->Next());
      if (!row.has_value()) return std::optional<Row>{};

      EvalContext eval;
      eval.schema = schema_;
      eval.parameters = context_.parameters;
      eval.row_values = row->values;
      eval.group_key_count = group_key_count_;
      eval.string_arena = &strings_;
      eval.subqueries = context_.subqueries;
      eval.outer_values = context_.outer_values;

      SLATE_ASSIGN_OR_RETURN(const Trilean verdict,
                             ExpressionEvaluator::EvaluatePredicate(predicate_, eval));
      // Only TRUE passes. UNKNOWN is rejected exactly like FALSE, which is what
      // makes `WHERE x = NULL` return nothing.
      if (ExpressionEvaluator::Passes(verdict)) return row;
      child_->TakeBack(std::move(*row));
    }
  }

  void TakeBack(Row&& row) override { child_->TakeBack(std::move(row)); }

  const std::vector<std::string>& output_names() const override {
    return child_->output_names();
  }

 private:
  std::unique_ptr<Executor> child_;
  const BoundExpr* predicate_;
  const Schema* schema_;
  ExecutionContext context_;
  size_t group_key_count_ = 0;
  std::deque<std::string> strings_;   // computed strings from the predicate
};

// --- Projection -------------------------------------------------------------
class ProjectionExecutor final : public Executor {
 public:
  ProjectionExecutor(std::unique_ptr<Executor> child,
                     const std::vector<BoundExpr*>& expressions,
                     std::vector<std::string> names, const Schema* schema,
                     const ExecutionContext& context, size_t group_key_count = 0)
      : group_key_count_(group_key_count),
        child_(std::move(child)),
        expressions_(expressions),
        names_(std::move(names)),
        schema_(schema),
        context_(context) {}

  Status Init() override { return child_ != nullptr ? child_->Init() : Status::Ok(); }

  Result<std::optional<Row>> Next() override {
    std::optional<Row> input;
    if (child_ != nullptr) {
      SLATE_ASSIGN_OR_RETURN(input, child_->Next());
      if (!input.has_value()) return std::optional<Row>{};
    } else {
      // `SELECT 1` with no FROM: exactly one row, then end of stream.
      if (emitted_) return std::optional<Row>{};
      emitted_ = true;
      input = Row{};
    }

    EvalContext eval;
    eval.schema = schema_;
    eval.parameters = context_.parameters;
    eval.row_values = input->values;
    eval.group_key_count = group_key_count_;
    // Computed strings are owned by the OUTPUT row, so they live exactly as
    // long as the row that refers to them.
    Row output;
    eval.string_arena = &output.computed_strings;
    eval.subqueries = context_.subqueries;
    eval.outer_values = context_.outer_values;
    output.values.reserve(expressions_.size());
    for (const BoundExpr* expr : expressions_) {
      SLATE_ASSIGN_OR_RETURN(Value value, ExpressionEvaluator::Evaluate(expr, eval));
      if (!value.IsNull() && IsVariableLength(value.type())) value = output.Own(value.AsString());
      output.values.push_back(value);
    }
    return std::optional<Row>{std::move(output)};
  }

  const std::vector<std::string>& output_names() const override { return names_; }

  // Columns beyond this are ORDER BY scratch and are trimmed at the top of the
  // plan, after the sort has read them.
  void set_visible_columns(size_t count) { visible_columns_ = count; }
  [[nodiscard]] size_t visible_columns() const { return visible_columns_; }

 private:
  size_t group_key_count_ = 0;
  std::unique_ptr<Executor> child_;
  std::vector<BoundExpr*> expressions_;
  std::vector<std::string> names_;
  const Schema* schema_;
  ExecutionContext context_;
  bool emitted_ = false;
  size_t visible_columns_ = 0;
};

// --- Limit ------------------------------------------------------------------
class LimitExecutor final : public Executor {
 public:
  LimitExecutor(std::unique_ptr<Executor> child, int64_t limit, int64_t offset)
      : child_(std::move(child)), limit_(limit), offset_(offset) {}

  Status Init() override { return child_->Init(); }

  Result<std::optional<Row>> Next() override {
    while (skipped_ < offset_) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, child_->Next());
      if (!row.has_value()) return std::optional<Row>{};
      ++skipped_;
    }
    // Stopping here is what makes `SELECT * FROM huge LIMIT 10` read ten rows
    // rather than the table: the child is simply never asked again.
    if (limit_ >= 0 && produced_ >= limit_) return std::optional<Row>{};
    SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, child_->Next());
    if (row.has_value()) ++produced_;
    return row;
  }

  const std::vector<std::string>& output_names() const override {
    return child_->output_names();
  }

 private:
  std::unique_ptr<Executor> child_;
  int64_t limit_;
  int64_t offset_;
  int64_t produced_ = 0;
  int64_t skipped_ = 0;
};

// --- Sort: blocking, by necessity -------------------------------------------
class SortExecutor final : public Executor {
 public:
  SortExecutor(std::unique_ptr<Executor> child,
               const std::vector<LogicalSort::SortKey>& keys, const Schema* schema,
               const ExecutionContext& context)
      : child_(std::move(child)), keys_(keys), schema_(schema), context_(context) {}

  Status Init() override {
    SLATE_RETURN_IF_ERROR(child_->Init());
    // Sort cannot stream: the last row read might be the first row out. This is
    // the operator that turns a pipeline into two phases, and the reason
    // ORDER BY on a large result needs spill-to-disk (phase 15).
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, child_->Next());
      if (!row.has_value()) break;
      rows_.push_back(std::move(*row));
    }

    Status failure;
    std::stable_sort(rows_.begin(), rows_.end(), [&](const Row& a, const Row& b) {
      if (!failure.ok()) return false;
      for (const LogicalSort::SortKey& key : keys_) {
        EvalContext left_ctx;
        left_ctx.schema = schema_;
        left_ctx.parameters = context_.parameters;
        left_ctx.row_values = a.values;
        EvalContext right_ctx = left_ctx;
        right_ctx.row_values = b.values;

        auto left = ExpressionEvaluator::Evaluate(key.expr, left_ctx);
        auto right = ExpressionEvaluator::Evaluate(key.expr, right_ctx);
        if (!left.ok() || !right.ok()) {
          failure = left.ok() ? right.status() : left.status();
          return false;
        }
        const int order = CompareForSort(left.value(), right.value());
        if (order != 0) return key.descending ? order > 0 : order < 0;
      }
      return false;
    });
    SLATE_RETURN_IF_ERROR(failure);
    return Status::Ok();
  }

  Result<std::optional<Row>> Next() override {
    if (position_ >= rows_.size()) return std::optional<Row>{};
    return std::optional<Row>{std::move(rows_[position_++])};
  }

  const std::vector<std::string>& output_names() const override {
    return child_->output_names();
  }

 private:
  std::unique_ptr<Executor> child_;
  std::vector<LogicalSort::SortKey> keys_;
  const Schema* schema_;
  ExecutionContext context_;
  std::vector<Row> rows_;
  size_t position_ = 0;
};

// --- Nested-loop join -------------------------------------------------------
//
// O(n*m), and deliberately first: it is correct for every join type and every
// condition, including ones a hash join cannot handle (inequalities, arbitrary
// expressions). Hash join is faster for equijoins and is the natural next step,
// but a hash join with no nested-loop fallback cannot answer `ON a.x < b.y`.
//
// The right side is MATERIALISED once rather than re-executed per left row.
// Re-running a scan for every outer row would be O(n) full table scans, which
// turns a slow query into an unusable one.
class NestedLoopJoinExecutor final : public Executor {
 public:
  NestedLoopJoinExecutor(std::unique_ptr<Executor> left, std::unique_ptr<Executor> right,
                         const LogicalJoin* plan, const ExecutionContext& context)
      : left_(std::move(left)), right_(std::move(right)), plan_(plan), context_(context) {
    names_ = left_->output_names();
    for (const std::string& name : right_->output_names()) names_.push_back(name);
  }

  Status Init() override {
    SLATE_RETURN_IF_ERROR(left_->Init());
    SLATE_RETURN_IF_ERROR(right_->Init());
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, right_->Next());
      if (!row.has_value()) break;
      right_rows_.push_back(std::move(*row));
    }
    right_matched_.assign(right_rows_.size(), false);
    return Status::Ok();
  }

  Result<std::optional<Row>> Next() override {
    for (;;) {
      if (!left_row_.has_value()) {
        SLATE_ASSIGN_OR_RETURN(left_row_, left_->Next());
        if (!left_row_.has_value()) return EmitUnmatchedRight();
        right_position_ = 0;
        left_matched_ = false;
      }

      while (right_position_ < right_rows_.size()) {
        const size_t index = right_position_++;
        SLATE_ASSIGN_OR_RETURN(Row combined, Combine(*left_row_, right_rows_[index]));

        if (plan_->condition != nullptr) {
          EvalContext eval;
          eval.parameters = context_.parameters;
          eval.string_arena = &combined.computed_strings;
          eval.subqueries = context_.subqueries;
          eval.outer_values = context_.outer_values;
          eval.row_values = combined.values;
          SLATE_ASSIGN_OR_RETURN(const Trilean verdict,
                                 ExpressionEvaluator::EvaluatePredicate(plan_->condition, eval));
          // Only TRUE joins. An UNKNOWN condition -- from a NULL on either side
          // -- does not match, exactly as in WHERE.
          if (!ExpressionEvaluator::Passes(verdict)) continue;
        }
        left_matched_ = true;
        right_matched_[index] = true;
        return std::optional<Row>{std::move(combined)};
      }

      // The left row is exhausted. For a LEFT or FULL join it still produces
      // one output row, padded with NULLs -- that is what "outer" means.
      const bool keep_unmatched = plan_->join_type == JoinType::kLeft ||
                                  plan_->join_type == JoinType::kFull;
      std::optional<Row> pending;
      if (!left_matched_ && keep_unmatched) {
        pending = PadRight(*left_row_);
      }
      left_row_.reset();
      if (pending.has_value()) return pending;
    }
  }

  const std::vector<std::string>& output_names() const override { return names_; }

 private:
  Result<Row> Combine(const Row& left, const Row& right) {
    Row out;
    out.values.reserve(left.values.size() + right.values.size());
    // Re-owned: both inputs may be recycled before the caller is done with the
    // combined row.
    for (const Row* side : {&left, &right}) {
      for (const Value& value : side->values) {
        out.values.push_back(value.IsNull() || !IsVariableLength(value.type())
                                 ? value
                                 : out.Own(value.AsString()));
      }
    }
    return out;
  }

  Row PadRight(const Row& left) {
    Row out;
    for (const Value& value : left.values) {
      out.values.push_back(value.IsNull() || !IsVariableLength(value.type())
                               ? value
                               : out.Own(value.AsString()));
    }
    for (size_t i = 0; i < plan_->right_columns; ++i) out.values.push_back(Value{});
    return out;
  }

  // RIGHT and FULL joins emit right rows that never matched, once the left
  // input is exhausted.
  Result<std::optional<Row>> EmitUnmatchedRight() {
    const bool keep = plan_->join_type == JoinType::kRight ||
                      plan_->join_type == JoinType::kFull;
    if (!keep) return std::optional<Row>{};

    while (unmatched_position_ < right_rows_.size()) {
      const size_t index = unmatched_position_++;
      if (right_matched_[index]) continue;
      Row out;
      for (size_t i = 0; i < plan_->left_columns; ++i) out.values.push_back(Value{});
      for (const Value& value : right_rows_[index].values) {
        out.values.push_back(value.IsNull() || !IsVariableLength(value.type())
                                 ? value
                                 : out.Own(value.AsString()));
      }
      return std::optional<Row>{std::move(out)};
    }
    return std::optional<Row>{};
  }

  std::unique_ptr<Executor> left_;
  std::unique_ptr<Executor> right_;
  const LogicalJoin* plan_;
  ExecutionContext context_;
  std::vector<Row> right_rows_;
  std::vector<bool> right_matched_;
  std::optional<Row> left_row_;
  size_t right_position_ = 0;
  size_t unmatched_position_ = 0;
  bool left_matched_ = false;
  std::vector<std::string> names_;
};

// --- Hash join --------------------------------------------------------------
//
// Build a hash table on the RIGHT input, then probe it once per left row:
// O(n + m) instead of nested-loop's O(n * m). For two 10,000-row tables that is
// 20,000 operations against 100,000,000.
//
// The right side is chosen as the build side because it is already materialised
// by the nested-loop design, and because LEFT JOIN semantics need the left input
// streamed. A cost-based choice of build side needs statistics on both inputs
// and is a later refinement.
//
// Only equijoins qualify. An inequality has no key to hash on, which is why
// nested-loop remains and is not merely a fallback for correctness.
class HashJoinExecutor final : public Executor {
 public:
  HashJoinExecutor(std::unique_ptr<Executor> left, std::unique_ptr<Executor> right,
                   const LogicalJoin* plan, const ExecutionContext& context)
      : left_(std::move(left)), right_(std::move(right)), plan_(plan), context_(context) {
    names_ = left_->output_names();
    for (const std::string& name : right_->output_names()) names_.push_back(name);
    check_condition_ = CountTerms(plan_->condition) != plan_->left_keys.size();
  }

  Status Init() override {
    SLATE_RETURN_IF_ERROR(left_->Init());
    SLATE_RETURN_IF_ERROR(right_->Init());

    // Build phase: every right row, keyed by its join columns.
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, right_->Next());
      if (!row.has_value()) break;

      EvalContext eval;
      eval.parameters = context_.parameters;
      eval.subqueries = context_.subqueries;
      eval.outer_values = context_.outer_values;
      // The right input's columns start at 0 in its own row, but the join keys
      // were bound against the CONCATENATED row -- so probing uses an offset.
      std::vector<Value> padded(plan_->left_columns, Value{});
      for (const Value& value : row->values) padded.push_back(value);
      eval.row_values = padded;
      eval.string_arena = &row->computed_strings;

      SLATE_ASSIGN_OR_RETURN(const std::string key, MakeKey(plan_->right_keys, eval));
      // A NULL key never matches anything, including another NULL, so those
      // rows are not indexed at all -- they can only appear via outer-join
      // padding.
      if (key.empty()) {
        unmatched_right_.push_back(std::move(*row));
        continue;
      }
      build_[key].push_back(Candidate{std::move(*row), false});
    }
    // Set AFTER the build phase: an iterator captured at construction would
    // point into an empty map.
    bucket_iterator_ = build_.begin();
    return Status::Ok();
  }

  Result<std::optional<Row>> Next() override {
    for (;;) {
      // Emit any remaining matches for the current left row.
      if (bucket_ != nullptr && bucket_position_ < bucket_->size()) {
        Candidate& candidate = (*bucket_)[bucket_position_++];
        SLATE_ASSIGN_OR_RETURN(Row combined, Combine(*left_row_, candidate.row));
        // Equal keys are only part of `a.x = b.y AND a.z > 5`. A pair the rest of
        // the condition turns away has not matched, and an outer join must still
        // pad it.
        if (check_condition_) {
          EvalContext eval;
          eval.parameters = context_.parameters;
          eval.subqueries = context_.subqueries;
          eval.outer_values = context_.outer_values;
          eval.row_values = combined.values;
          eval.string_arena = &combined.computed_strings;
          SLATE_ASSIGN_OR_RETURN(const Trilean verdict,
                                 ExpressionEvaluator::EvaluatePredicate(plan_->condition, eval));
          if (!ExpressionEvaluator::Passes(verdict)) continue;
        }
        left_matched_ = true;
        candidate.matched = true;
        return std::optional<Row>{std::move(combined)};
      }

      if (left_row_.has_value() && !left_matched_ &&
          (plan_->join_type == JoinType::kLeft || plan_->join_type == JoinType::kFull)) {
        Row padded = PadRight(*left_row_);
        left_row_.reset();
        bucket_ = nullptr;
        return std::optional<Row>{std::move(padded)};
      }

      SLATE_ASSIGN_OR_RETURN(left_row_, left_->Next());
      if (!left_row_.has_value()) return EmitUnmatchedRight();

      bucket_ = nullptr;
      bucket_position_ = 0;
      left_matched_ = false;

      EvalContext eval;
      eval.parameters = context_.parameters;
      eval.subqueries = context_.subqueries;
      eval.outer_values = context_.outer_values;
      eval.row_values = left_row_->values;
      eval.string_arena = &left_row_->computed_strings;
      SLATE_ASSIGN_OR_RETURN(const std::string key, MakeKey(plan_->left_keys, eval));
      if (key.empty()) continue;   // NULL key: no match possible

      auto found = build_.find(key);
      if (found == build_.end()) continue;
      bucket_ = &found->second;
    }
  }

  const std::vector<std::string>& output_names() const override { return names_; }

 private:
  // How many terms AND joins.
  static size_t CountTerms(const BoundExpr* expr) {
    if (expr == nullptr) return 0;
    if (expr->kind != BoundExprType::kBinaryOp) return 1;
    const auto* binary = static_cast<const BoundBinaryOp*>(expr);
    if (binary->op != BinaryOp::kAnd) return 1;
    return CountTerms(binary->left) + CountTerms(binary->right);
  }

  // Renders the join key. Returns empty when any key value is NULL, because a
  // NULL never equals anything -- not even another NULL.
  Result<std::string> MakeKey(const std::vector<BoundExpr*>& keys, const EvalContext& eval) {
    std::string key;
    for (const BoundExpr* expr : keys) {
      SLATE_ASSIGN_OR_RETURN(const Value value, ExpressionEvaluator::Evaluate(expr, eval));
      if (value.IsNull()) return std::string{};
      AppendHashKey(value, &key);
    }
    return key;
  }

  Result<Row> Combine(const Row& left, const Row& right) {
    Row out;
    out.values.reserve(left.values.size() + right.values.size());
    for (const Row* side : {&left, &right}) {
      for (const Value& value : side->values) {
        out.values.push_back(value.IsNull() || !IsVariableLength(value.type())
                                 ? value
                                 : out.Own(value.AsString()));
      }
    }
    return out;
  }

  Row PadRight(const Row& left) {
    Row out;
    for (const Value& value : left.values) {
      out.values.push_back(value.IsNull() || !IsVariableLength(value.type())
                               ? value
                               : out.Own(value.AsString()));
    }
    for (size_t i = 0; i < plan_->right_columns; ++i) out.values.push_back(Value{});
    return out;
  }

  Result<std::optional<Row>> EmitUnmatchedRight() {
    const bool keep = plan_->join_type == JoinType::kRight ||
                      plan_->join_type == JoinType::kFull;
    if (!keep) return std::optional<Row>{};

    // Rows that never matched, plus rows with a NULL key, which by
    // definition matched nothing.
    while (bucket_iterator_ != build_.end()) {
      const std::vector<Candidate>& candidates = bucket_iterator_->second;
      while (unmatched_position_ < candidates.size()) {
        const Candidate& candidate = candidates[unmatched_position_++];
        if (!candidate.matched) return std::optional<Row>{PadLeft(candidate.row)};
      }
      ++bucket_iterator_;
      unmatched_position_ = 0;
    }
    while (null_position_ < unmatched_right_.size()) {
      Row out = PadLeft(unmatched_right_[null_position_++]);
      return std::optional<Row>{std::move(out)};
    }
    return std::optional<Row>{};
  }

  Row PadLeft(const Row& right) {
    Row out;
    for (size_t i = 0; i < plan_->left_columns; ++i) out.values.push_back(Value{});
    for (const Value& value : right.values) {
      out.values.push_back(value.IsNull() || !IsVariableLength(value.type())
                               ? value
                               : out.Own(value.AsString()));
    }
    return out;
  }

  std::unique_ptr<Executor> left_;
  std::unique_ptr<Executor> right_;
  const LogicalJoin* plan_;
  ExecutionContext context_;
  struct Candidate {
    Row row;
    bool matched = false;
  };
  std::map<std::string, std::vector<Candidate>> build_;
  bool check_condition_ = false;        // there is more to it than equal keys
  std::vector<Row> unmatched_right_;    // NULL keys: never match
  std::optional<Row> left_row_;
  std::vector<Candidate>* bucket_ = nullptr;
  size_t bucket_position_ = 0;
  bool left_matched_ = false;
  std::map<std::string, std::vector<Candidate>>::iterator bucket_iterator_ = build_.end();
  size_t unmatched_position_ = 0;
  size_t null_position_ = 0;
  std::vector<std::string> names_;
};

// --- Aggregate: hash grouping, blocking ------------------------------------
//
// Blocking by necessity: a group is not complete until the last input row has
// been seen, so nothing can be emitted before the input is exhausted.
//
// Accumulators hold running state rather than the rows themselves, so memory is
// proportional to the number of GROUPS, not to input size. COUNT(DISTINCT x) is
// the exception -- it must remember the values it has seen -- which is why it is
// the aggregate that turns a cheap query into an expensive one.
class AggregateExecutor final : public Executor {
 public:
  AggregateExecutor(std::unique_ptr<Executor> child, const LogicalAggregate* plan,
                    const Schema* schema, const ExecutionContext& context)
      : child_(std::move(child)), plan_(plan), schema_(schema), context_(context) {
    for (size_t i = 0; i < plan_->group_keys.size(); ++i) {
      names_.push_back("group" + std::to_string(i));
    }
    for (size_t i = 0; i < plan_->aggregates.size(); ++i) {
      names_.push_back("agg" + std::to_string(i));
    }
  }

  Status Init() override {
    SLATE_RETURN_IF_ERROR(child_->Init());

    for (;;) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, child_->Next());
      if (!row.has_value()) break;

      EvalContext eval;
      eval.schema = schema_;
      eval.parameters = context_.parameters;
      eval.row_values = row->values;
      eval.string_arena = &row->computed_strings;
      eval.subqueries = context_.subqueries;
      eval.outer_values = context_.outer_values;

      std::string key;
      std::vector<Value> key_values;
      for (const BoundExpr* expr : plan_->group_keys) {
        SLATE_ASSIGN_OR_RETURN(Value value, ExpressionEvaluator::Evaluate(expr, eval));
        AppendHashKey(value, &key);
        key_values.push_back(value);
      }

      auto [it, inserted] = groups_.try_emplace(key);
      if (inserted) {
        it->second.keys = std::move(key_values);
        it->second.key_strings.reserve(it->second.keys.size());
        for (Value& value : it->second.keys) {
          if (!value.IsNull() && IsVariableLength(value.type())) {
            it->second.key_strings.emplace_back(value.AsString());
            value = Value::Varchar(it->second.key_strings.back());
          }
        }
        it->second.accumulators.resize(plan_->aggregates.size());
        order_.push_back(key);
      }

      for (size_t i = 0; i < plan_->aggregates.size(); ++i) {
        const LogicalAggregate::Aggregate& spec = plan_->aggregates[i];
        Accumulator& accumulator = it->second.accumulators[i];

        if (spec.kind == AggregateKind::kCountStar) {
          ++accumulator.state.count;
          continue;
        }
        SLATE_ASSIGN_OR_RETURN(const Value value,
                               ExpressionEvaluator::Evaluate(spec.argument, eval));
        // Every aggregate except COUNT(*) SKIPS NULLs. That is why
        // COUNT(*) and COUNT(column) differ, and it is the single most
        // commonly misunderstood thing about aggregates.
        if (value.IsNull()) continue;

        if (spec.distinct) {
          std::string seen;
          AppendHashKey(value, &seen);
          if (!accumulator.seen.insert(std::move(seen)).second) continue;
        }

        SLATE_RETURN_IF_ERROR(accumulator.state.Add(spec, value));
      }
      child_->TakeBack(std::move(*row));
    }

    // `SELECT COUNT(*) FROM empty_table` must return 0, not no rows -- the
    // group of everything exists even when it is empty. But
    // `SELECT x, COUNT(*) ... GROUP BY x` over no rows returns nothing, because
    // there are no groups.
    if (groups_.empty() && plan_->group_keys.empty()) {
      auto [it, inserted] = groups_.try_emplace(std::string{});
      (void)inserted;
      it->second.accumulators.resize(plan_->aggregates.size());
      order_.push_back(std::string{});
    }
    return Status::Ok();
  }

  Result<std::optional<Row>> Next() override {
    if (position_ >= order_.size()) return std::optional<Row>{};
    const Group& group = groups_.at(order_[position_++]);

    Row row;
    for (const Value& key : group.keys) {
      row.values.push_back(key.IsNull() || !IsVariableLength(key.type())
                               ? key
                               : row.Own(key.AsString()));
    }
    for (size_t i = 0; i < plan_->aggregates.size(); ++i) {
      SLATE_ASSIGN_OR_RETURN(const Value value,
                             group.accumulators[i].state.Finish(plan_->aggregates[i], &row));
      row.values.push_back(value);
    }
    return std::optional<Row>{std::move(row)};
  }

  const std::vector<std::string>& output_names() const override { return names_; }

 private:
  struct Accumulator {
    AggregateState state;
    std::set<std::string> seen;    // COUNT(DISTINCT x) only
  };
  struct Group {
    std::vector<Value> keys;
    std::vector<std::string> key_strings;
    std::vector<Accumulator> accumulators;
  };

  std::unique_ptr<Executor> child_;
  const LogicalAggregate* plan_;
  const Schema* schema_;
  ExecutionContext context_;
  std::map<std::string, Group> groups_;
  std::vector<std::string> order_;    // insertion order, so output is deterministic
  size_t position_ = 0;
  std::vector<std::string> names_;
};

// --- Distinct ---------------------------------------------------------------
class DistinctExecutor final : public Executor {
 public:
  explicit DistinctExecutor(std::unique_ptr<Executor> child) : child_(std::move(child)) {}

  Status Init() override { return child_->Init(); }

  Result<std::optional<Row>> Next() override {
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, child_->Next());
      if (!row.has_value()) return std::optional<Row>{};

      std::string key;
      for (const Value& value : row->values) AppendHashKey(value, &key);
      if (seen_.insert(std::move(key)).second) return row;
    }
  }

  const std::vector<std::string>& output_names() const override {
    return child_->output_names();
  }

 private:
  std::unique_ptr<Executor> child_;
  std::set<std::string> seen_;
};

// --- Derived tables and set operations --------------------------------------

class DerivedExecutor final : public Executor {
 public:
  DerivedExecutor(std::unique_ptr<Executor> child, std::vector<std::string> names)
      : child_(std::move(child)), names_(std::move(names)) {}

  Status Init() override { return child_->Init(); }

  Result<std::optional<Row>> Next() override {
    SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, child_->Next());
    if (row.has_value()) row->values.resize(names_.size());
    return row;
  }

  const std::vector<std::string>& output_names() const override { return names_; }

 private:
  std::unique_ptr<Executor> child_;
  std::vector<std::string> names_;
};

class SetOpExecutor final : public Executor {
 public:
  SetOpExecutor(std::unique_ptr<Executor> left, std::unique_ptr<Executor> right,
                const LogicalSetOp* plan)
      : left_(std::move(left)), right_(std::move(right)), plan_(plan) {}

  Status Init() override {
    SLATE_RETURN_IF_ERROR(left_->Init());
    SLATE_RETURN_IF_ERROR(right_->Init());
    if (plan_->op == SetOp::kUnion) return Status::Ok();
    for (;;) {   // the other two have to know all of the right side first
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, NextFrom(right_.get()));
      if (!row.has_value()) return Status::Ok();
      other_.insert(KeyOf(*row));
    }
  }

  Result<std::optional<Row>> Next() override {
    for (;;) {
      std::optional<Row> row;
      if (!left_done_) {
        SLATE_ASSIGN_OR_RETURN(row, NextFrom(left_.get()));
        left_done_ = !row.has_value();
      }
      if (!row.has_value() && plan_->op == SetOp::kUnion) {
        SLATE_ASSIGN_OR_RETURN(row, NextFrom(right_.get()));
      }
      if (!row.has_value() || plan_->all) return row;

      std::string key = KeyOf(*row);
      if (plan_->op != SetOp::kUnion &&
          other_.contains(key) != (plan_->op == SetOp::kIntersect)) {
        continue;
      }
      if (seen_.insert(std::move(key)).second) return row;
    }
  }

  const std::vector<std::string>& output_names() const override { return plan_->names; }

 private:
  // The next row, without ORDER BY scratch columns and with the types the two
  // sides have in common.
  Result<std::optional<Row>> NextFrom(Executor* side) const {
    SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, side->Next());
    if (!row.has_value()) return row;
    row->values.resize(plan_->types.size());
    for (size_t i = 0; i < row->values.size(); ++i) {
      Value& value = row->values[i];
      const TypeId type = plan_->types[i];
      if (value.IsNull() || value.type() == type || type == TypeId::kInvalid ||
          IsVariableLength(type)) {
        continue;
      }
      SLATE_ASSIGN_OR_RETURN(value, CastValue(value, type));
    }
    return row;
  }

  static std::string KeyOf(const Row& row) {
    std::string key;
    for (const Value& value : row.values) AppendHashKey(value, &key);
    return key;
  }

  std::unique_ptr<Executor> left_;
  std::unique_ptr<Executor> right_;
  const LogicalSetOp* plan_;
  bool left_done_ = false;
  std::unordered_set<std::string> other_;
  std::unordered_set<std::string> seen_;
};

}  // namespace

namespace {

// Builds the operator tree for the read side of a plan.
//
// `schema` is threaded down because column references are positions into the
// SCANNED table's schema, which is fixed at the leaf. Once a projection has
// run, positions refer to its output instead -- which is why nothing above a
// projection may reference a base column, and why the binder puts projection
// last in the pipeline.
Result<std::unique_ptr<Executor>> BuildRead(const LogicalOp* op, const ExecutionContext& context,
                                            const Schema** schema, size_t* group_keys,
                                            JoinAlgorithm* chosen_join = nullptr) {
  switch (op->kind) {
    case LogicalOpType::kGet: {
      const auto* get = static_cast<const LogicalGet*>(op);
      *schema = &get->table->schema;
      return std::unique_ptr<Executor>{std::make_unique<SeqScanExecutor>(get->table, context)};
    }
    case LogicalOpType::kIndexScan: {
      const auto* scan = static_cast<const LogicalIndexScan*>(op);
      *schema = &scan->table->schema;
      return std::unique_ptr<Executor>{std::make_unique<IndexScanExecutor>(scan, context)};
    }
    case LogicalOpType::kFilter: {
      const auto* filter = static_cast<const LogicalFilter*>(op);
      SLATE_ASSIGN_OR_RETURN(auto child, BuildRead(op->children[0].get(), context, schema, group_keys, chosen_join));
      return std::unique_ptr<Executor>{std::make_unique<FilterExecutor>(
          std::move(child), filter->predicate, *schema, context, *group_keys)};
    }
    case LogicalOpType::kProjection: {
      const auto* projection = static_cast<const LogicalProjection*>(op);
      std::unique_ptr<Executor> child;
      if (!op->children.empty()) {
        SLATE_ASSIGN_OR_RETURN(child, BuildRead(op->children[0].get(), context, schema, group_keys, chosen_join));
      }
      auto executor = std::make_unique<ProjectionExecutor>(
          std::move(child), projection->expressions, projection->names, *schema, context,
          *group_keys);
      executor->set_visible_columns(projection->visible_columns == 0
                                        ? projection->expressions.size()
                                        : projection->visible_columns);
      return std::unique_ptr<Executor>{std::move(executor)};
    }
    case LogicalOpType::kSort: {
      const auto* sort = static_cast<const LogicalSort*>(op);
      SLATE_ASSIGN_OR_RETURN(auto child, BuildRead(op->children[0].get(), context, schema, group_keys, chosen_join));
      return std::unique_ptr<Executor>{
          std::make_unique<SortExecutor>(std::move(child), sort->keys, *schema, context)};
    }
    case LogicalOpType::kWindow: {
      SLATE_ASSIGN_OR_RETURN(auto child, BuildRead(op->children[0].get(), context, schema, group_keys, chosen_join));
      return MakeWindowExecutor(std::move(child), static_cast<const LogicalWindow*>(op), *schema,
                                context, *group_keys);
    }
    case LogicalOpType::kLimit: {
      const auto* limit = static_cast<const LogicalLimit*>(op);
      SLATE_ASSIGN_OR_RETURN(auto child, BuildRead(op->children[0].get(), context, schema, group_keys, chosen_join));
      return std::unique_ptr<Executor>{
          std::make_unique<LimitExecutor>(std::move(child), limit->limit, limit->offset)};
    }
    case LogicalOpType::kDistinct: {
      SLATE_ASSIGN_OR_RETURN(auto child, BuildRead(op->children[0].get(), context, schema, group_keys, chosen_join));
      return std::unique_ptr<Executor>{std::make_unique<DistinctExecutor>(std::move(child))};
    }
    case LogicalOpType::kDerived: {
      SLATE_ASSIGN_OR_RETURN(auto child, BuildRead(op->children[0].get(), context, schema, group_keys, chosen_join));
      // A grouped query ends here; what reads it sees plain columns.
      *schema = nullptr;
      *group_keys = 0;
      return std::unique_ptr<Executor>{std::make_unique<DerivedExecutor>(
          std::move(child), static_cast<const LogicalDerived*>(op)->names)};
    }
    case LogicalOpType::kSetOp: {
      SLATE_ASSIGN_OR_RETURN(auto left, BuildRead(op->children[0].get(), context, schema, group_keys, chosen_join));
      *group_keys = 0;
      SLATE_ASSIGN_OR_RETURN(auto right, BuildRead(op->children[1].get(), context, schema, group_keys, chosen_join));
      *schema = nullptr;
      *group_keys = 0;
      return std::unique_ptr<Executor>{std::make_unique<SetOpExecutor>(
          std::move(left), std::move(right), static_cast<const LogicalSetOp*>(op))};
    }
    case LogicalOpType::kJoin: {
      const auto* join = static_cast<const LogicalJoin*>(op);
      SLATE_ASSIGN_OR_RETURN(auto left, BuildRead(op->children[0].get(), context, schema,
                                                  group_keys));
      const Schema* right_schema = nullptr;
      SLATE_ASSIGN_OR_RETURN(auto right, BuildRead(op->children[1].get(), context,
                                                   &right_schema, group_keys, chosen_join));
      // Above a join, a row is the concatenation of both inputs and no single
      // table's schema describes it -- which is why the binder resolves columns
      // to flat offsets rather than (table, column) pairs.
      *schema = nullptr;
      // Hash join when the condition yields equijoin keys; nested loops
      // otherwise. Nested-loop is not merely a fallback for correctness -- it is
      // the only option for an inequality or an arbitrary expression.
      if (join->can_hash()) {
        if (chosen_join != nullptr) *chosen_join = JoinAlgorithm::kHash;
        return std::unique_ptr<Executor>{std::make_unique<HashJoinExecutor>(
            std::move(left), std::move(right), join, context)};
      }
      if (chosen_join != nullptr) *chosen_join = JoinAlgorithm::kNestedLoop;
      return std::unique_ptr<Executor>{std::make_unique<NestedLoopJoinExecutor>(
          std::move(left), std::move(right), join, context)};
    }
    case LogicalOpType::kAggregate: {
      const auto* aggregate = static_cast<const LogicalAggregate*>(op);
      SLATE_ASSIGN_OR_RETURN(auto child, BuildRead(op->children[0].get(), context, schema, group_keys, chosen_join));
      // The aggregate reads rows in the SCANNED schema, but everything above it
      // addresses the aggregate's own output row -- so the schema stops
      // applying here.
      auto executor = std::make_unique<AggregateExecutor>(std::move(child), aggregate,
                                                          *schema, context);
      *schema = nullptr;
      *group_keys = aggregate->group_keys.size();
      return std::unique_ptr<Executor>{std::move(executor)};
    }
    default:
      return Status{StatusCode::kInternalError, "not a readable operator"};
  }
}

// Builds a tuple from bound expressions, evaluated with no input row.
// `string_storage` must be a DEQUE, not a vector.
//
// Each Value borrows a string_view into the storage, and a vector reallocates
// as it grows -- invalidating every view already handed out. The symptom was
// memorable: a five-row INSERT produced five rows all showing fragments of the
// LAST name inserted, because only the final push happened to leave its string
// in place. std::deque never moves an element once emplaced.
//
// This is the third appearance of the same hazard in this project (the
// parser's SSO move, the scan's page-pin release, and now this). The pattern is
// always the same: a borrowed view outliving the thing it borrows from. Anywhere
// a Value borrows, the owner must be stable for as long as the Value lives.
Result<std::vector<Value>> EvaluateInsertRow(const std::vector<BoundExpr*>& values,
                                             const ExecutionContext& context,
                                             std::deque<std::string>* string_storage) {
  EvalContext eval;
  eval.parameters = context.parameters;
  eval.string_arena = string_storage;
  eval.subqueries = context.subqueries;
  eval.outer_values = context.outer_values;

  std::vector<Value> row;
  row.reserve(values.size());
  for (const BoundExpr* expr : values) {
    SLATE_ASSIGN_OR_RETURN(const Value value, ExpressionEvaluator::Evaluate(expr, eval));
    row.push_back(value);
  }
  return row;
}

// Converts a row to its columns' types, in place. The tuple and every index are
// then built from the same values: converting for one and not the other is how
// they come to disagree.
Status CoerceRow(const Schema& schema, std::vector<Value>* row) {
  for (size_t i = 0; i < row->size(); ++i) {
    const Column& column = schema.column(static_cast<column_id_t>(i));
    auto converted = CastValue((*row)[i], column.type, column.max_length);
    if (!converted.ok()) {
      return Status{converted.status().code(),
                    "column '" + column.name + "': " + std::string{converted.status().message()}};
    }
    (*row)[i] = converted.value();
  }
  return Status::Ok();
}

// Writes one row and its index entries.
Status InsertRow(TableInfo* table, std::vector<Value>* values, const ExecutionContext& context,
                 QueryResult* result);

// Applies every index on `table` to a row that was just inserted or is about to
// be deleted.
//
// AN INDEX THAT IS NOT MAINTAINED IS WORSE THAN NO INDEX. A missing entry does
// not merely slow a query down -- the planner will choose the index and return
// the wrong answer, silently. The first version of CREATE INDEX here backfilled
// existing rows and then never updated, so a row inserted afterwards was
// invisible to any query that used the index.
Status ApplyToIndexes(TableInfo* table, const std::vector<Value>& row, const RID& rid,
                      const ExecutionContext& context, bool inserting,
                      const std::vector<column_id_t>* changed = nullptr) {
  if (context.catalog == nullptr) return Status::Ok();

  for (IndexInfo* index : context.catalog->GetTableIndexes(table->oid)) {
    // An UPDATE leaves alone any index none of whose columns it sets.
    if (changed != nullptr &&
        std::none_of(index->key_columns.begin(), index->key_columns.end(), [&](column_id_t c) {
          return std::find(changed->begin(), changed->end(), c) != changed->end();
        })) {
      continue;
    }
    std::vector<Value> key_values;
    for (const column_id_t column : index->key_columns) key_values.push_back(row[column]);
    SLATE_ASSIGN_OR_RETURN(KeySchema key_schema,
                           IndexKeySchema(table->schema, index->key_columns));
    SLATE_ASSIGN_OR_RETURN(EncodedKey key,
                           EncodeIndexEntry(key_schema, key_values, index->is_unique, rid));

    BPlusTree tree = BPlusTree::Open(context.pool, index->root_page_id, key_schema);
    tree.set_log(context.pool_log);
    // In the transaction's own chain, so rollback and recovery reverse the entry
    // along with the row.
    if (context.txn != nullptr) tree.set_txn(&context.txn->context());

    if (inserting) {
      const Status inserted = tree.Insert(key, rid);
      // In a non-unique index the key names the row, so finding it already there
      // is not a conflict with another row: it is this row's own entry, left
      // behind by something that changed the heap alone. It says exactly what we
      // were about to write.
      if (!inserted.ok() &&
          (index->is_unique || inserted.code() != StatusCode::kConstraintViolation)) {
        if (inserted.code() != StatusCode::kConstraintViolation) return inserted;
        std::string values;
        for (const Value& value : key_values) {
          if (!values.empty()) values += ", ";
          values += value.ToString();
        }
        return Status{StatusCode::kConstraintViolation,
                      "duplicate key (" + values + ") in unique index '" + index->name + "'"};
      }
    } else {
      // A missing entry on delete is tolerated: the row may predate the index.
      const Status removed = tree.Remove(key);
      if (!removed.ok() && removed.code() != StatusCode::kNotFound) return removed;
    }
  }
  return Status::Ok();
}

Status InsertRow(TableInfo* table, std::vector<Value>* values, const ExecutionContext& context,
                 QueryResult* result) {
  SLATE_RETURN_IF_ERROR(CoerceRow(table->schema, values));
  SLATE_ASSIGN_OR_RETURN(Tuple tuple, Tuple::Build(table->schema, *values));
  TxnContext* txn = context.txn != nullptr ? &context.txn->context() : nullptr;
  SLATE_ASSIGN_OR_RETURN(const RID rid, table->heap->InsertTuple(tuple, txn));
  SLATE_RETURN_IF_ERROR(ApplyToIndexes(table, *values, rid, context, /*inserting=*/true));
  ++result->rows_affected;
  table->AdjustRowEstimate(1);
  return Status::Ok();
}

TxnContext* DdlTxn(const ExecutionContext& context) {
  // Without somewhere to record it, nobody would reload the catalog after a
  // rollback, so the change is made permanent instead.
  return context.ddl != nullptr && context.txn != nullptr ? &context.txn->context() : nullptr;
}

// Creates an index over a table's existing rows and returns how many it holds.
Result<uint64_t> BuildIndex(TableInfo* table, const std::string& name,
                            const std::vector<column_id_t>& columns, bool unique, bool primary,
                            const ExecutionContext& context) {
  // The key schema comes from the indexed columns' types, so an index on
  // (a, b) sorts by a then b -- which is what makes a composite index
  // usable for a prefix of its columns.
  SLATE_ASSIGN_OR_RETURN(KeySchema key_schema, IndexKeySchema(table->schema, columns));

  // Before the build rather than after it: CreateIndex checks too, but only
  // once the whole table has been read.
  if (context.catalog->GetIndex(name) != nullptr) {
    return Status::AlreadyExists("index '" + name + "' already exists");
  }

  // Logged, but outside the transaction: rolling back discards the whole tree
  // rather than emptying it entry by entry.
  SLATE_ASSIGN_OR_RETURN(BPlusTree tree,
                         BPlusTree::Create(context.pool, key_schema, context.pool_log));
  if (context.ddl != nullptr) {
    context.ddl->created.push_back(StorageRef{tree.root_page_id(), /*is_index=*/true});
  }

  // Populate from the existing rows. An index created on a non-empty table
  // that does not backfill is worse than no index: queries would silently
  // miss every row that predates it.
  //
  // BUILT FIRST, REGISTERED LAST. The planner uses any index the catalog
  // lists, so a partial one must never be listed.
  uint64_t rows = 0;
  SeqScanExecutor scan(table, context);
  SLATE_RETURN_IF_ERROR(scan.Init());
  for (;;) {
    SLATE_ASSIGN_OR_RETURN(auto next, scan.NextWithRid());
    if (!next.has_value()) break;
    std::vector<Value> key_values;
    for (const column_id_t column : columns) key_values.push_back(next->first.values[column]);
    SLATE_ASSIGN_OR_RETURN(EncodedKey key,
                           EncodeIndexEntry(key_schema, key_values, unique, next->second));
    const Status inserted = tree.Insert(key, next->second);
    if (!inserted.ok()) {
      if (inserted.code() == StatusCode::kConstraintViolation) {
        return Status{StatusCode::kConstraintViolation,
                      "cannot create a UNIQUE index on '" + name +
                          "': the existing rows contain duplicates"};
      }
      return inserted;
    }
    ++rows;
  }
  SLATE_RETURN_IF_ERROR(context.catalog
                            ->CreateIndex(name, table->oid, tree.root_page_id(), columns, unique,
                                          primary, DdlTxn(context))
                            .status());
  return rows;
}

// A column's DEFAULT as the catalog keeps it; nothing for DEFAULT NULL, which is
// what having none already means.
Result<std::optional<std::string>> DefaultText(const BoundExpr* expr, const Column& column) {
  if (expr == nullptr) return std::optional<std::string>{};
  std::deque<std::string> strings;
  EvalContext eval;
  eval.string_arena = &strings;
  SLATE_ASSIGN_OR_RETURN(const Value value, ExpressionEvaluator::Evaluate(expr, eval));
  if (value.IsNull()) return std::optional<std::string>{};
  SLATE_ASSIGN_OR_RETURN(const Value stored, CastValue(value, column.type, column.max_length));
  return std::optional<std::string>{ValueText(stored)};
}

Status DropTable(const std::string& name, const ExecutionContext& context) {
  if (context.ddl == nullptr) return context.catalog->DropTable(name);
  const TableInfo* table = context.catalog->GetTable(name);
  if (table == nullptr) return Status::NotFound("no such table: " + name);
  std::vector<StorageRef> storage{StorageRef{table->first_page_id, /*is_index=*/false}};
  for (const IndexInfo* index : context.catalog->GetTableIndexes(table->oid)) {
    storage.push_back(StorageRef{index->root_page_id, /*is_index=*/true});
  }
  SLATE_RETURN_IF_ERROR(context.catalog->DropTable(name, DdlTxn(context)));
  context.ddl->dropped.insert(context.ddl->dropped.end(), storage.begin(), storage.end());
  return Status::Ok();
}

// --- constraints -------------------------------------------------------------

Status MeetsChecks(const TableInfo* table, const std::vector<BoundCheck>& checks,
                   const std::vector<Value>& row) {
  if (checks.empty()) return Status::Ok();
  std::deque<std::string> strings;
  EvalContext eval;
  eval.schema = &table->schema;
  eval.row_values = row;
  eval.string_arena = &strings;
  for (const BoundCheck& check : checks) {
    SLATE_ASSIGN_OR_RETURN(const Trilean verdict,
                           ExpressionEvaluator::EvaluatePredicate(check.condition, eval));
    // UNKNOWN passes, unlike in WHERE: a NULL breaks no rule but NOT NULL.
    if (verdict == Trilean::kFalse) {
      return Status{StatusCode::kConstraintViolation, "a row of '" + table->name +
                                                          "' fails CHECK constraint '" +
                                                          check.name + "'"};
    }
  }
  return Status::Ok();
}

// A set of keys, with whatever they are to be changed to. Owns its strings.
class KeySet {
 public:
  struct Entry {
    std::vector<Value> key;
    std::vector<Value> replacement;
  };
  // Ignores a key with a NULL in it, which refers to nothing.
  void Add(const std::vector<Value>& row, const std::vector<column_id_t>& columns,
           const std::vector<Value>* new_row = nullptr) {
    std::string text;
    if (!TextOf(row, columns, &text)) return;
    auto [it, added] = entries_.try_emplace(std::move(text));
    if (!added) return;
    for (const column_id_t column : columns) {
      it->second.key.push_back(Own(row[column]));
      if (new_row != nullptr) it->second.replacement.push_back(Own((*new_row)[column]));
    }
  }
  [[nodiscard]] const Entry* Find(const std::vector<Value>& row,
                                  const std::vector<column_id_t>& columns) const {
    std::string text;
    if (!TextOf(row, columns, &text)) return nullptr;
    const auto it = entries_.find(text);
    return it == entries_.end() ? nullptr : &it->second;
  }
  static bool TextOf(const std::vector<Value>& row, const std::vector<column_id_t>& columns,
                     std::string* text) {
    for (const column_id_t column : columns) {
      if (row[column].IsNull()) return false;
      AppendHashKey(row[column], text);
    }
    return true;
  }
  [[nodiscard]] std::map<std::string, Entry>& entries() { return entries_; }

 private:
  Value Own(const Value& value) {
    if (value.IsNull() || !IsVariableLength(value.type())) return value;
    strings_.emplace_back(value.AsString());
    return Value::Varchar(strings_.back());
  }
  std::map<std::string, Entry> entries_;
  std::deque<std::string> strings_;
};

// Writes rows, and does what the tables' constraints ask in return.
//
// Foreign keys are judged once the whole statement is done, so its rows may refer
// to each other in any order. Rows that refer to a changed one are changed in
// turn from a queue: one row can lead to another through a chain of any length.
class RowWriter {
 public:
  RowWriter(const ExecutionContext& context, QueryResult* result)
      : context_(context), result_(result) {}

  struct Change {
    std::vector<Value> values;
    std::deque<std::string> strings;   // stable addresses; see EvaluateInsertRow
    std::optional<Tuple> tuple;
  };
  using Targets = std::vector<std::pair<RID, Row>>;

  Status Insert(TableInfo* table, std::vector<Value>* values) {
    SLATE_RETURN_IF_ERROR(CoerceRow(table->schema, values));
    SLATE_RETURN_IF_ERROR(Check(table, *values));
    SLATE_RETURN_IF_ERROR(InsertRow(table, values, context_, result_));
    for (const ForeignKeyInfo& key : table->foreign_keys) {
      doubtful_[&key].Add(*values, key.columns);
    }
    return Status::Ok();
  }

  // Every new row is checked before any is written, and every old index entry
  // removed before any new one is added. Row by row, `SET id = id + 1` on a unique
  // column would collide with the neighbour not yet moved.
  Status Update(TableInfo* table, const Targets& targets, std::deque<Change>* changes,
                const std::vector<column_id_t>& columns) {
    TxnContext* txn = context_.txn != nullptr ? &context_.txn->context() : nullptr;
    for (Change& change : *changes) {
      SLATE_RETURN_IF_ERROR(CoerceRow(table->schema, &change.values));
      SLATE_ASSIGN_OR_RETURN(change.tuple, Tuple::Build(table->schema, change.values));
      SLATE_RETURN_IF_ERROR(Check(table, change.values));
    }
    for (const auto& [rid, row] : targets) {
      SLATE_RETURN_IF_ERROR(ApplyToIndexes(table, row.values, rid, context_,
                                           /*inserting=*/false, &columns));
    }
    for (size_t i = 0; i < targets.size(); ++i) {
      const RID rid = targets[i].first;
      SLATE_RETURN_IF_ERROR(table->heap->UpdateTuple(rid, *(*changes)[i].tuple, txn));
      SLATE_RETURN_IF_ERROR(ApplyToIndexes(table, (*changes)[i].values, rid, context_,
                                           /*inserting=*/true, &columns));
    }

    const auto touched = [&](const std::vector<column_id_t>& key) {
      return std::any_of(key.begin(), key.end(), [&](column_id_t c) {
        return std::find(columns.begin(), columns.end(), c) != columns.end();
      });
    };
    for (const ForeignKeyInfo& key : table->foreign_keys) {
      if (!touched(key.columns)) continue;
      for (const Change& change : *changes) doubtful_[&key].Add(change.values, key.columns);
    }
    for (const ForeignKeyInfo* key : References(table)) {
      if (!touched(key->ref_columns)) continue;
      KeySet moved;
      for (size_t i = 0; i < targets.size(); ++i) {
        const std::vector<Value>& before = targets[i].second.values;
        const std::vector<Value>& after = (*changes)[i].values;
        std::string old_text;
        std::string new_text;
        if (KeySet::TextOf(before, key->ref_columns, &old_text) &&
            (!KeySet::TextOf(after, key->ref_columns, &new_text) || old_text != new_text)) {
          moved.Add(before, key->ref_columns, &after);
        }
      }
      SLATE_RETURN_IF_ERROR(Follow(key, key->on_update, /*deleted=*/false, std::move(moved)));
    }
    return Status::Ok();
  }

  Status Delete(TableInfo* table, const Targets& targets) {
    TxnContext* txn = context_.txn != nullptr ? &context_.txn->context() : nullptr;
    for (const auto& [rid, row] : targets) {
      SLATE_RETURN_IF_ERROR(
          ApplyToIndexes(table, row.values, rid, context_, /*inserting=*/false));
      SLATE_RETURN_IF_ERROR(table->heap->DeleteTuple(rid, txn));
      table->AdjustRowEstimate(-1);
    }
    for (const ForeignKeyInfo* key : References(table)) {
      KeySet gone;
      for (const auto& [rid, row] : targets) gone.Add(row.values, key->ref_columns);
      SLATE_RETURN_IF_ERROR(Follow(key, key->on_delete, /*deleted=*/true, std::move(gone)));
    }
    return Status::Ok();
  }

  // Marks every row a table has now as one to look at.
  Status Doubt(TableInfo* table, const ForeignKeyInfo* key) {
    SeqScanExecutor scan(table, context_);
    SLATE_RETURN_IF_ERROR(scan.Init());
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(const auto row, scan.Next());
      if (!row.has_value()) return Status::Ok();
      doubtful_[key].Add(row->values, key->columns);
    }
  }

  // Carries out what is queued, then looks for keys that refer to nothing.
  Status Finish() {
    while (!queue_.empty()) {
      Work work = std::move(queue_.front());
      queue_.pop_front();
      SLATE_RETURN_IF_ERROR(CarryOut(&work));
    }
    for (auto& [key, keys] : doubtful_) {
      for (auto it = keys.entries().begin(); it != keys.entries().end();) {
        SLATE_ASSIGN_OR_RETURN(const bool found, Exists(key, it->second.key));
        it = found ? keys.entries().erase(it) : std::next(it);
      }
      // One whose own row is gone as well does no harm.
      Targets orphans;
      SLATE_RETURN_IF_ERROR(FindReferring(key, keys, /*one=*/true, &orphans));
      if (!orphans.empty()) return Violation(key, orphans.front().second.values);
    }
    return Status::Ok();
  }

 private:
  struct Work {
    const ForeignKeyInfo* key;
    ForeignKeyAction action;
    bool deleted;
    KeySet keys;
  };

  Status Check(const TableInfo* table, const std::vector<Value>& row) const {
    if (table->checks.empty()) return Status::Ok();
    if (context_.checks == nullptr || !context_.checks->contains(table->oid)) {
      return Status{StatusCode::kInternalError, "the CHECKs of '" + table->name + "' are missing"};
    }
    return MeetsChecks(table, context_.checks->at(table->oid), row);
  }

  std::vector<const ForeignKeyInfo*> References(const TableInfo* table) const {
    return context_.catalog != nullptr ? context_.catalog->ReferencesTo(table->oid)
                                       : std::vector<const ForeignKeyInfo*>{};
  }

  Status Follow(const ForeignKeyInfo* key, ForeignKeyAction action, bool deleted, KeySet keys) {
    if (keys.entries().empty()) return Status::Ok();
    if (action == ForeignKeyAction::kNoAction) {
      // Another row may take the key over before the statement ends.
      KeySet& doubtful = doubtful_[key];
      std::vector<column_id_t> all(key->columns.size());
      for (size_t i = 0; i < all.size(); ++i) all[i] = static_cast<column_id_t>(i);
      for (const auto& [text, entry] : keys.entries()) doubtful.Add(entry.key, all);
      return Status::Ok();
    }
    if (action == ForeignKeyAction::kRestrict) {
      // Now, not from the queue: a CASCADE waiting there could take away the very
      // row that stands in the way.
      Targets rows;
      SLATE_RETURN_IF_ERROR(FindReferring(key, keys, /*one=*/true, &rows));
      return rows.empty() ? Status::Ok() : Violation(key, rows.front().second.values);
    }
    queue_.push_back(Work{key, action, deleted, std::move(keys)});
    return Status::Ok();
  }

  Status CarryOut(Work* work) {
    const ForeignKeyInfo* key = work->key;
    TableInfo* table = context_.catalog->GetTable(key->table);
    Targets rows;
    SLATE_RETURN_IF_ERROR(FindReferring(key, work->keys, /*one=*/false, &rows));
    if (rows.empty()) return Status::Ok();
    if (work->action == ForeignKeyAction::kCascade && work->deleted) return Delete(table, rows);

    std::deque<Change> changes;
    for (const auto& [rid, row] : rows) {
      Change& change = changes.emplace_back();
      change.values = row.values;
      const KeySet::Entry* entry = work->keys.Find(row.values, key->columns);
      for (size_t i = 0; i < key->columns.size(); ++i) {
        const Column& column = table->schema.column(key->columns[i]);
        Value value = Value::Null(column.type);
        if (work->action == ForeignKeyAction::kCascade) {
          value = entry->replacement[i];
        } else if (work->action == ForeignKeyAction::kSetDefault &&
                   column.default_text.has_value()) {
          SLATE_ASSIGN_OR_RETURN(value, ParseValue(*column.default_text, column.type,
                                                   column.max_length));
        }
        change.values[key->columns[i]] = value;
      }
    }
    return Update(table, rows, &changes, key->columns);
  }

  // The rows of the referring table that hold any of `keys`, or just one of them.
  Status FindReferring(const ForeignKeyInfo* key, KeySet& keys, bool one, Targets* out) const {
    if (keys.entries().empty()) return Status::Ok();
    TableInfo* table = context_.catalog->GetTable(key->table);

    const IndexInfo* usable = nullptr;
    for (const IndexInfo* index : context_.catalog->GetTableIndexes(table->oid)) {
      const size_t width = key->columns.size();
      if (index->key_columns.size() >= width &&
          std::is_permutation(key->columns.begin(), key->columns.end(),
                              index->key_columns.begin(),
                              index->key_columns.begin() + static_cast<ptrdiff_t>(width))) {
        usable = index;
      }
    }
    if (usable != nullptr) {
      for (const auto& [text, entry] : keys.entries()) {
        SLATE_RETURN_IF_ERROR(LookUp(table, usable, key->columns, entry.key, one, out));
        if (one && !out->empty()) return Status::Ok();
      }
      return Status::Ok();
    }
    SeqScanExecutor scan(table, context_);
    SLATE_RETURN_IF_ERROR(scan.Init());
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(auto next, scan.NextWithRid());
      if (!next.has_value()) return Status::Ok();
      if (keys.Find(next->first.values, key->columns) == nullptr) continue;
      out->emplace_back(next->second, std::move(next->first));
      if (one) return Status::Ok();
    }
  }

  Result<bool> Exists(const ForeignKeyInfo* key, const std::vector<Value>& values) const {
    const IndexInfo* index = context_.catalog->FindUniqueIndex(key->ref_table, key->ref_columns);
    if (index == nullptr) {
      return Status{StatusCode::kInternalError, "foreign key '" + key->name + "' has no index"};
    }
    Targets found;
    SLATE_RETURN_IF_ERROR(LookUp(context_.catalog->GetTable(key->ref_table), index,
                                 key->ref_columns, values, /*one=*/true, &found));
    return !found.empty();
  }

  // Rows whose `columns`, which the index starts with in some order, hold `values`.
  Status LookUp(TableInfo* table, const IndexInfo* index, const std::vector<column_id_t>& columns,
                const std::vector<Value>& values, bool one, Targets* out) const {
    std::vector<BoundConstant> constants(columns.size());
    LogicalIndexScan plan;
    plan.table = table;
    plan.index = const_cast<IndexInfo*>(index);
    for (size_t i = 0; i < columns.size(); ++i) {
      const auto at = std::find(columns.begin(), columns.end(), index->key_columns[i]);
      constants[i].kind = BoundExprType::kConstant;
      constants[i].value = values[static_cast<size_t>(at - columns.begin())];
      constants[i].type = constants[i].value.type();
      plan.key_values.push_back(&constants[i]);
    }
    IndexScanExecutor scan(&plan, context_);
    SLATE_RETURN_IF_ERROR(scan.Init());
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, scan.Next());
      if (!row.has_value()) return Status::Ok();
      out->emplace_back(scan.current_rid(), std::move(*row));
      if (one) return Status::Ok();
    }
  }

  Status Violation(const ForeignKeyInfo* key, const std::vector<Value>& row) const {
    std::string values;
    for (const column_id_t column : key->columns) {
      if (!values.empty()) values += ", ";
      values += row[column].ToString();
    }
    return Status{StatusCode::kConstraintViolation,
                  "a row of '" + context_.catalog->GetTable(key->table)->name + "' refers to (" +
                      values + ") in '" + context_.catalog->GetTable(key->ref_table)->name +
                      "', which would not be there (foreign key '" + key->name + "')"};
  }

  const ExecutionContext& context_;
  QueryResult* result_;
  std::deque<Work> queue_;
  std::map<const ForeignKeyInfo*, KeySet> doubtful_;   // keys that may refer to nothing
};

// Renames change the catalog only. A different set of columns means every stored
// row changes shape, so the table is copied into a new one that takes its place;
// the old storage is freed once the transaction commits, and until then rolling
// back needs nothing but the old catalog rows.
Status CopyTable(const LogicalAlterTable* alter, const ExecutionContext& context);

// Do the rows already in the table meet the constraints it has just been given?
Status CheckExistingRows(const LogicalAlterTable* alter, TableInfo* table,
                         const ExecutionContext& context) {
  if (!alter->new_checks.empty()) {
    SeqScanExecutor scan(table, context);
    SLATE_RETURN_IF_ERROR(scan.Init());
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(const auto row, scan.Next());
      if (!row.has_value()) break;
      SLATE_RETURN_IF_ERROR(MeetsChecks(table, alter->new_checks, row->values));
    }
  }
  QueryResult ignored;
  RowWriter writer(context, &ignored);
  for (size_t i = alter->old_foreign_keys; i < table->foreign_keys.size(); ++i) {
    SLATE_RETURN_IF_ERROR(writer.Doubt(table, &table->foreign_keys[i]));
  }
  return writer.Finish();
}

Status AlterTable(const LogicalAlterTable* alter, const ExecutionContext& context) {
  Catalog* catalog = context.catalog;
  TableInfo* old_table = alter->table;
  // Before trying: a rename that fails halfway has to be undone as well.
  if (context.ddl != nullptr) ++context.ddl->renames;
  switch (alter->action) {
    case AlterAction::kRenameTable:
      SLATE_RETURN_IF_ERROR(
          catalog->RenameTable(old_table->oid, alter->new_name, DdlTxn(context)));
      break;
    case AlterAction::kRenameColumn:
      SLATE_RETURN_IF_ERROR(
          catalog->RenameColumns(old_table->oid, alter->schema, DdlTxn(context)));
      break;
    case AlterAction::kAddConstraint:
    case AlterAction::kDropConstraint: break;
    case AlterAction::kAddColumn:
    case AlterAction::kDropColumn: return CopyTable(alter, context);
  }
  SLATE_RETURN_IF_ERROR(catalog->SetConstraints(old_table->oid, alter->checks,
                                                alter->foreign_keys, DdlTxn(context)));
  SLATE_RETURN_IF_ERROR(CheckExistingRows(alter, old_table, context));
  return Binder::CheckViews(catalog);
}

Status CopyTable(const LogicalAlterTable* alter, const ExecutionContext& context) {
  Catalog* catalog = context.catalog;
  TableInfo* old_table = alter->table;

  std::vector<Column> columns(alter->schema.columns().begin(), alter->schema.columns().end());
  const bool adding = alter->action == AlterAction::kAddColumn;
  Value added;
  if (adding) {
    Column& column = columns.back();
    SLATE_ASSIGN_OR_RETURN(column.default_text, DefaultText(alter->default_value, column));
    if (column.default_text.has_value()) {
      // Borrows from `columns`, which outlives the copying.
      SLATE_ASSIGN_OR_RETURN(added,
                             ParseValue(*column.default_text, column.type, column.max_length));
    }
  }
  SLATE_ASSIGN_OR_RETURN(const Schema schema, Schema::Create(columns));

  const std::string name = old_table->name;
  std::string temporary = name + "~";
  while (catalog->GetTable(temporary) != nullptr) temporary += '~';
  SLATE_ASSIGN_OR_RETURN(TableInfo* table,
                         catalog->CreateTable(temporary, schema, DdlTxn(context)));
  if (context.ddl != nullptr) {
    context.ddl->created.push_back(StorageRef{table->first_page_id, /*is_index=*/false});
  }

  QueryResult copied;
  SeqScanExecutor scan(old_table, context);
  SLATE_RETURN_IF_ERROR(scan.Init());
  for (;;) {
    SLATE_ASSIGN_OR_RETURN(auto row, scan.Next());
    if (!row.has_value()) break;
    if (adding) {
      if (added.IsNull() && !columns.back().nullable) {
        return Status{StatusCode::kConstraintViolation,
                      "column '" + columns.back().name +
                          "' is NOT NULL and the table has rows, so it needs a DEFAULT"};
      }
      row->values.push_back(added);
    } else {
      row->values.erase(row->values.begin() + alter->dropped);
    }
    SLATE_RETURN_IF_ERROR(InsertRow(table, &row->values, context, &copied));
  }

  std::vector<IndexInfo> indexes;
  for (const IndexInfo* index : catalog->GetTableIndexes(old_table->oid)) {
    indexes.push_back(*index);
    if (adding) continue;
    for (column_id_t& column : indexes.back().key_columns) {
      if (column > alter->dropped) --column;   // the dropped one itself is in no index
    }
  }
  // Foreign keys name tables by number, and this one gets a new one: in its own
  // that refer to itself, and in other tables'.
  const auto follow = [&](std::vector<ForeignKeyInfo> keys) {
    for (ForeignKeyInfo& key : keys) {
      if (key.ref_table != old_table->oid) continue;
      key.ref_table = table->oid;
      if (adding) continue;
      for (column_id_t& column : key.ref_columns) {
        if (column > alter->dropped) --column;   // it is in an index, so not this one
      }
    }
    return keys;
  };
  std::set<table_oid_t> referring;
  for (const ForeignKeyInfo* key : catalog->ReferencesTo(old_table->oid)) {
    if (key->table != old_table->oid) referring.insert(key->table);
  }
  for (const table_oid_t oid : referring) {
    const TableInfo* other = catalog->GetTable(oid);
    SLATE_RETURN_IF_ERROR(catalog->SetConstraints(oid, other->checks,
                                                  follow(other->foreign_keys), DdlTxn(context)));
  }
  SLATE_RETURN_IF_ERROR(catalog->SetConstraints(table->oid, alter->checks,
                                                follow(alter->foreign_keys), DdlTxn(context)));
  SLATE_RETURN_IF_ERROR(DropTable(name, context));
  SLATE_RETURN_IF_ERROR(catalog->RenameTable(table->oid, name, DdlTxn(context)));
  for (const IndexInfo& index : indexes) {
    SLATE_RETURN_IF_ERROR(BuildIndex(table, index.name, index.key_columns, index.is_unique,
                                     index.is_primary, context).status());
  }
  SLATE_RETURN_IF_ERROR(CheckExistingRows(alter, table, context));
  return Binder::CheckViews(catalog);
}

// Walks the read plan beneath a DML operator, gathering (rid, row) pairs.
//
// Materialising before mutating is what avoids the Halloween Problem: a row
// moved by its own UPDATE must not be revisited by the same scan.
// `out` holds Rows, which own their strings and are deliberately move-only --
// a copy would duplicate the unique_ptr storage and, before that storage was
// made stable, silently break every borrowed view. Reserving is not enough;
// the elements must be moved into place.
Status CollectTargets(const LogicalOp* op, const ExecutionContext& context,
                      std::vector<std::pair<RID, Row>>* out) {
  // Find the scan at the bottom, and the filter above it if there is one.
  const LogicalOp* cursor = op;
  const BoundExpr* predicate = nullptr;
  if (cursor->kind == LogicalOpType::kFilter) {
    predicate = static_cast<const LogicalFilter*>(cursor)->predicate;
    cursor = cursor->children[0].get();
  }
  const auto keep = [&](Row row, RID rid, const Schema& schema) -> Status {
    if (predicate != nullptr) {
      EvalContext eval;
      eval.schema = &schema;
      eval.parameters = context.parameters;
      eval.row_values = row.values;
      eval.string_arena = &row.computed_strings;
      eval.subqueries = context.subqueries;
      eval.outer_values = context.outer_values;
      SLATE_ASSIGN_OR_RETURN(const Trilean verdict,
                             ExpressionEvaluator::EvaluatePredicate(predicate, eval));
      if (!ExpressionEvaluator::Passes(verdict)) return Status::Ok();
    }
    out->emplace_back(rid, std::move(row));
    return Status::Ok();
  };

  if (cursor->kind == LogicalOpType::kIndexScan) {
    const auto* plan = static_cast<const LogicalIndexScan*>(cursor);
    IndexScanExecutor scan(plan, context);
    SLATE_RETURN_IF_ERROR(scan.Init());
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> next, scan.Next());
      if (!next.has_value()) return Status::Ok();
      SLATE_RETURN_IF_ERROR(keep(std::move(*next), scan.current_rid(), plan->table->schema));
    }
  }
  if (cursor->kind != LogicalOpType::kGet) {
    return Status{StatusCode::kInternalError, "DML expects a scan, optionally filtered"};
  }
  const auto* get = static_cast<const LogicalGet*>(cursor);
  SeqScanExecutor scan(get->table, context);
  SLATE_RETURN_IF_ERROR(scan.Init());
  for (;;) {
    SLATE_ASSIGN_OR_RETURN(auto next, scan.NextWithRid());
    if (!next.has_value()) return Status::Ok();
    SLATE_RETURN_IF_ERROR(keep(std::move(next->first), next->second, get->table->schema));
  }
}

Status RunDml(const LogicalOp* op, const ExecutionContext& context, QueryResult* result) {
  switch (op->kind) {
    case LogicalOpType::kInsert: {
      const auto* insert = static_cast<const LogicalInsert*>(op);
      RowWriter writer(context, result);

      if (insert->from_select()) {
        // The source is MATERIALISED before any row is written.
        //
        // `INSERT INTO t SELECT ... FROM t` would otherwise read rows it is in
        // the middle of writing -- the Halloween Problem again, in its insert
        // form, and here it does not merely double-count but can loop forever
        // as each inserted row feeds the scan.
        const Schema* source_schema = nullptr;
        size_t group_keys = 0;
        SLATE_ASSIGN_OR_RETURN(
            std::unique_ptr<Executor> source,
            BuildRead(insert->children[0].get(), context, &source_schema, &group_keys));
        SLATE_RETURN_IF_ERROR(source->Init());

        std::vector<Row> source_rows;
        for (;;) {
          SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, source->Next());
          if (!row.has_value()) break;
          source_rows.push_back(std::move(*row));
        }

        const Schema& schema = insert->table->schema;
        const auto column_count = static_cast<column_id_t>(schema.column_count());
        for (const Row& row : source_rows) {
          // Build a full-width row: the SELECT supplies the target columns in
          // order, and anything unmentioned gets its DEFAULT.
          std::vector<Value> values = insert->defaults;
          values.resize(column_count);
          for (size_t i = 0; i < insert->target_columns.size() && i < row.values.size(); ++i) {
            values[insert->target_columns[i]] = row.values[i];
          }
          SLATE_RETURN_IF_ERROR(writer.Insert(insert->table, &values));
        }
        return writer.Finish();
      }

      // Every row is computed before any is written, or a subquery on this table
      // in the second row would see the first.
      std::deque<std::string> storage;
      std::vector<std::vector<Value>> rows;
      for (const std::vector<BoundExpr*>& values : insert->rows) {
        SLATE_ASSIGN_OR_RETURN(rows.emplace_back(), EvaluateInsertRow(values, context, &storage));
      }
      for (std::vector<Value>& row : rows) {
        SLATE_RETURN_IF_ERROR(writer.Insert(insert->table, &row));
      }
      return writer.Finish();
    }

    case LogicalOpType::kUpdate: {
      const auto* update = static_cast<const LogicalUpdate*>(op);
      const Schema* schema = &update->table->schema;

      // Collect the RIDs FIRST, then modify.
      //
      // Updating while scanning is the Halloween Problem: a row moved by its
      // own update can be visited again by the same scan and updated twice.
      // `UPDATE t SET x = x + 1` would increment some rows repeatedly.
      std::vector<std::pair<RID, Row>> targets;
      SLATE_RETURN_IF_ERROR(CollectTargets(op->children[0].get(), context, &targets));

      // Every new row is computed before any is written.
      std::deque<RowWriter::Change> changes;
      for (const auto& [rid, row] : targets) {
        EvalContext eval;
        eval.schema = schema;
        eval.parameters = context.parameters;
        eval.row_values = row.values;

        RowWriter::Change& change = changes.emplace_back();
        change.values = row.values;
        eval.string_arena = &change.strings;
        eval.subqueries = context.subqueries;
        eval.outer_values = context.outer_values;
        for (size_t i = 0; i < update->columns.size(); ++i) {
          SLATE_ASSIGN_OR_RETURN(Value value,
                                 ExpressionEvaluator::Evaluate(update->values[i], eval));
          change.values[update->columns[i]] = value;
        }
      }
      RowWriter writer(context, result);
      SLATE_RETURN_IF_ERROR(writer.Update(update->table, targets, &changes, update->columns));
      result->rows_affected += targets.size();
      return writer.Finish();
    }

    case LogicalOpType::kDelete: {
      const auto* remove = static_cast<const LogicalDelete*>(op);

      // Same reasoning as UPDATE: deleting while scanning invalidates the
      // iterator's position.
      std::vector<std::pair<RID, Row>> targets;
      SLATE_RETURN_IF_ERROR(CollectTargets(op->children[0].get(), context, &targets));
      RowWriter writer(context, result);
      SLATE_RETURN_IF_ERROR(writer.Delete(remove->table, targets));
      result->rows_affected += targets.size();
      return writer.Finish();
    }

    case LogicalOpType::kCreateTable: {
      const auto* create = static_cast<const LogicalCreateTable*>(op);
      if (create->already_exists) return Status::Ok();
      std::vector<Column> columns(create->schema.columns().begin(),
                                  create->schema.columns().end());
      for (size_t i = 0; i < columns.size(); ++i) {
        SLATE_ASSIGN_OR_RETURN(columns[i].default_text,
                               DefaultText(create->defaults[i], columns[i]));
      }
      SLATE_ASSIGN_OR_RETURN(const Schema schema, Schema::Create(std::move(columns)));
      SLATE_ASSIGN_OR_RETURN(TableInfo* table,
                             context.catalog->CreateTable(create->table, schema, DdlTxn(context)));
      if (context.ddl != nullptr) {
        context.ddl->created.push_back(StorageRef{table->first_page_id, /*is_index=*/false});
      }
      for (const LogicalCreateTable::Key& key : create->keys) {
        SLATE_RETURN_IF_ERROR(BuildIndex(table, key.index, key.columns, /*unique=*/true,
                                         key.primary, context).status());
      }
      if (!create->checks.empty() || !create->foreign_keys.empty()) {
        std::vector<ForeignKeyInfo> foreign_keys = create->foreign_keys;
        for (ForeignKeyInfo& key : foreign_keys) {
          if (key.ref_table == kInvalidTableOid) key.ref_table = table->oid;
        }
        SLATE_RETURN_IF_ERROR(context.catalog->SetConstraints(
            table->oid, create->checks, std::move(foreign_keys), DdlTxn(context)));
      }
      return Status::Ok();
    }

    case LogicalOpType::kCreateView: {
      const auto* create = static_cast<const LogicalCreateView*>(op);
      if (create->already_exists) return Status::Ok();
      if (context.ddl != nullptr) ++context.ddl->renames;
      return context.catalog->CreateView(create->view, create->definition, DdlTxn(context));
    }

    case LogicalOpType::kDropView: {
      const std::string& name = static_cast<const LogicalDropView*>(op)->view;
      if (name.empty()) return Status::Ok();
      if (context.ddl != nullptr) ++context.ddl->renames;
      return context.catalog->DropView(name, DdlTxn(context));
    }

    case LogicalOpType::kDropTable: {
      const std::string& name = static_cast<const LogicalDropTable*>(op)->table;
      return name.empty() ? Status::Ok() : DropTable(name, context);
    }

    case LogicalOpType::kAlterTable:
      return AlterTable(static_cast<const LogicalAlterTable*>(op), context);

    case LogicalOpType::kDropIndex: {
      const std::string& name = static_cast<const LogicalDropIndex*>(op)->index;
      if (name.empty()) return Status::Ok();
      const IndexInfo* index = context.catalog->GetIndex(name);
      if (index == nullptr) return Status::NotFound("no such index: " + name);
      const StorageRef storage{index->root_page_id, /*is_index=*/true};
      SLATE_RETURN_IF_ERROR(context.catalog->DropIndex(name, DdlTxn(context)));
      if (context.ddl != nullptr) context.ddl->dropped.push_back(storage);
      return Status::Ok();
    }

    case LogicalOpType::kCreateIndex: {
      const auto* create = static_cast<const LogicalCreateIndex*>(op);
      if (create->already_exists) return Status::Ok();
      SLATE_ASSIGN_OR_RETURN(result->rows_affected,
                             BuildIndex(create->table, create->index, create->columns,
                                        create->unique, /*primary=*/false, context));
      return Status::Ok();
    }

    case LogicalOpType::kTransaction:
      return Status{StatusCode::kNotImplemented,
                    "transaction control belongs to the session, not the executor"};

    default:
      return Status{StatusCode::kInternalError, "not a DML operator"};
  }
}

}  // namespace

std::string QueryResult::ToString() const {
  std::string out;
  if (!has_result_set) return std::to_string(rows_affected) + " row(s) affected";
  for (size_t i = 0; i < column_names.size(); ++i) {
    if (i > 0) out += " | ";
    out += column_names[i];
  }
  out += '\n';
  for (const Row& row : rows) {
    for (size_t i = 0; i < row.values.size(); ++i) {
      if (i > 0) out += " | ";
      out += row.values[i].IsNull() ? "NULL" : row.values[i].ToString();
    }
    out += '\n';
  }
  return out;
}

namespace {

// Runs subqueries as the evaluator meets them and keeps what they return, by the
// outer values they were given. One that reads none has a single entry.
class SubqueryRunner final : public SubquerySource {
 public:
  explicit SubqueryRunner(const ExecutionContext& context) : context_(context) {}

  Result<const SubqueryResult*> Get(const BoundSubquery* subquery,
                                    const EvalContext& row) override {
    std::vector<Value> outer_values;
    std::string key;
    for (const BoundExpr* expr : subquery->outer_values) {
      SLATE_ASSIGN_OR_RETURN(const Value value, ExpressionEvaluator::Evaluate(expr, row));
      AppendHashKey(value, &key);
      outer_values.push_back(value);
    }
    Known& known = results_[subquery];
    if (auto it = known.results.find(key); it != known.results.end()) return &it->second;
    if (known.kept >= kMaxKept) known = Known{};

    ExecutionContext inner = context_;
    inner.subqueries = this;
    inner.outer_values = outer_values;
    SLATE_ASSIGN_OR_RETURN(SubqueryResult result, Run(subquery, inner));
    known.kept += 1 + result.values.size() + result.keys.size();
    return &known.results.emplace(std::move(key), std::move(result)).first->second;
  }

 private:
  // Results and the rows in them, per subquery. Past it they are worked out anew.
  static constexpr size_t kMaxKept = 1'000'000;
  struct Known {
    std::unordered_map<std::string, SubqueryResult> results;
    size_t kept = 0;
  };

  static Result<SubqueryResult> Run(const BoundSubquery* subquery,
                                    const ExecutionContext& context) {
    const Schema* schema = nullptr;
    size_t group_keys = 0;
    SLATE_ASSIGN_OR_RETURN(std::unique_ptr<Executor> root,
                           BuildRead(subquery->plan, context, &schema, &group_keys));
    SLATE_RETURN_IF_ERROR(root->Init());

    SubqueryResult result;
    std::vector<Row> rows;
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, root->Next());
      if (!row.has_value()) break;
      result.has_rows = true;
      if (subquery->subquery_kind == SubqueryKind::kExists) return result;   // enough
      rows.push_back(std::move(*row));
      if (subquery->subquery_kind == SubqueryKind::kScalar && rows.size() > 1) {
        return Status::InvalidArgument("a subquery used as a value returned more than one row");
      }
    }

    result.storage.reserve(rows.size());
    for (const Row& row : rows) {
      const Value& value = row.values.front();
      if (value.IsNull()) result.has_null = true;
      if (subquery->subquery_kind == SubqueryKind::kIn) {
        if (value.IsNull()) continue;
        std::string key;
        AppendHashKey(value, &key);
        result.keys.insert(std::move(key));
      } else if (!value.IsNull() && IsVariableLength(value.type())) {
        // Copied: the Row that owns this string is about to go.
        result.storage.emplace_back(value.AsString());
        result.values.push_back(Value::Varchar(result.storage.back()));
      } else {
        result.values.push_back(value);
      }
    }
    return result;
  }

  ExecutionContext context_;
  // Nodes, not elements: a subquery inside a subquery adds entries while an outer
  // one is still being worked out.
  std::map<const BoundSubquery*, Known> results_;
};

}  // namespace

Result<QueryResult> Execute(const LogicalOp* plan, const ExecutionContext& context,
                            const std::vector<std::string>& output_names) {
  SLATE_CHECK(plan != nullptr, "cannot execute a null plan");
  QueryResult result;

  switch (plan->kind) {
    case LogicalOpType::kInsert:
    case LogicalOpType::kUpdate:
    case LogicalOpType::kDelete:
    case LogicalOpType::kCreateTable:
    case LogicalOpType::kDropTable:
    case LogicalOpType::kCreateIndex:
    case LogicalOpType::kDropIndex:
    case LogicalOpType::kAlterTable:
    case LogicalOpType::kCreateView:
    case LogicalOpType::kDropView:
    case LogicalOpType::kTransaction:
      SLATE_RETURN_IF_ERROR(RunDml(plan, context, &result));
      return result;
    default:
      break;
  }

  const Schema* schema = nullptr;
  size_t group_keys = 0;
  JoinAlgorithm chosen = JoinAlgorithm::kNone;
  SLATE_ASSIGN_OR_RETURN(std::unique_ptr<Executor> root,
                         BuildRead(plan, context, &schema, &group_keys, &chosen));
  result.join_algorithm = chosen;
  SLATE_RETURN_IF_ERROR(root->Init());

  result.has_result_set = true;
  result.column_names = output_names.empty() ? root->output_names() : output_names;
  const size_t visible = result.column_names.size();
  for (;;) {
    SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, root->Next());
    if (!row.has_value()) break;
    // Drop any ORDER BY scratch columns now that the sort has consumed them.
    if (visible > 0 && row->values.size() > visible) row->values.resize(visible);
    result.rows.push_back(std::move(*row));
  }
  return result;
}

Result<QueryResult> ExecuteStatement(const BoundStatement& bound,
                                     const ExecutionContext& context) {
  if (bound.explain) {   // describe it; above all, do not run it
    QueryResult result;
    result.has_result_set = true;
    result.column_names = {"plan"};
    Row row;
    row.values.push_back(row.Own(ToSExpression(bound.plan.get())));
    result.rows.push_back(std::move(row));
    return result;
  }
  SubqueryRunner runner(context);
  ExecutionContext outer = context;
  outer.subqueries = &runner;
  outer.checks = &bound.checks;
  return Execute(bound.plan.get(), outer, bound.output_names);
}

}  // namespace slate
