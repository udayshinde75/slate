#include "executor.h"

#include "../common/macros.h"
#include "../index/b_plus_tree.h"

#include <algorithm>
#include <cstring>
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
    if (iterator_ == table_->heap->End()) return std::optional<Row>{};
    SLATE_RETURN_IF_ERROR(iterator_.status());

    Row row;
    const auto columns = static_cast<column_id_t>(table_->schema.column_count());
    row.values.reserve(columns);
    // Strings in a tuple point into the page, and the page's pin is released
    // when the iterator advances -- so every string is copied out here. Getting
    // this wrong is a use-after-free that only shows under memory pressure.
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

  // The RID of the row most recently returned, which UPDATE and DELETE need.
  [[nodiscard]] RID current_rid() const { return current_rid_; }

  Result<std::optional<std::pair<Row, RID>>> NextWithRid() {
    if (iterator_ == table_->heap->End()) return std::optional<std::pair<Row, RID>>{};
    SLATE_RETURN_IF_ERROR(iterator_.status());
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
  RID current_rid_{};
  RID last_rid_{};
  std::vector<std::string> names_;
};

// Encoded keys compare by memcmp, which is the entire point of the key codec:
// sign(memcmp(EncodeKey(a), EncodeKey(b))) == sign(SqlCompare(a, b)). So a
// range scan needs no type knowledge at all -- it compares bytes.
int CompareEncodedKeys(std::span<const std::byte> a, std::span<const std::byte> b) {
  const size_t common = std::min(a.size(), b.size());
  if (common > 0) {
    const int cmp = std::memcmp(a.data(), b.data(), common);
    if (cmp != 0) return cmp;
  }
  // A prefix sorts before the longer key it prefixes.
  if (a.size() == b.size()) return 0;
  return a.size() < b.size() ? -1 : 1;
}

