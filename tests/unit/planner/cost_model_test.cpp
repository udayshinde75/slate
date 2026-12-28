// The cost model decides which access path runs. These tests pin down the
// DECISIONS, not the numbers -- the constants are guesses awaiting calibration,
// but the ordering between plans has to be right at every scale.
#include "planner/cost_model.h"

#include <gtest/gtest.h>

#include <algorithm>

namespace slate {
namespace {

TableStats Table(uint64_t rows) {
  TableStats stats;
  stats.row_count = rows;
  stats.page_count = std::max<uint64_t>(1, (rows / 50) + 1);
  return stats;
}

// ===========================================================================
// The decision that matters most: an equality lookup must beat a full scan on
// a large table. An earlier version of this model failed here at EVERY size,
// because it estimated equality selectivity as a FRACTION -- so a "1% match" on
// a million rows meant 10,000 rows and an index never won.
// ===========================================================================
TEST(CostModel, EqualityLookupBeatsAScanOnLargeTables) {
  for (uint64_t rows : {10'000ull, 100'000ull, 1'000'000ull}) {
    const TableStats stats = Table(rows);
    const PlanCost index = CostModel::IndexScan(stats, 1, false);
    const PlanCost scan = CostModel::SequentialScan(stats);
    EXPECT_TRUE(index.IsBetterThan(scan))
        << rows << " rows: index " << index.ToString() << " vs scan " << scan.ToString();
  }
}

// An equality returns roughly the same few rows whatever the table size --
// that is what an equality on an indexed column means.
TEST(CostModel, EqualityRowEstimateDoesNotGrowWithTheTable) {
  const PlanCost small = CostModel::IndexScan(Table(100), 1, false);
  const PlanCost large = CostModel::IndexScan(Table(1'000'000), 1, false);
  EXPECT_LT(large.estimated_rows, 10.0)
      << "a key lookup on a million rows should not estimate thousands of matches";
  EXPECT_NEAR(small.estimated_rows, large.estimated_rows, 1.0);
}

// A tiny table fits in one page, so reading it IS the cheapest plan. A model
// that prefers an index here is wrong, however convenient for testing.
TEST(CostModel, ScanWinsOnTinyTables) {
  const TableStats stats = Table(5);
  EXPECT_FALSE(CostModel::IndexScan(stats, 1, false).IsBetterThan(
      CostModel::SequentialScan(stats)));
}

TEST(CostModel, MoreEqualityColumnsAreNoWorse) {
  const TableStats stats = Table(100'000);
  const PlanCost one = CostModel::IndexScan(stats, 1, false);
  const PlanCost two = CostModel::IndexScan(stats, 2, false);
  EXPECT_LE(two.estimated_rows, one.estimated_rows)
      << "(a = 1 AND b = 2) cannot match more rows than (a = 1)";
}

// A range genuinely scales with the table, unlike an equality.
TEST(CostModel, RangeEstimateGrowsWithTheTable) {
  EXPECT_LT(CostModel::IndexScan(Table(1'000), 0, true).estimated_rows,
            CostModel::IndexScan(Table(100'000), 0, true).estimated_rows);
}

TEST(CostModel, BoundedRangesAreMoreSelectiveThanOpenOnes) {
  const TableStats stats = Table(100'000);
  EXPECT_LT(CostModel::IndexScan(stats, 0, true, /*bounded=*/true).estimated_rows,
            CostModel::IndexScan(stats, 0, true, /*bounded=*/false).estimated_rows);
}

// A scan that touches most of the table stops being random in practice:
// consecutive index entries point at nearby pages and the OS reads ahead.
// Without this, a 30% range cost 4x a full scan and no range ever used an index.
TEST(CostModel, UnselectiveScansAreNotChargedFullRandomCost) {
  const TableStats stats = Table(100'000);
  const PlanCost wide = CostModel::IndexScan(stats, 0, true);
  const PlanCost scan = CostModel::SequentialScan(stats);
  EXPECT_LT(wide.page_reads, scan.page_reads * CostModel::kRandomPageMultiplier)
      << "a wide range should not be charged the full random penalty";
}

// Sorting must cost SOMETHING, or a plan that sorts looks free beside one that
// does not -- and the planner would never prefer an index that avoids a sort.
TEST(CostModel, SortIsNotFree) {
  PlanCost input;
  input.page_reads = 100;
  input.estimated_rows = 10'000;
  EXPECT_GT(CostModel::Sort(input).page_reads, input.page_reads);
}

TEST(CostModel, SortCostGrowsWithInputSize) {
  PlanCost small;
  small.estimated_rows = 100;
  PlanCost large;
  large.estimated_rows = 1'000'000;
  EXPECT_LT(CostModel::Sort(small).page_reads, CostModel::Sort(large).page_reads);
}

TEST(CostModel, HandlesEmptyAndSingleRowTables) {
  // Must not divide by zero or return a negative cost.
  for (uint64_t rows : {0ull, 1ull}) {
    const TableStats stats = Table(rows);
    EXPECT_GE(CostModel::SequentialScan(stats).page_reads, 0.0);
    const PlanCost index = CostModel::IndexScan(stats, 1, false);
    EXPECT_GE(index.page_reads, 0.0);
    EXPECT_GE(index.estimated_rows, 1.0) << "an estimate of zero rows would make any plan free";
  }
}

}  // namespace
}  // namespace slate
