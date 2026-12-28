#include "cost_model.h"

#include "../common/macros.h"

#include <algorithm>
#include <cmath>

namespace slate {

std::string PlanCost::ToString() const {
  return "cost=" + std::to_string(static_cast<uint64_t>(page_reads)) + " rows=" +
         std::to_string(static_cast<uint64_t>(estimated_rows));
}

PlanCost CostModel::SequentialScan(const TableStats& stats) {
  PlanCost cost;
  // One read per page, sequentially. This is the baseline every other plan is
  // measured against.
  cost.page_reads = static_cast<double>(stats.page_count);
  cost.estimated_rows = static_cast<double>(stats.row_count);
  return cost;
}

PlanCost CostModel::IndexScan(const TableStats& stats, size_t key_columns_matched,
                              bool has_range, bool range_is_bounded, bool index_only) {
  PlanCost cost;

  const auto row_count = static_cast<double>(stats.row_count);

  if (key_columns_matched > 0) {
    // An equality on indexed columns: a small fixed number of rows, not a
    // fraction of the table. Extra equality columns narrow it further, but it
    // is already near one.
    cost.estimated_rows = std::max(1.0, kRowsPerEqualityMatch /
                                            static_cast<double>(key_columns_matched));
    if (has_range) cost.estimated_rows = std::max(1.0, cost.estimated_rows);
  } else if (has_range) {
    // A range genuinely scales with the table.
    cost.estimated_rows = std::max(
        1.0, row_count * (range_is_bounded ? kBoundedRangeSelectivity : kRangeSelectivity));
  } else {
    cost.estimated_rows = row_count;   // a full ordered walk, for ORDER BY
  }

  // Descending the tree, then fetching the matching rows.
  //
  // THE FETCH IS PER PAGE, NOT PER ROW. Charging a random read for every
  // matching row made an equality lookup on a million rows cost 40,000 reads
  // against a 20,001-read scan -- so the model rejected every index at every
  // scale, which is worse than having no model. Matching rows land on at most
  // min(matching_rows, page_count) distinct pages, and that ceiling is what
  // makes an unselective scan lose while a selective one wins.
  const double tree_height =
      std::max(1.0, std::log2(std::max(2.0, static_cast<double>(stats.row_count))) / 8.0);
  const double pages_touched =
      std::min(cost.estimated_rows, static_cast<double>(std::max<uint64_t>(1, stats.page_count)));

  // Once a scan touches most of the table, its reads stop being random in
  // practice: consecutive index entries point at rows that are often on the
  // same or nearby pages, and the OS reads ahead. Charging the full random
  // multiplier regardless made a 30% range cost 4x a full scan, so the planner
  // would never use an index for a range -- the case ranges exist for.
  //
  // The penalty therefore fades as the fraction touched grows: fully selective
  // stays random, fully unselective is sequential.
  const double fraction =
      pages_touched / static_cast<double>(std::max<uint64_t>(1, stats.page_count));
  const double multiplier = 1.0 + (kRandomPageMultiplier - 1.0) * (1.0 - fraction);

  if (index_only) {
    // No heap fetch at all. Index entries are far smaller than rows, so many
    // more fit per page -- estimated at 4x here, which is conservative for a
    // narrow key against a wide row.
    cost.page_reads = tree_height + pages_touched / 4.0;
    return cost;
  }
  cost.page_reads = tree_height + pages_touched * multiplier;
  return cost;
}

PlanCost CostModel::Sort(const PlanCost& input) {
  PlanCost cost = input;
  // N log N comparisons expressed as page reads, so it is comparable with a
  // scan. The absolute number is less important than the fact that sorting is
  // charged AT ALL -- without it, a plan that sorts always looks free next to
  // one that does not.
  const double rows = std::max(1.0, input.estimated_rows);
  cost.page_reads += rows * std::log2(rows) / 100.0;
  return cost;
}

Result<TableStats> CostModel::Gather(TableInfo* table) {
  SLATE_CHECK(table != nullptr, "cannot gather stats for a null table");
  TableStats stats;

  // Counted once, the first time anything asks, and kept up from then on: a full
  // walk for every statement would cost more than the index it helps to choose.
  const int64_t estimate = table->row_estimate.load(std::memory_order_relaxed);
  uint64_t rows = estimate > 0 ? static_cast<uint64_t>(estimate) : 0;
  if (estimate < 0) {
    for (auto it = table->heap->Begin(); it != table->heap->End(); ++it) {
      SLATE_RETURN_IF_ERROR(it.status());
      ++rows;
    }
    table->row_estimate.store(static_cast<int64_t>(rows), std::memory_order_relaxed);
  }
  // Derive pages from rows rather than walking twice; the ratio only has to be
  // right to an order of magnitude for the comparison to hold.
  const uint64_t pages = (rows / 50) + 1;

  stats.row_count = rows;
  stats.page_count = pages;
  return stats;
}

}  // namespace slate
