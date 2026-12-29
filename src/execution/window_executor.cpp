#include "window_executor.h"

#include "aggregate_state.h"

#include <algorithm>
#include <numeric>
#include <string>
#include <utility>
#include <vector>

namespace slate {
namespace {

using Bound = WindowFrame::Bound;

// An aggregate over a frame whose two ends only ever move forward.
//
// Adding a row is easy, but MIN cannot take one away. So the frame is kept in two
// parts: for the older one, the answer from each row to its end is known in
// advance, and the newer one is a single running answer. When the older part is
// used up, the newer one is turned into it. Each row is handled about twice,
// however wide the frame.
class SlidingAggregate {
 public:
  // `values` are the partition's, or empty for COUNT(*).
  SlidingAggregate(const LogicalAggregate::Aggregate& spec, const std::vector<Value>& values)
      : spec_(spec), values_(values) {}

  // The answer for rows [low, high).
  Result<Value> Over(size_t low, size_t high, Row* row) {
    if (low >= high) return AggregateState{}.Finish(spec_, row);
    if (low >= end_) {
      begin_ = middle_ = end_ = low;
      newer_ = AggregateState{};
    }
    for (; end_ < high; ++end_) SLATE_RETURN_IF_ERROR(Add(end_, &newer_));
    begin_ = std::max(begin_, low);
    if (begin_ > middle_) {
      older_.assign(end_ - begin_, AggregateState{});
      AggregateState running;
      for (size_t i = end_; i-- > begin_;) {
        SLATE_RETURN_IF_ERROR(Add(i, &running));
        older_[i - begin_] = running;
      }
      older_start_ = begin_;
      middle_ = end_;
      newer_ = AggregateState{};
    }
    if (begin_ == middle_) return newer_.Finish(spec_, row);
    AggregateState both = older_[begin_ - older_start_];
    SLATE_RETURN_IF_ERROR(both.Merge(spec_, newer_));
    return both.Finish(spec_, row);
  }

 private:
  Status Add(size_t i, AggregateState* state) const {
    if (spec_.kind == AggregateKind::kCountStar) {
      ++state->count;
      return Status::Ok();
    }
    return values_[i].IsNull() ? Status::Ok() : state->Add(spec_, values_[i]);
  }

  const LogicalAggregate::Aggregate& spec_;
  const std::vector<Value>& values_;
  size_t begin_ = 0;                    // the frame is [begin_, end_)
  size_t middle_ = 0;                   // and this is where its newer part starts
  size_t end_ = 0;
  size_t older_start_ = 0;
  std::vector<AggregateState> older_;   // [i]: rows older_start_ + i up to middle_
  AggregateState newer_;
};

class WindowExecutor final : public Executor {
 public:
  WindowExecutor(std::unique_ptr<Executor> child, const LogicalWindow* plan, const Schema* schema,
                 const ExecutionContext& context, size_t group_keys)
      : child_(std::move(child)), plan_(plan), schema_(schema), context_(context),
        group_keys_(group_keys), names_(child_->output_names()) {
    for (size_t i = 0; i < plan_->functions.size(); ++i) {
      names_.push_back("window" + std::to_string(i));
    }
  }

  Status Init() override {
    SLATE_RETURN_IF_ERROR(child_->Init());
    for (;;) {
      SLATE_ASSIGN_OR_RETURN(std::optional<Row> row, child_->Next());
      if (!row.has_value()) break;
      rows_.push_back(std::move(*row));
    }

    results_.assign(plan_->functions.size(), std::vector<Value>(rows_.size()));
    for (size_t w = 0; w < plan_->windows.size(); ++w) {
      Layout layout;
      SLATE_RETURN_IF_ERROR(Arrange(plan_->windows[w], &layout));
      for (size_t f = 0; f < plan_->functions.size(); ++f) {
        if (plan_->functions[f].window != w) continue;
        SLATE_RETURN_IF_ERROR(Compute(plan_->functions[f], layout, &results_[f]));
      }
    }
    return Status::Ok();
  }

  Result<std::optional<Row>> Next() override {
    if (position_ >= rows_.size()) return std::optional<Row>{};
    Row row = std::move(rows_[position_]);
    for (const std::vector<Value>& column : results_) row.values.push_back(column[position_]);
    ++position_;
    return std::optional<Row>{std::move(row)};
  }

  const std::vector<std::string>& output_names() const override { return names_; }

 private:
  // The rows in a window's order. Partitions are ranges of it, and so are peers:
  // rows of a partition that ORDER BY does not tell apart.
  struct Layout {
    std::vector<size_t> order;             // row numbers
    std::vector<size_t> partition_starts;  // and one past the end
    std::vector<size_t> peers_start;       // for each place in `order`
    std::vector<size_t> peers_end;
  };