// The key a row is stored under in an index.
//
// The tree insists on distinct keys, so a non-unique index appends the RID: rows
// sharing a value then get distinct entries that still sort together, and a
// delete removes exactly one row's entry. Every writer must build keys here, or
// a delete looks for a key that an insert never wrote.
Result<EncodedKey> EncodeIndexEntry(const KeySchema& key_schema, const std::vector<Value>& values,
                                    bool unique, const RID& rid) {
  SLATE_ASSIGN_OR_RETURN(EncodedKey key, EncodeKey(key_schema, values));
  if (!unique) AppendRid(rid, &key);
  return key;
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
    std::vector<KeyColumn> key_columns;
    for (size_t i = 0; i < plan_->index->key_columns.size(); ++i) {
      const Column& definition =
          plan_->table->schema.column(plan_->index->key_columns[i]);
      // Position within the KEY, not within the row -- see CREATE INDEX.
      key_columns.push_back(KeyColumn{static_cast<column_id_t>(i), definition.type,
                                      SortOrder::kAscending, NullOrder::kNullsFirst});
    }
    SLATE_ASSIGN_OR_RETURN(key_schema_, KeySchema::Create(std::move(key_columns)));

    EvalContext eval;
    eval.parameters = context_.parameters;
    std::vector<Value> prefix;
    for (const BoundExpr* expr : plan_->key_values) {
      SLATE_ASSIGN_OR_RETURN(Value value, ExpressionEvaluator::Evaluate(expr, eval));
      prefix.push_back(value);
    }

    if (!prefix.empty()) {
      SLATE_ASSIGN_OR_RETURN(prefix_key_, EncodePartial(prefix));
    }

    // A range scan seeks to its lower bound and walks forward until the upper
    // bound is passed. Both bounds are encoded like keys so the comparison is a
    // memcmp on encoded bytes -- which is the whole reason the key codec
    // guarantees sign(memcmp(encode(a), encode(b))) == sign(compare(a, b)).
    if (plan_->lower != nullptr) {
      std::vector<Value> lower_values = prefix;
      SLATE_ASSIGN_OR_RETURN(Value value, ExpressionEvaluator::Evaluate(plan_->lower, eval));
      lower_values.push_back(value);
      SLATE_ASSIGN_OR_RETURN(lower_key_, EncodePartial(lower_values));
      has_lower_ = true;
    }
    if (plan_->upper != nullptr) {
      std::vector<Value> upper_values = prefix;
      SLATE_ASSIGN_OR_RETURN(Value value, ExpressionEvaluator::Evaluate(plan_->upper, eval));
      upper_values.push_back(value);
      SLATE_ASSIGN_OR_RETURN(upper_key_, EncodePartial(upper_values));
      has_upper_ = true;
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
    if (has_lower_ && !plan_->lower_inclusive) start = PastPrefix(std::move(start));

    for (auto it = start.empty() ? tree_->Begin() : tree_->Seek(start);
         it != tree_->End(); ++it) {
      SLATE_RETURN_IF_ERROR(it.status());
      const std::span<const std::byte> key = it.key();

      if (has_upper_) {
        const int cmp = ComparePrefix(key, upper_key_);
        if (cmp > 0 || (cmp == 0 && !plan_->upper_inclusive)) break;
      }
      // Past the equality prefix means past every row this scan can match --
      // entries are ordered, so there is nothing further to find. With no
      // prefix (an ordered full walk for ORDER BY) there is nothing to leave.
      if (ComparePrefix(key, prefix_key_) != 0) break;

      Collect(it);
    }
    return Status::Ok();
  }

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
    if (!start.empty() && (!has_upper_ || plan_->upper_inclusive)) {
      start = PastPrefix(std::move(start));
    }

    for (auto it = start.empty() ? tree_->Last() : tree_->SeekLast(start);
         it != tree_->End(); --it) {
      SLATE_RETURN_IF_ERROR(it.status());
      const std::span<const std::byte> key = it.key();

      // SeekLast lands ON a unique index's exact match, so an exclusive upper
      // bound still has to skip it.
      if (has_upper_ && !plan_->upper_inclusive && ComparePrefix(key, upper_key_) == 0) continue;
      if (has_lower_) {
        const int cmp = ComparePrefix(key, lower_key_);
        if (cmp < 0 || (cmp == 0 && !plan_->lower_inclusive)) break;
      }
      if (ComparePrefix(key, prefix_key_) != 0) break;

      Collect(it);
    }
    return Status::Ok();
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
      eval.subquery_results = context_.subquery_results;

      SLATE_ASSIGN_OR_RETURN(const Trilean verdict,
                             ExpressionEvaluator::EvaluatePredicate(predicate_, eval));
      // Only TRUE passes. UNKNOWN is rejected exactly like FALSE, which is what
      // makes `WHERE x = NULL` return nothing.
      if (ExpressionEvaluator::Passes(verdict)) return row;
    }
  }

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
    eval.subquery_results = context_.subquery_results;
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
        // NULLs sort first ascending, last descending -- consistent with the
        // key codec, so an index-ordered scan and a sort agree.
        if (left.value().IsNull() && right.value().IsNull()) continue;
        if (left.value().IsNull()) return !key.descending;
        if (right.value().IsNull()) return key.descending;

        const Trilean less =
            ExpressionEvaluator::CompareValues(BinaryOp::kLess, left.value(), right.value());
        const Trilean greater =
            ExpressionEvaluator::CompareValues(BinaryOp::kGreater, left.value(), right.value());
        if (less == Trilean::kTrue) return !key.descending;
        if (greater == Trilean::kTrue) return key.descending;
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
      eval.subquery_results = context_.subquery_results;
      // The right input's columns start at 0 in its own row, but the join keys
      // were bound against the CONCATENATED row -- so probing uses an offset.
      std::vector<Value> padded(plan_->left_columns, Value{});
      for (const Value& value : row->values) padded.push_back(value);
      eval.row_values = padded;

      SLATE_ASSIGN_OR_RETURN(const std::string key, MakeKey(plan_->right_keys, eval));
      // A NULL key never matches anything, including another NULL, so those
      // rows are not indexed at all -- they can only appear via outer-join
      // padding.
      if (key.empty()) {
        unmatched_right_.push_back(std::move(*row));
        continue;
      }
      build_[key].push_back(std::move(*row));
      matched_.emplace(key, false);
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
        SLATE_ASSIGN_OR_RETURN(Row combined,
                               Combine(*left_row_, (*bucket_)[bucket_position_++]));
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
      eval.subquery_results = context_.subquery_results;
      eval.row_values = left_row_->values;
      SLATE_ASSIGN_OR_RETURN(const std::string key, MakeKey(plan_->left_keys, eval));
      if (key.empty()) continue;   // NULL key: no match possible

      auto found = build_.find(key);
      if (found == build_.end()) continue;
      bucket_ = &found->second;
      left_matched_ = true;
      matched_[key] = true;
    }
  }

  const std::vector<std::string>& output_names() const override { return names_; }

 private:
  // Renders the join key. Returns empty when any key value is NULL, because a
  // NULL never equals anything -- not even another NULL.
  Result<std::string> MakeKey(const std::vector<BoundExpr*>& keys, const EvalContext& eval) {
    std::string key;
    for (const BoundExpr* expr : keys) {
      SLATE_ASSIGN_OR_RETURN(const Value value, ExpressionEvaluator::Evaluate(expr, eval));
      if (value.IsNull()) return std::string{};
      key += '\x02';
      key += value.ToString();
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

    // Rows whose key never matched, plus rows with a NULL key, which by
    // definition matched nothing.
    while (bucket_iterator_ != build_.end()) {
      const std::string& key = bucket_iterator_->first;
      std::vector<Row>& rows = bucket_iterator_->second;
      if (!matched_[key] && unmatched_position_ < rows.size()) {
        Row out = PadLeft(rows[unmatched_position_++]);
        return std::optional<Row>{std::move(out)};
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
  std::map<std::string, std::vector<Row>> build_;
  std::map<std::string, bool> matched_;
  std::vector<Row> unmatched_right_;    // NULL keys: never match
  std::optional<Row> left_row_;
  std::vector<Row>* bucket_ = nullptr;
  size_t bucket_position_ = 0;
  bool left_matched_ = false;
  std::map<std::string, std::vector<Row>>::iterator bucket_iterator_ = build_.end();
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

      // The group key, rendered. Same technique as Distinct: obviously correct,
      // and an encoded key is the faster version when it matters.
      std::string key;
      std::vector<Value> key_values;
      for (const BoundExpr* expr : plan_->group_keys) {
        SLATE_ASSIGN_OR_RETURN(Value value, ExpressionEvaluator::Evaluate(expr, eval));
        key += value.IsNull() ? "\x01" : "\x02" + value.ToString();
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
          ++accumulator.count;
          continue;
        }
        SLATE_ASSIGN_OR_RETURN(const Value value,
                               ExpressionEvaluator::Evaluate(spec.argument, eval));
        // Every aggregate except COUNT(*) SKIPS NULLs. That is why
        // COUNT(*) and COUNT(column) differ, and it is the single most
        // commonly misunderstood thing about aggregates.
        if (value.IsNull()) continue;

        if (spec.distinct) {
          const std::string rendered = value.ToString();
          if (!accumulator.seen.insert(rendered).second) continue;
        }

        ++accumulator.count;
        if (spec.kind == AggregateKind::kSum || spec.kind == AggregateKind::kAvg) {
          auto number = value.GetDouble();
          if (!number.ok()) return number.status();
          accumulator.sum += number.value();
        } else if (spec.kind == AggregateKind::kMin || spec.kind == AggregateKind::kMax) {
          const bool take = !accumulator.has_extreme ||
                            ExpressionEvaluator::CompareValues(
                                spec.kind == AggregateKind::kMin ? BinaryOp::kLess
                                                                 : BinaryOp::kGreater,
                                value, accumulator.extreme) == Trilean::kTrue;
          if (take) {
            accumulator.has_extreme = true;
            if (IsVariableLength(value.type())) {
              accumulator.extreme_storage = std::string{value.AsString()};
              accumulator.extreme = Value::Varchar(accumulator.extreme_storage);
            } else {
              accumulator.extreme = value;
            }
          }
        }
      }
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
      const LogicalAggregate::Aggregate& spec = plan_->aggregates[i];
      const Accumulator& accumulator = group.accumulators[i];
      switch (spec.kind) {
        case AggregateKind::kCount:
        case AggregateKind::kCountStar:
          row.values.push_back(Value::BigInt(static_cast<int64_t>(accumulator.count)));
          break;
        case AggregateKind::kSum:
          // SUM over no rows is NULL, not 0. COUNT is the only aggregate that
          // returns a number when it saw nothing.
          row.values.push_back(accumulator.count == 0
                                   ? Value::Null(spec.type)
                                   : (spec.type == TypeId::kBigInt
                                          ? Value::BigInt(static_cast<int64_t>(accumulator.sum))
                                          : Value::Double(accumulator.sum)));
          break;
        case AggregateKind::kAvg:
          row.values.push_back(accumulator.count == 0
                                   ? Value::Null(TypeId::kDouble)
                                   : Value::Double(accumulator.sum /
                                                   static_cast<double>(accumulator.count)));
          break;
        case AggregateKind::kMin:
        case AggregateKind::kMax:
          if (!accumulator.has_extreme) {
            row.values.push_back(Value::Null(spec.type));
          } else if (IsVariableLength(accumulator.extreme.type())) {
            row.values.push_back(row.Own(accumulator.extreme.AsString()));
          } else {
            row.values.push_back(accumulator.extreme);
          }
          break;
      }
    }
    return std::optional<Row>{std::move(row)};
  }

  const std::vector<std::string>& output_names() const override { return names_; }

 private:
  struct Accumulator {
    uint64_t count = 0;
    double sum = 0;
    Value extreme;
    std::string extreme_storage;
    bool has_extreme = false;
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

      // Keyed on the rendered row. Adequate and obviously correct; a hash of
      // the encoded values is the faster version and belongs with the hash
      // aggregate in phase 11.
      std::string key;
      for (const Value& value : row->values) {
        key += value.IsNull() ? "\x01NULL" : "\x02" + value.ToString();
      }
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
Result<Tuple> BuildInsertTuple(const Schema& schema, const std::vector<BoundExpr*>& values,
                               const ExecutionContext& context,
                               std::deque<std::string>* string_storage) {
  EvalContext eval;
  eval.parameters = context.parameters;

  std::vector<Value> row;
  row.reserve(values.size());
  for (const BoundExpr* expr : values) {
    SLATE_ASSIGN_OR_RETURN(Value value, ExpressionEvaluator::Evaluate(expr, eval));
    if (!value.IsNull() && IsVariableLength(value.type())) {
      // The Value borrows; the storage must outlive Tuple::Build, and a
      // temporary would dangle -- which is exactly the bug Value::Varchar(&&)
      // is deleted to prevent.
      string_storage->emplace_back(value.AsString());
      value = Value::Varchar(string_storage->back());
    }
    row.push_back(value);
  }
  return Tuple::Build(schema, row);
}

// Applies every index on `table` to a row that was just inserted or is about to
// be deleted.
//
// AN INDEX THAT IS NOT MAINTAINED IS WORSE THAN NO INDEX. A missing entry does
// not merely slow a query down -- the planner will choose the index and return
// the wrong answer, silently. The first version of CREATE INDEX here backfilled
// existing rows and then never updated, so a row inserted afterwards was
// invisible to any query that used the index.
Status ApplyToIndexes(TableInfo* table, const std::vector<Value>& row, const RID& rid,
                      const ExecutionContext& context, bool inserting) {
  if (context.catalog == nullptr) return Status::Ok();

  for (IndexInfo* index : context.catalog->GetTableIndexes(table->oid)) {
    std::vector<KeyColumn> key_columns;
    std::vector<Value> key_values;
    for (size_t i = 0; i < index->key_columns.size(); ++i) {
      const column_id_t column = index->key_columns[i];
      const Column& definition = table->schema.column(column);
      // Position within the KEY, not within the row -- see CREATE INDEX.
      key_columns.push_back(KeyColumn{static_cast<column_id_t>(i), definition.type,
                                      SortOrder::kAscending, NullOrder::kNullsFirst});
      key_values.push_back(row[column]);
    }
    SLATE_ASSIGN_OR_RETURN(KeySchema key_schema, KeySchema::Create(std::move(key_columns)));
    SLATE_ASSIGN_OR_RETURN(EncodedKey key,
                           EncodeIndexEntry(key_schema, key_values, index->is_unique, rid));

    BPlusTree tree = BPlusTree::Open(context.pool, index->root_page_id, key_schema);
    tree.set_log(context.pool_log, index->oid);
    // In the transaction's own chain, so rollback and recovery reverse the entry
    // along with the row.
    if (context.txn != nullptr) tree.set_txn(&context.txn->context());
    Catalog* catalog = context.catalog;
    const index_oid_t oid = index->oid;
    tree.set_root_changed_handler(
        [catalog, oid](page_id_t root) { return catalog->UpdateIndexRoot(oid, root); });

    if (inserting) {
      const Status inserted = tree.Insert(key, rid);
      // In a non-unique index the key names the row, so finding it already there
      // is not a conflict with another row: it is this row's own entry, left
      // behind by something that changed the heap alone. It says exactly what we
      // were about to write.
      if (!inserted.ok() &&
          (index->is_unique || inserted.code() != StatusCode::kConstraintViolation)) {
        return inserted;
      }
    } else {
      // A missing entry on delete is tolerated: the row may predate the index.
      const Status removed = tree.Remove(key);
      if (!removed.ok() && removed.code() != StatusCode::kNotFound) return removed;
    }
  }
  return Status::Ok();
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
  if (cursor->kind != LogicalOpType::kGet) {
    return Status{StatusCode::kInternalError, "DML expects a scan, optionally filtered"};
  }
  const auto* get = static_cast<const LogicalGet*>(cursor);

  SeqScanExecutor scan(get->table, context);
  SLATE_RETURN_IF_ERROR(scan.Init());
  for (;;) {
    SLATE_ASSIGN_OR_RETURN(auto next, scan.NextWithRid());
    if (!next.has_value()) break;
    if (predicate != nullptr) {
      EvalContext eval;
      eval.schema = &get->table->schema;
      eval.parameters = context.parameters;
      eval.row_values = next->first.values;
      SLATE_ASSIGN_OR_RETURN(const Trilean verdict,
                             ExpressionEvaluator::EvaluatePredicate(predicate, eval));
      if (!ExpressionEvaluator::Passes(verdict)) continue;
    }
    out->emplace_back(next->second, std::move(next->first));
  }
  return Status::Ok();
}

Status RunDml(const LogicalOp* op, const ExecutionContext& context, QueryResult* result) {
  switch (op->kind) {
    case LogicalOpType::kInsert: {
      const auto* insert = static_cast<const LogicalInsert*>(op);
      TxnContext* txn = context.txn != nullptr ? &context.txn->context() : nullptr;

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
          // order, and anything unmentioned becomes NULL.
          std::vector<Value> values(column_count, Value{});
          for (size_t i = 0; i < insert->target_columns.size() && i < row.values.size(); ++i) {
            values[insert->target_columns[i]] = row.values[i];
          }
          for (column_id_t i = 0; i < column_count; ++i) {
            if (values[i].IsNull() && !schema.column(i).nullable) {
              return Status{StatusCode::kConstraintViolation,
                            "column '" + schema.column(i).name + "' is NOT NULL"};
            }
          }
          SLATE_ASSIGN_OR_RETURN(Tuple tuple, Tuple::Build(schema, values));
          SLATE_ASSIGN_OR_RETURN(const RID rid,
                                 insert->table->heap->InsertTuple(tuple, txn));
          SLATE_RETURN_IF_ERROR(
              ApplyToIndexes(insert->table, values, rid, context, /*inserting=*/true));
          ++result->rows_affected;
        }
        return Status::Ok();
      }

      for (const std::vector<BoundExpr*>& values : insert->rows) {
        std::deque<std::string> storage;
        SLATE_ASSIGN_OR_RETURN(
            Tuple tuple, BuildInsertTuple(insert->table->schema, values, context, &storage));
        SLATE_ASSIGN_OR_RETURN(const RID rid, insert->table->heap->InsertTuple(tuple, txn));

        // Index maintenance, in the same statement as the row itself.
        std::vector<Value> row_values;
        EvalContext eval;
        eval.parameters = context.parameters;
        for (const BoundExpr* expr : values) {
          SLATE_ASSIGN_OR_RETURN(Value value, ExpressionEvaluator::Evaluate(expr, eval));
          row_values.push_back(value);
        }
        SLATE_RETURN_IF_ERROR(
            ApplyToIndexes(insert->table, row_values, rid, context, /*inserting=*/true));
        ++result->rows_affected;
      }
      return Status::Ok();
    }

    case LogicalOpType::kUpdate: {
      const auto* update = static_cast<const LogicalUpdate*>(op);
      const Schema* schema = &update->table->schema;
      TxnContext* txn = context.txn != nullptr ? &context.txn->context() : nullptr;

      // Collect the RIDs FIRST, then modify.
      //
      // Updating while scanning is the Halloween Problem: a row moved by its
      // own update can be visited again by the same scan and updated twice.
      // `UPDATE t SET x = x + 1` would increment some rows repeatedly.
      std::vector<std::pair<RID, Row>> targets;
      SLATE_RETURN_IF_ERROR(CollectTargets(op->children[0].get(), context, &targets));

      for (const auto& [rid, row] : targets) {
        EvalContext eval;
        eval.schema = schema;
        eval.parameters = context.parameters;
        eval.row_values = row.values;

        std::vector<Value> updated = row.values;
        std::deque<std::string> storage;   // stable addresses; see BuildInsertTuple
        for (size_t i = 0; i < update->columns.size(); ++i) {
          SLATE_ASSIGN_OR_RETURN(Value value,
                                 ExpressionEvaluator::Evaluate(update->values[i], eval));
          if (!value.IsNull() && IsVariableLength(value.type())) {
            storage.emplace_back(value.AsString());
            value = Value::Varchar(storage.back());
          }
          updated[update->columns[i]] = value;
        }
        SLATE_ASSIGN_OR_RETURN(Tuple tuple, Tuple::Build(*schema, updated));
        // Remove the OLD key before writing, add the new one after: an update
        // that changes an indexed column moves the entry, and doing it in the
        // other order would delete the entry just inserted.
        SLATE_RETURN_IF_ERROR(
            ApplyToIndexes(update->table, row.values, rid, context, /*inserting=*/false));
        SLATE_RETURN_IF_ERROR(update->table->heap->UpdateTuple(rid, tuple, txn));
        SLATE_RETURN_IF_ERROR(
            ApplyToIndexes(update->table, updated, rid, context, /*inserting=*/true));
        ++result->rows_affected;
      }
      return Status::Ok();
    }

    case LogicalOpType::kDelete: {
      const auto* remove = static_cast<const LogicalDelete*>(op);
      TxnContext* txn = context.txn != nullptr ? &context.txn->context() : nullptr;

      // Same reasoning as UPDATE: deleting while scanning invalidates the
      // iterator's position.
      std::vector<std::pair<RID, Row>> targets;
      SLATE_RETURN_IF_ERROR(CollectTargets(op->children[0].get(), context, &targets));
      for (const auto& [rid, row] : targets) {
        SLATE_RETURN_IF_ERROR(
            ApplyToIndexes(remove->table, row.values, rid, context, /*inserting=*/false));
        SLATE_RETURN_IF_ERROR(remove->table->heap->DeleteTuple(rid, txn));
        ++result->rows_affected;
      }
      return Status::Ok();
    }

    case LogicalOpType::kCreateTable: {
      const auto* create = static_cast<const LogicalCreateTable*>(op);
      return context.catalog->CreateTable(create->table, create->schema).status();
    }
    case LogicalOpType::kDropTable:
      return context.catalog->DropTable(static_cast<const LogicalDropTable*>(op)->table);

    case LogicalOpType::kCreateIndex: {
      const auto* create = static_cast<const LogicalCreateIndex*>(op);

      // The key schema comes from the indexed columns' types, so an index on
      // (a, b) sorts by a then b -- which is what makes a composite index
      // usable for a prefix of its columns.
      std::vector<KeyColumn> key_columns;
      // KeyColumn's ordinal indexes the KEY VALUE array, not the table's
      // schema -- so it is the position within this index, not the column's
      // position in the row. Passing the table ordinal made a composite index
      // on (id, age) ask for key value 2 when only 2 were supplied.
      for (size_t i = 0; i < create->columns.size(); ++i) {
        const Column& definition = create->table->schema.column(create->columns[i]);
        key_columns.push_back(KeyColumn{static_cast<column_id_t>(i), definition.type,
                                        SortOrder::kAscending, NullOrder::kNullsFirst});
      }
      SLATE_ASSIGN_OR_RETURN(KeySchema key_schema, KeySchema::Create(std::move(key_columns)));

      // An index is not rolled back with the transaction that creates it. Built
      // from rows this transaction has changed but not committed, it would keep
      // describing them after a ROLLBACK put the old ones back.
      if (context.txn != nullptr && context.txn->has_changes()) {
        return Status::InvalidArgument(
            "CREATE INDEX cannot follow other changes in the same transaction; COMMIT first");
      }

      // Before the build rather than after it: CreateIndex checks too, but only
      // once the whole table has been read.
      if (context.catalog->GetIndex(create->index) != nullptr) {
        return Status::AlreadyExists("index '" + create->index + "' already exists");
      }

      SLATE_ASSIGN_OR_RETURN(BPlusTree tree,
                             BPlusTree::Create(context.pool, key_schema, context.pool_log));

      // Populate from the existing rows. An index created on a non-empty table
      // that does not backfill is worse than no index: queries would silently
      // miss every row that predates it.
      //
      // BUILT FIRST, REGISTERED LAST. The planner uses any index the catalog
      // lists, so registering before the backfill meant that a duplicate -- or a
      // crash -- partway through left a partial index answering queries. Failing
      // here instead leaks the unreferenced pages, which is waste rather than
      // wrong answers.
      SeqScanExecutor scan(create->table, context);
      SLATE_RETURN_IF_ERROR(scan.Init());
      for (;;) {
        SLATE_ASSIGN_OR_RETURN(auto next, scan.NextWithRid());
        if (!next.has_value()) break;
        std::vector<Value> key_values;
        for (const column_id_t column : create->columns) {
          key_values.push_back(next->first.values[column]);
        }
        SLATE_ASSIGN_OR_RETURN(EncodedKey key, EncodeIndexEntry(key_schema, key_values,
                                                                create->unique, next->second));
        const Status inserted = tree.Insert(key, next->second);
        if (!inserted.ok()) {
          if (inserted.code() == StatusCode::kConstraintViolation) {
            return Status{StatusCode::kConstraintViolation,
                          "cannot create a UNIQUE index on '" + create->index +
                              "': the existing rows contain duplicates"};
          }
          return inserted;
        }
        ++result->rows_affected;
      }
      // The root is read only now: it moves whenever the backfill splits it.
      return context.catalog
          ->CreateIndex(create->index, create->table->oid, tree.root_page_id(), create->columns,
                        create->unique)
          .status();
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

// Runs one subquery plan to completion and reduces it to a single column.
Result<SubqueryResult> MaterializeSubquery(const LogicalOp* plan,
                                           const ExecutionContext& context) {
  SLATE_ASSIGN_OR_RETURN(QueryResult rows, Execute(plan, context, {}));

  SubqueryResult result;
  result.has_rows = !rows.rows.empty();
  result.storage.reserve(rows.rows.size());
  for (const Row& row : rows.rows) {
    if (row.values.empty()) continue;
    const Value& value = row.values.front();
    if (value.IsNull()) {
      result.has_null = true;
      result.values.push_back(Value{});
      continue;
    }
    if (IsVariableLength(value.type())) {
      // Copied: the Row that owns this string is destroyed with `rows`.
      result.storage.emplace_back(value.AsString());
      result.values.push_back(Value::Varchar(result.storage.back()));
    } else {
      result.values.push_back(value);
    }
  }
  return result;
}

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
  if (bound.subquery_plans.empty()) {
    return Execute(bound.plan.get(), context, bound.output_names);
  }

  // Evaluate every subquery first, then run the outer plan with the results in
  // hand. `storage` must outlive the map because SubqueryResult's strings are
  // borrowed by the Values beside them -- the same ownership rule as everywhere
  // else a Value borrows.
  std::map<const void*, SubqueryResult> results;
  for (const std::unique_ptr<LogicalOp>& subplan : bound.subquery_plans) {
    ExecutionContext inner = context;
    inner.subquery_results = nullptr;   // no nesting yet
    SLATE_ASSIGN_OR_RETURN(SubqueryResult result, MaterializeSubquery(subplan.get(), inner));
    results.emplace(static_cast<const void*>(subplan.get()), std::move(result));
  }

  ExecutionContext outer = context;
  outer.subquery_results = &results;
  return Execute(bound.plan.get(), outer, bound.output_names);
}

}  // namespace slate
