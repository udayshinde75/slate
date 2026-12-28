// Estimating what a plan will cost.
//
// The planner has real choices now -- table scan, index lookup, range scan,
// forward or reverse -- and until this existed it took the first option that
// fit. That is right when only one option exists and wrong as soon as two do:
// an index scan that matches 90% of a table is slower than reading the table,
// because it walks two structures instead of one and fetches rows in index
// order rather than sequentially.
//
// COST IS IN PAGE READS, not seconds. A page read is the unit that actually
// varies between plans; CPU time per row is roughly constant across access
// methods, so counting it would add noise rather than signal.
#pragma once

#include <slate/config.h>

#include "../catalog/catalog.h"

#include <cstdint>
#include <string>

namespace slate {

// What the planner knows about a table. Deliberately minimal: row count and
// page count are enough to separate "read the table" from "look one row up",
// which is the decision that matters. Column histograms would refine
// selectivity estimates and are a later change.
struct TableStats {
  uint64_t row_count = 0;
  uint64_t page_count = 0;

  [[nodiscard]] double rows_per_page() const {
    return page_count == 0 ? 0.0 : static_cast<double>(row_count) /
                                       static_cast<double>(page_count);
  }
};

struct PlanCost {
  double page_reads = 0;
  double estimated_rows = 0;

  [[nodiscard]] std::string ToString() const;
  [[nodiscard]] bool IsBetterThan(const PlanCost& other) const {
    return page_reads < other.page_reads;
  }
};

class CostModel {
 public:
  // Random access costs more than sequential: a table scan reads pages in file
  // order and the OS reads ahead, while an index scan jumps. The multiplier is
  // a stand-in for that difference, not a measurement -- it is the one number
  // here that should be calibrated against the benchmark rather than reasoned
  // about.
  static constexpr double kRandomPageMultiplier = 4.0;

  // With no histograms, selectivity is guessed from the predicate's SHAPE.
  //
  // An equality is estimated as a FIXED ROW COUNT, not a fraction. That
  // distinction is the difference between a working model and a useless one: a
  // 1% fraction says an equality on a million-row table returns 10,000 rows, so
  // an index never wins at exactly the scale where it matters most. A key
  // lookup returns roughly the same handful of rows whatever the table size --
  // that is what an equality on an indexed column means.
  static constexpr double kRowsPerEqualityMatch = 1.0;

  // A range IS a fraction, because it genuinely scales with the table.
  //
  // 0.30 is the textbook default for an unbounded range and it is PESSIMISTIC
  // for the common case: `WHERE id > 1000` on a table of a million usually
  // matches far less than 30%. With that estimate a range costs about the same
  // as a full scan, so the planner rarely picks an index for one -- which is
  // defensible (30% of a table really is not worth an index) but is a guess
  // standing in for a histogram.
  //
  // A two-sided range is treated as more selective than a one-sided one, which
  // is the one refinement available without statistics.
  static constexpr double kRangeSelectivity = 0.30;
  static constexpr double kBoundedRangeSelectivity = 0.10;

  static PlanCost SequentialScan(const TableStats& stats);

  // `key_columns_matched` is how many of the index's columns have an equality;
  // `has_range` adds a bound on the next one.
  // `index_only` removes the heap fetch entirely: the index pages are still
  // read, but the per-row random access to the table is not.
  static PlanCost IndexScan(const TableStats& stats, size_t key_columns_matched,
                            bool has_range, bool range_is_bounded = false,
                            bool index_only = false);

  // A sort that must buffer its input: N log N comparisons, plus the memory to
  // hold every row. Charged in page reads so it is comparable with a scan.
  static PlanCost Sort(const PlanCost& input);

  // Counts pages by walking the heap's page chain. O(pages), not O(rows), and
  // called once per planned statement rather than per row.
  static Result<TableStats> Gather(TableInfo* table);
};

}  // namespace slate