  Result<Value> Evaluate(const BoundExpr* expr, size_t row) {
    EvalContext eval;
    eval.schema = schema_;
    eval.parameters = context_.parameters;
    eval.row_values = rows_[row].values;
    eval.string_arena = &rows_[row].computed_strings;
    eval.subqueries = context_.subqueries;
    eval.outer_values = context_.outer_values;
    eval.group_key_count = group_keys_;
    return ExpressionEvaluator::Evaluate(expr, eval);
  }

  Status Arrange(const LogicalWindow::Window& window, Layout* layout) {
    std::vector<std::string> partitions(rows_.size());
    std::vector<std::vector<Value>> keys(rows_.size());
    for (size_t i = 0; i < rows_.size(); ++i) {
      for (const BoundExpr* expr : window.partition_by) {
        SLATE_ASSIGN_OR_RETURN(const Value value, Evaluate(expr, i));
        AppendHashKey(value, &partitions[i]);
      }
      for (const LogicalSort::SortKey& key : window.order_by) {
        SLATE_ASSIGN_OR_RETURN(const Value value, Evaluate(key.expr, i));
        keys[i].push_back(value);
      }
    }
    const auto compare_keys = [&](size_t a, size_t b) {
      for (size_t k = 0; k < window.order_by.size(); ++k) {
        const int order = CompareForSort(keys[a][k], keys[b][k]);
        if (order != 0) return window.order_by[k].descending ? -order : order;
      }
      return 0;
    };
    std::vector<size_t>& order = layout->order;
    order.resize(rows_.size());
    std::iota(order.begin(), order.end(), size_t{0});
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) {
      const int partition = partitions[a].compare(partitions[b]);
      return partition != 0 ? partition < 0 : compare_keys(a, b) < 0;
    });

    layout->peers_start.resize(order.size());
    layout->peers_end.resize(order.size());
    size_t peers = 0;
    for (size_t i = 0; i < order.size(); ++i) {
      const bool new_partition = i == 0 || partitions[order[i]] != partitions[order[i - 1]];
      if (new_partition) layout->partition_starts.push_back(i);
      if (new_partition || compare_keys(order[i - 1], order[i]) != 0) peers = i;
      layout->peers_start[i] = peers;
    }
    layout->partition_starts.push_back(order.size());
    for (size_t i = order.size(); i-- > 0;) {
      const bool last = i + 1 == order.size() || layout->peers_start[i + 1] == i + 1;
      layout->peers_end[i] = last ? i + 1 : layout->peers_end[i + 1];
    }
    return Status::Ok();
  }

  // Row `i` of a partition of `size` rows sees [low, high) of it.
  static std::pair<size_t, size_t> FrameOf(const LogicalWindow::Function& function, size_t i,
                                           size_t size, size_t peers_start, size_t peers_end) {
    const bool rows = function.frame.rows;
    // An offset can be far larger than any partition.
    const auto before = [&](int64_t n) { return std::min(static_cast<size_t>(n), i + 1); };
    const auto after = [&](int64_t n) { return std::min(static_cast<size_t>(n), size - i); };
    size_t low = 0;
    size_t high = size;
    switch (function.frame.start) {
      case Bound::kPreceding:  low = i - std::min(before(function.start_offset), i); break;
      case Bound::kCurrentRow: low = rows ? i : peers_start; break;
      case Bound::kFollowing:  low = i + after(function.start_offset); break;
      default: break;
    }
    switch (function.frame.end) {
      case Bound::kPreceding:  high = i + 1 - before(function.end_offset); break;
      case Bound::kCurrentRow: high = rows ? i + 1 : peers_end; break;
      case Bound::kFollowing:  high = std::min(size, i + after(function.end_offset) + 1); break;
      default: break;
    }
    return {low, high};
  }

  Status Compute(const LogicalWindow::Function& function, const Layout& layout,
                 std::vector<Value>* results) {
    for (size_t p = 0; p + 1 < layout.partition_starts.size(); ++p) {
      SLATE_RETURN_IF_ERROR(ComputePartition(function, layout, layout.partition_starts[p],
                                             layout.partition_starts[p + 1], results));
    }
    return Status::Ok();
  }

