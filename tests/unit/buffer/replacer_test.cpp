#include "buffer/replacer/replacer.h"

#include <gtest/gtest.h>

#include "buffer/replacer/clock_replacer.h"
#include "buffer/replacer/lru_k_replacer.h"
#include "buffer/replacer/lru_replacer.h"

#include <cstdio>
#include <memory>
#include <random>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace slate {
namespace {

// ===========================================================================
// Conformance suite: every policy must satisfy the same contract.
//
// This is what makes the Liskov substitution principle a compile-and-run check
// instead of a slogan. Adding a fourth policy means adding one line here and
// inheriting ~10 tests.
// ===========================================================================
template <typename T>
class ReplacerConformance : public ::testing::Test {
 protected:
  std::unique_ptr<Replacer> Make(size_t frames) { return std::make_unique<T>(frames); }
};

using AllReplacers = ::testing::Types<LruReplacer, ClockReplacer, LruKReplacer>;
TYPED_TEST_SUITE(ReplacerConformance, AllReplacers);

TYPED_TEST(ReplacerConformance, EmptyReplacerEvictsNothing) {
  auto r = this->Make(8);
  EXPECT_EQ(r->Size(), 0u);
  EXPECT_FALSE(r->Evict().has_value());
}

TYPED_TEST(ReplacerConformance, NeverEvictsANonEvictableFrame) {
  auto r = this->Make(8);
  for (frame_id_t f = 0; f < 8; ++f) {
    r->RecordAccess(f);
    r->SetEvictable(f, false);
  }
  EXPECT_EQ(r->Size(), 0u);
  EXPECT_FALSE(r->Evict().has_value()) << "returned a pinned frame";
}

TYPED_TEST(ReplacerConformance, SizeTracksEvictableCount) {
  auto r = this->Make(8);
  for (frame_id_t f = 0; f < 5; ++f) {
    r->RecordAccess(f);
    r->SetEvictable(f, true);
  }
  EXPECT_EQ(r->Size(), 5u);

  r->SetEvictable(2, false);
  EXPECT_EQ(r->Size(), 4u);
  r->SetEvictable(2, false);  // idempotent
  EXPECT_EQ(r->Size(), 4u);
  r->SetEvictable(2, true);
  EXPECT_EQ(r->Size(), 5u);
}

TYPED_TEST(ReplacerConformance, EvictReturnsEachFrameExactlyOnce) {
  auto r = this->Make(16);
  for (frame_id_t f = 0; f < 16; ++f) {
    r->RecordAccess(f);
    r->SetEvictable(f, true);
  }
  std::set<frame_id_t> seen;
  for (int i = 0; i < 16; ++i) {
    auto v = r->Evict();
    ASSERT_TRUE(v.has_value()) << "ran dry after " << i << " evictions";
    EXPECT_TRUE(seen.insert(*v).second) << "frame " << *v << " evicted twice";
  }
  EXPECT_FALSE(r->Evict().has_value());
  EXPECT_EQ(r->Size(), 0u);
}

TYPED_TEST(ReplacerConformance, EvictedFrameIsNoLongerEvictable) {
  auto r = this->Make(4);
  r->RecordAccess(1);
  r->SetEvictable(1, true);
  ASSERT_EQ(r->Evict().value(), 1u);
  EXPECT_EQ(r->Size(), 0u);
  EXPECT_FALSE(r->Evict().has_value());
}

TYPED_TEST(ReplacerConformance, RemoveForgetsAFrame) {
  auto r = this->Make(4);
  for (frame_id_t f = 0; f < 3; ++f) {
    r->RecordAccess(f);
    r->SetEvictable(f, true);
  }
  r->Remove(1);
  EXPECT_EQ(r->Size(), 2u);
  while (auto v = r->Evict()) EXPECT_NE(*v, 1u) << "removed frame came back";
}

TYPED_TEST(ReplacerConformance, RemoveIsSafeOnUnknownAndPinnedFrames) {
  auto r = this->Make(4);
  r->Remove(3);  // never seen
  EXPECT_EQ(r->Size(), 0u);
  r->RecordAccess(0);
  r->SetEvictable(0, false);
  r->Remove(0);
  EXPECT_EQ(r->Size(), 0u);
}

TYPED_TEST(ReplacerConformance, FrameCanBeReintroducedAfterEviction) {
  auto r = this->Make(4);
  r->RecordAccess(2);
  r->SetEvictable(2, true);
  ASSERT_EQ(r->Evict().value(), 2u);

  r->RecordAccess(2);
  r->SetEvictable(2, true);
  EXPECT_EQ(r->Size(), 1u);
  EXPECT_EQ(r->Evict().value(), 2u);
}

// Randomised: whatever the policy, the set of evictable frames it reports must
// always match a plain model of the same operations.
TYPED_TEST(ReplacerConformance, RandomisedAgreesWithModel) {
  constexpr size_t kFrames = 32;
  auto r = this->Make(kFrames);
  std::set<frame_id_t> model;
  std::mt19937_64 rng(20260729);

  for (int step = 0; step < 20000; ++step) {
    const auto f = static_cast<frame_id_t>(rng() % kFrames);
    switch (rng() % 4) {
      case 0:
        r->RecordAccess(f);
        break;
      case 1:
        r->SetEvictable(f, true);
        model.insert(f);
        break;
      case 2:
        r->SetEvictable(f, false);
        model.erase(f);
        break;
      case 3: {
        auto victim = r->Evict();
        ASSERT_EQ(victim.has_value(), !model.empty()) << "step " << step;
        if (victim) {
          ASSERT_TRUE(model.count(*victim)) << "step " << step << ": evicted non-evictable frame "
                                            << *victim;
          model.erase(*victim);
        }
        break;
      }
      default:
        break;
    }
    ASSERT_EQ(r->Size(), model.size()) << "step " << step << ": size diverged";
  }
}

// ===========================================================================
// Policy-specific behaviour
// ===========================================================================

TEST(LruReplacer, EvictsLeastRecentlyUsed) {
  LruReplacer r(4);
  for (frame_id_t f = 0; f < 4; ++f) {
    r.RecordAccess(f);
    r.SetEvictable(f, true);
  }
  r.RecordAccess(0);  // 0 becomes most recent, so 1 is now the oldest
  EXPECT_EQ(r.Evict().value(), 1u);
  EXPECT_EQ(r.Evict().value(), 2u);
  EXPECT_EQ(r.Evict().value(), 3u);
  EXPECT_EQ(r.Evict().value(), 0u);
}

TEST(ClockReplacer, GivesASecondChanceToReferencedFrames) {
  ClockReplacer r(3);
  // Introduce all three without setting a reference bit, so the test controls
  // exactly which frame is "referenced". (Touching them all normally would set
  // every bit, and second-chance would be indistinguishable from FIFO.)
  for (frame_id_t f = 0; f < 3; ++f) {
    r.RecordAccess(f, AccessType::kScan);
    r.SetEvictable(f, true);
  }
  r.RecordAccess(1);  // only frame 1 earns a reference bit

  // The hand takes 0, spends 1's second chance clearing its bit, takes 2, and
  // only comes back for 1 on the next pass.
  EXPECT_EQ(r.Evict().value(), 0u);
  EXPECT_EQ(r.Evict().value(), 2u);
  EXPECT_EQ(r.Evict().value(), 1u) << "the referenced frame must survive longest";
}

TEST(ClockReplacer, ScanAccessesDoNotEarnASecondChance) {
  ClockReplacer r(4);
  for (frame_id_t f = 0; f < 4; ++f) {
    r.RecordAccess(f, AccessType::kScan);
    r.SetEvictable(f, true);
  }
  // No reference bits were set, so eviction proceeds in hand order with no
  // wasted sweep.
  EXPECT_EQ(r.Evict().value(), 0u);
  EXPECT_EQ(r.Evict().value(), 1u);
}

// The property LRU-K exists for: a page seen only once is evicted before a
// page seen twice, no matter which was touched more recently.
TEST(LruKReplacer, PrefersFramesWithFewerThanKAccesses) {
  LruKReplacer r(4, /*k=*/2);
  r.RecordAccess(0);
  r.RecordAccess(0);  // frame 0 has full history
  r.RecordAccess(1);  // frame 1 seen once
  r.SetEvictable(0, true);
  r.SetEvictable(1, true);
  r.RecordAccess(0);  // and 0 is *older* by last-touch than nothing else

  EXPECT_EQ(r.Evict().value(), 1u) << "the single-access frame must go first";
  EXPECT_EQ(r.Evict().value(), 0u);
}

TEST(LruKReplacer, AmongColdFramesEvictsTheOldest) {
  LruKReplacer r(4, 2);
  r.RecordAccess(0);
  r.RecordAccess(1);
  r.RecordAccess(2);
  for (frame_id_t f = 0; f < 3; ++f) r.SetEvictable(f, true);
  EXPECT_EQ(r.Evict().value(), 0u);
  EXPECT_EQ(r.Evict().value(), 1u);
  EXPECT_EQ(r.Evict().value(), 2u);
}

// Without damping, a scan that touches a page twice in quick succession would
// promote it to full K-history and defeat the whole policy.
TEST(LruKReplacer, CorrelatedAccessesCountAsOne) {
  LruKReplacer damped(4, /*k=*/2, /*correlated_period=*/100);
  damped.RecordAccess(0);
  damped.RecordAccess(0);  // within the window: does not earn a second history entry
  damped.RecordAccess(1);
  damped.SetEvictable(0, true);
  damped.SetEvictable(1, true);
  // Both are still "cold", so the oldest goes first.
  EXPECT_EQ(damped.Evict().value(), 0u);

  LruKReplacer undamped(4, 2, 0);
  undamped.RecordAccess(0);
  undamped.RecordAccess(0);  // undamped: frame 0 now has full history
  undamped.RecordAccess(1);
  undamped.SetEvictable(0, true);
  undamped.SetEvictable(1, true);
  EXPECT_EQ(undamped.Evict().value(), 1u) << "without damping, 0 is protected";
}

// ===========================================================================
// Behavioural regression: LRU-K must actually beat LRU on the workload it
// exists for. Locking this in means a future "optimization" that quietly
// breaks scan resistance fails the build instead of silently costing hit rate.
// ===========================================================================
namespace {

double SimulateHitRate(ReplacerPolicy policy, size_t frames,
                       const std::vector<std::pair<uint32_t, AccessType>>& trace) {
  ReplacerConfig cfg;
  cfg.num_frames = frames;
  cfg.k = 2;
  cfg.correlated_period = 8;
  auto r = MakeReplacer(policy, cfg);

  std::unordered_map<uint32_t, frame_id_t> resident;
  std::vector<uint32_t> frame_to_page(frames, UINT32_MAX);
  std::vector<frame_id_t> free_frames;
  for (size_t i = 0; i < frames; ++i) free_frames.push_back(static_cast<frame_id_t>(i));

  uint64_t hits = 0;
  for (const auto& [page, type] : trace) {
    auto it = resident.find(page);
    if (it != resident.end()) {
      ++hits;
      r->RecordAccess(it->second, type);
      continue;
    }
    frame_id_t fid;
    if (!free_frames.empty()) {
      fid = free_frames.back();
      free_frames.pop_back();
    } else {
      fid = r->Evict().value();
      resident.erase(frame_to_page[fid]);
    }
    frame_to_page[fid] = page;
    resident[page] = fid;
    r->RecordAccess(fid, type);
    r->SetEvictable(fid, true);
  }
  return static_cast<double>(hits) / static_cast<double>(trace.size());
}

}  // namespace

TEST(ScanResistance, LruKBeatsLruWhenAScanCutsThroughAHotSet) {
  // 300 hot pages accessed repeatedly, interrupted by scans over a 5000-page
  // table. LRU promotes every scan page and flushes the hot set; LRU-K sees
  // each scan page only once and reclaims it immediately.
  std::vector<std::pair<uint32_t, AccessType>> trace;
  std::mt19937_64 rng(20260729);
  uint32_t cursor = 0;
  while (trace.size() < 200000) {
    for (int i = 0; i < 100; ++i) {
      trace.emplace_back(static_cast<uint32_t>(rng() % 300), AccessType::kLookup);
    }
    for (int i = 0; i < 200; ++i) {
      trace.emplace_back(300 + (cursor++ % 5000), AccessType::kScan);
    }
  }

  const double lru = SimulateHitRate(ReplacerPolicy::kLru, 400, trace);
  const double lruk = SimulateHitRate(ReplacerPolicy::kLruK, 400, trace);

  std::printf("[ scan-mix ] LRU %.1f%%  vs  LRU-K %.1f%%\n", lru * 100, lruk * 100);
  EXPECT_GT(lruk, lru * 1.25) << "LRU-K lost its scan resistance: LRU=" << lru
                              << " LRU-K=" << lruk;
}

TEST(ReplacerFactory, BuildsEveryPolicy) {
  for (auto policy : {ReplacerPolicy::kLru, ReplacerPolicy::kClock, ReplacerPolicy::kLruK}) {
    ReplacerConfig cfg;
    cfg.num_frames = 8;
    auto r = MakeReplacer(policy, cfg);
    ASSERT_NE(r, nullptr);
    EXPECT_STREQ(r->Name(), ReplacerPolicyName(policy));
  }
}

}  // namespace
}  // namespace slate