  Status ComputePartition(const LogicalWindow::Function& function, const Layout& layout,
                          size_t first, size_t last, std::vector<Value>* results) {
    const size_t size = last - first;
    // The arguments, in the partition's order.
    std::vector<std::vector<Value>> arguments(function.arguments.size());
    for (size_t a = 0; a < arguments.size(); ++a) {
      for (size_t i = first; i < last; ++i) {
        SLATE_ASSIGN_OR_RETURN(const Value value,
                               Evaluate(function.arguments[a], layout.order[i]));
        arguments[a].push_back(value);
      }
    }
    SlidingAggregate sliding(function.aggregate,
                             arguments.empty() ? no_values_ : arguments[0]);
    int64_t dense_rank = 0;

    for (size_t i = 0; i < size; ++i) {
      Row* row = &rows_[layout.order[first + i]];
      const size_t peers_start = layout.peers_start[first + i] - first;
      const size_t peers_end = layout.peers_end[first + i] - first;
      const auto [low, high] = FrameOf(function, i, size, peers_start, peers_end);
      if (peers_start == i) ++dense_rank;

      Value result = Value::Null(function.type);
      switch (function.kind) {
        case WindowFunction::kAggregate: {
          SLATE_ASSIGN_OR_RETURN(result, sliding.Over(low, high, row));
          break;
        }
        case WindowFunction::kRowNumber:
          result = Value::BigInt(static_cast<int64_t>(i + 1));
          break;
        case WindowFunction::kRank:
          result = Value::BigInt(static_cast<int64_t>(peers_start + 1));
          break;
        case WindowFunction::kDenseRank:
          result = Value::BigInt(dense_rank);
          break;
        case WindowFunction::kPercentRank:
          result = Value::Double(size == 1 ? 0.0
                                           : static_cast<double>(peers_start) /
                                                 static_cast<double>(size - 1));
          break;
        case WindowFunction::kCumeDist:
          result = Value::Double(static_cast<double>(peers_end) / static_cast<double>(size));
          break;
        case WindowFunction::kNtile: {
          if (arguments[0][0].IsNull()) break;
          SLATE_ASSIGN_OR_RETURN(const int64_t wanted, arguments[0][0].GetBigInt());
          if (wanted <= 0) return Status::InvalidArgument("NTILE needs a number above 0");
          // The first size % wanted parts have a row more than the others.
          const auto parts = static_cast<uint64_t>(wanted);
          const uint64_t small = size / parts;
          const uint64_t large_rows = (size % parts) * (small + 1);
          result = Value::BigInt(static_cast<int64_t>(
              1 + (i < large_rows ? i / (small + 1) : size % parts + (i - large_rows) / small)));
          break;
        }
        case WindowFunction::kLag:
        case WindowFunction::kLead: {
          int64_t offset = 1;
          if (arguments.size() > 1) {
            if (arguments[1][i].IsNull()) break;
            SLATE_ASSIGN_OR_RETURN(offset, arguments[1][i].GetBigInt());
          }
          Int128 at = offset;
          if (function.kind == WindowFunction::kLag) at = -at;
          at += static_cast<Int128>(i);
          Value value;
          if (at >= 0 && at < static_cast<Int128>(size)) {
            value = arguments[0][static_cast<size_t>(at)];
          } else if (arguments.size() > 2) {
            value = arguments[2][i];
          }
          if (!value.IsNull() && value.type() != function.type && IsNumeric(value.type())) {
            SLATE_ASSIGN_OR_RETURN(value, CastValue(value, function.type));
          }
          if (!value.IsNull()) result = value;
          break;
        }
        case WindowFunction::kFirstValue:
          if (low < high) result = arguments[0][low];
          break;
        case WindowFunction::kLastValue:
          if (low < high) result = arguments[0][high - 1];
          break;
        case WindowFunction::kNthValue: {
          if (arguments[1][i].IsNull()) break;
          SLATE_ASSIGN_OR_RETURN(const int64_t n, arguments[1][i].GetBigInt());
          if (n <= 0) return Status::InvalidArgument("NTH_VALUE needs a number above 0");
          if (low < high && static_cast<uint64_t>(n) <= high - low) {
            result = arguments[0][low + static_cast<size_t>(n) - 1];
          }
          break;
        }
      }
      // A string may be another row's, which can be gone before this one.
      if (function.kind != WindowFunction::kAggregate && !result.IsNull() &&
          IsVariableLength(result.type())) {
        result = row->Own(result.AsString());
      }
      (*results)[layout.order[first + i]] = result;
    }
    return Status::Ok();
  }

  std::unique_ptr<Executor> child_;
  const LogicalWindow* plan_;
  const Schema* schema_;
  ExecutionContext context_;
  size_t group_keys_;
  std::vector<std::string> names_;
  std::vector<Row> rows_;
  std::vector<std::vector<Value>> results_;   // [function][row]
  const std::vector<Value> no_values_;
  size_t position_ = 0;
};

}  // namespace

std::unique_ptr<Executor> MakeWindowExecutor(std::unique_ptr<Executor> child,
                                             const LogicalWindow* plan, const Schema* schema,
                                             const ExecutionContext& context, size_t group_keys) {
  return std::make_unique<WindowExecutor>(std::move(child), plan, schema, context, group_keys);
}

}  // namespace slate
