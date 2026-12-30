#include "storage/page/slotted_page.h"

#include <gtest/gtest.h>

#include <map>
#include <random>
#include <string>
#include <vector>

namespace slate {
namespace {

std::vector<std::byte> NewPage(page_id_t id = 5) {
  std::vector<std::byte> page(kPageSize);
  SlottedPage::Initialize(page, id);
  return page;
}
std::span<const std::byte> AsBytes(const std::string& s) {
  return {reinterpret_cast<const std::byte*>(s.data()), s.size()};
}
std::string ToStr(std::span<const std::byte> b) {
  return {reinterpret_cast<const char*>(b.data()), b.size()};
}

TEST(SlottedPage, StartsEmptyAndValid) {
  auto raw = NewPage();
  SlottedPage p{raw};
  EXPECT_EQ(p.slot_count(), 0u);
  EXPECT_EQ(p.LiveCount(), 0u);
  EXPECT_EQ(p.next_page(), kInvalidPageId);
  EXPECT_GT(p.ContiguousFreeSpace(), kPageSize - 100);
  EXPECT_TRUE(p.Validate().ok());
  EXPECT_TRUE(VerifyPage(raw, 5).ok()) << "Initialize must leave a checksummed page";
}

TEST(SlottedPage, InsertAndGet) {
  auto raw = NewPage();
  SlottedPage p{raw};
  const std::string a = "first payload", b = "second";
  const slot_id_t sa = p.Insert(AsBytes(a)).value();
  const slot_id_t sb = p.Insert(AsBytes(b)).value();

  EXPECT_NE(sa, sb);
  EXPECT_EQ(ToStr(p.Get(sa).value()), a);
  EXPECT_EQ(ToStr(p.Get(sb).value()), b);
  EXPECT_EQ(p.State(sa), SlotState::kNormal);
  EXPECT_EQ(p.LiveCount(), 2u);
  EXPECT_TRUE(p.Validate().ok());
}

TEST(SlottedPage, FillsUpAndReportsOutOfRange) {
  auto raw = NewPage();
  SlottedPage p{raw};
  const std::string payload(200, 'x');
  int inserted = 0;
  while (p.Insert(AsBytes(payload)).ok()) ++inserted;

  EXPECT_GT(inserted, 30);
  EXPECT_EQ(p.Insert(AsBytes(payload)).status().code(), StatusCode::kOutOfRange);
  EXPECT_TRUE(p.Validate().ok());
  // Everything inserted must still be readable.
  for (slot_id_t s = 0; s < p.slot_count(); ++s) {
    EXPECT_EQ(ToStr(p.Get(s).value()), payload) << "slot " << s;
  }
}

TEST(SlottedPage, DeleteTombstonesAndPreservesSlotNumbering) {
  auto raw = NewPage();
  SlottedPage p{raw};
  const slot_id_t s0 = p.Insert(AsBytes(std::string("aaa"))).value();
  const slot_id_t s1 = p.Insert(AsBytes(std::string("bbb"))).value();
  const slot_id_t s2 = p.Insert(AsBytes(std::string("ccc"))).value();

  ASSERT_TRUE(p.Delete(s1).ok());
  EXPECT_EQ(p.State(s1), SlotState::kTombstone);
  EXPECT_EQ(p.Get(s1).status().code(), StatusCode::kNotFound);
  EXPECT_FALSE(p.Delete(s1).ok()) << "double delete must be rejected";

  // The surrounding slots keep their numbers: that is what makes RIDs stable.
  EXPECT_EQ(ToStr(p.Get(s0).value()), "aaa");
  EXPECT_EQ(ToStr(p.Get(s2).value()), "ccc");
  EXPECT_EQ(p.LiveCount(), 2u);
  EXPECT_TRUE(p.Validate().ok());
}

TEST(SlottedPage, UpdateInPlaceWhenShrinkingOrEqual) {
  auto raw = NewPage();
  SlottedPage p{raw};
  const slot_id_t s = p.Insert(AsBytes(std::string("original content"))).value();
  ASSERT_TRUE(p.Update(s, AsBytes(std::string("shorter"))).ok());
  EXPECT_EQ(ToStr(p.Get(s).value()), "shorter");
  ASSERT_TRUE(p.Update(s, AsBytes(std::string("equal!!"))).ok());
  EXPECT_EQ(ToStr(p.Get(s).value()), "equal!!");
  EXPECT_TRUE(p.Validate().ok());
}

TEST(SlottedPage, UpdateGrowsUsingFreeSpace) {
  auto raw = NewPage();
  SlottedPage p{raw};
  const slot_id_t s = p.Insert(AsBytes(std::string("small"))).value();
  const std::string bigger(1000, 'z');
  ASSERT_TRUE(p.Update(s, AsBytes(bigger)).ok());
  EXPECT_EQ(ToStr(p.Get(s).value()), bigger);
  EXPECT_TRUE(p.Validate().ok());
}

TEST(SlottedPage, UpdateReportsOutOfRangeWhenItCannotFit) {
  auto raw = NewPage();
  SlottedPage p{raw};
  const std::string filler(2000, 'f');
  const slot_id_t s = p.Insert(AsBytes(std::string("tiny"))).value();
  while (p.Insert(AsBytes(filler)).ok()) {}

  const std::string huge(kPageSize / 2, 'h');
  EXPECT_EQ(p.Update(s, AsBytes(huge)).code(), StatusCode::kOutOfRange);
  EXPECT_EQ(ToStr(p.Get(s).value()), "tiny") << "a failed update must not damage the row";
  EXPECT_TRUE(p.Validate().ok());
}

// ===========================================================================
// THE critical invariant: compaction must not renumber slots, because every
// secondary index stores slot numbers as part of a RID.
// ===========================================================================
TEST(SlottedPage, CompactPreservesSlotNumbersAndContent) {
  auto raw = NewPage();
  SlottedPage p{raw};

  std::map<slot_id_t, std::string> expected;
  for (int i = 0; i < 40; ++i) {
    const std::string payload(50 + (i % 13) * 10, static_cast<char>('A' + i % 26));
    const slot_id_t s = p.Insert(AsBytes(payload)).value();
    expected[s] = payload;
  }
  // Delete every third row to fragment the page.
  int n = 0;
  for (auto it = expected.begin(); it != expected.end();) {
    if (n++ % 3 == 0) {
      ASSERT_TRUE(p.Delete(it->first).ok());
      it = expected.erase(it);
    } else {
      ++it;
    }
  }
  ASSERT_GT(p.FragmentedBytes(), 0u) << "the test failed to fragment the page";

  const uint16_t before = p.ContiguousFreeSpace();
  p.Compact();
  EXPECT_GT(p.ContiguousFreeSpace(), before) << "compaction reclaimed nothing";
  EXPECT_EQ(p.FragmentedBytes(), 0u);
  ASSERT_TRUE(p.Validate().ok());

  for (const auto& [slot, payload] : expected) {
    auto got = p.Get(slot);
    ASSERT_TRUE(got.ok()) << "slot " << slot << " lost by compaction";
    EXPECT_EQ(ToStr(got.value()), payload) << "slot " << slot << " content changed";
  }
}

TEST(SlottedPage, InsertReclaimsEmptySlotsButNotTombstones) {
  auto raw = NewPage();
  SlottedPage p{raw};
  const slot_id_t s0 = p.Insert(AsBytes(std::string("aaa"))).value();
  ASSERT_TRUE(p.Delete(s0).ok());

  const slot_id_t s1 = p.Insert(AsBytes(std::string("bbb"))).value();
  EXPECT_NE(s1, s0) << "a tombstoned slot must not be handed to a different row";
  EXPECT_EQ(p.State(s0), SlotState::kTombstone);
}

TEST(SlottedPage, ForwardPointerRoundTrips) {
  auto raw = NewPage();
  SlottedPage p{raw};
  const slot_id_t s = p.Insert(AsBytes(std::string("a payload big enough"))).value();
  const RID target{9999, 42};

  ASSERT_TRUE(p.SetForward(s, target).ok());
  EXPECT_EQ(p.State(s), SlotState::kForwarded);
  EXPECT_EQ(p.Forward(s).value(), target);
  // Get() on a forwarded slot returns the encoded RID, not a tuple: callers
  // must check the state first.
  EXPECT_EQ(p.Get(s).value().size(), RID::kEncodedSize);
  EXPECT_TRUE(p.Validate().ok());

  EXPECT_FALSE(p.Forward(0xFFFF).ok());
}

// Shadow model: a slotted page is a map from slot id to byte string. Run a
// randomised workload against both and require exact agreement.
TEST(SlottedPage, RandomisedAgreesWithShadowModel) {
  auto raw = NewPage();
  SlottedPage p{raw};
  std::map<slot_id_t, std::string> model;
  std::mt19937_64 rng(20260729);

  for (int step = 0; step < 20000; ++step) {
    const int action = static_cast<int>(rng() % 100);

    if (action < 45) {
      const std::string payload(1 + rng() % 300, static_cast<char>('a' + rng() % 26));
      auto slot = p.Insert(AsBytes(payload));
      if (slot.ok()) {
        model[slot.value()] = payload;
      } else {
        ASSERT_EQ(slot.status().code(), StatusCode::kOutOfRange) << "step " << step;
      }
    } else if (action < 70 && !model.empty()) {
      auto it = model.begin();
      std::advance(it, rng() % model.size());
      const std::string payload(1 + rng() % 300, static_cast<char>('A' + rng() % 26));
      const Status s = p.Update(it->first, AsBytes(payload));
      if (s.ok()) {
        it->second = payload;
      } else {
        ASSERT_EQ(s.code(), StatusCode::kOutOfRange) << "step " << step;
      }
    } else if (action < 90 && !model.empty()) {
      auto it = model.begin();
      std::advance(it, rng() % model.size());
      ASSERT_TRUE(p.Delete(it->first).ok()) << "step " << step;
      model.erase(it);
    } else {
      p.Compact();
    }

    ASSERT_TRUE(p.Validate().ok()) << "structure broke at step " << step;
    ASSERT_EQ(p.LiveCount(), model.size()) << "live count diverged at step " << step;
  }

  for (const auto& [slot, payload] : model) {
    auto got = p.Get(slot);
    ASSERT_TRUE(got.ok()) << "slot " << slot;
    ASSERT_EQ(ToStr(got.value()), payload) << "slot " << slot;
  }
}

// Every byte string must be either rejected or safely readable.
TEST(SlottedPage, ValidateSurvivesRandomBytes) {
  std::mt19937_64 rng(7);
  for (int trial = 0; trial < 3000; ++trial) {
    std::vector<std::byte> raw(kPageSize);
    for (auto& b : raw) b = static_cast<std::byte>(rng());

    ConstSlottedPage p{raw};
    if (!p.Validate().ok()) continue;
    // Passed validation, so every accessor must be memory-safe.
    for (slot_id_t s = 0; s < p.slot_count(); ++s) {
      (void)p.State(s);
      auto got = p.Get(s);
      if (got.ok()) (void)got.value().size();
      if (p.State(s) == SlotState::kForwarded) (void)p.Forward(s);
    }
    (void)p.LiveCount();
    (void)p.FragmentedBytes();
  }
}

TEST(SlottedPage, ValidateCatchesDeliberateCorruption) {
  auto raw = NewPage();
  {
    SlottedPage p{raw};
    ASSERT_TRUE(p.Insert(AsBytes(std::string("payload"))).ok());
    ASSERT_TRUE(p.Validate().ok());
  }
  // Point the slot outside the page.
  StoreU16(raw.data() + ConstSlottedPage::kSlotArrayOffset, kPageSize - 2);
  EXPECT_FALSE(ConstSlottedPage{raw}.Validate().ok());

  // free_ptr swallowing the slot directory.
  auto raw2 = NewPage();
  { SlottedPage p{raw2}; ASSERT_TRUE(p.Insert(AsBytes(std::string("x"))).ok()); }
  StoreU16(raw2.data() + 26, 0);
  EXPECT_FALSE(ConstSlottedPage{raw2}.Validate().ok());
}

// Insert() tidies a page whose free space is in pieces before it adds a slot, and
// nothing in the log says so. Recovery used to give up on such a page instead.
TEST(SlottedPage, RedoOfANewSlotTidiesThePageFirst) {
  for (const bool erased : {false, true}) {
    auto raw = NewPage();
    SlottedPage p{raw};
    const std::string row(100, 'r');
    while (p.ContiguousFreeSpace() >= row.size() + kSlotSize) {
      ASSERT_TRUE(p.Insert(AsBytes(row)).ok());
    }
    // Use up the rest, so that not even a slot fits without tidying.
    const std::string last(p.ContiguousFreeSpace() - kSlotSize, 'l');
    ASSERT_TRUE(p.Insert(AsBytes(last)).ok());
    ASSERT_EQ(p.ContiguousFreeSpace(), 0u);
    ASSERT_TRUE(p.Delete(3).ok());

    const slot_id_t next = p.slot_count();
    const Status done = erased ? p.RedoDeleteAt(next) : p.RedoPlaceAt(next, AsBytes("new row"));
    ASSERT_TRUE(done.ok()) << done.ToString();
    EXPECT_EQ(p.slot_count(), next + 1);
    if (!erased) EXPECT_EQ(ToStr(p.Get(next).value()), "new row");
    EXPECT_EQ(ToStr(p.Get(2).value()), row);
    EXPECT_EQ(p.State(3), SlotState::kTombstone);
    EXPECT_TRUE(p.Validate().ok());
  }
}

TEST(SlottedPage, RedoOfANewSlotIsRefusedWhenThePageIsReallyFull) {
  auto raw = NewPage();
  SlottedPage p{raw};
  ASSERT_TRUE(p.Insert(AsBytes(std::string(p.ContiguousFreeSpace() - kSlotSize, 'x'))).ok());
  const auto before = raw;
  EXPECT_EQ(p.RedoPlaceAt(1, AsBytes("y")).code(), StatusCode::kOutOfRange);
  EXPECT_EQ(p.RedoDeleteAt(1).code(), StatusCode::kOutOfRange);
  EXPECT_EQ(raw, before);
}

// An undone insert leaves its slot behind, and enough of them took the room that
// a deleted row needs when the rest of its transaction is undone.
TEST(SlottedPage, ADeletedRowFitsAgainOnceLaterInsertsAreUndone) {
  auto raw = NewPage();
  SlottedPage p{raw};
  const std::string row(300, 'r');
  while (p.Insert(AsBytes(row)).ok()) {
  }
  const uint16_t rows = p.slot_count();
  std::vector<slot_id_t> small;
  ASSERT_TRUE(p.Delete(4).ok());
  ASSERT_TRUE(p.Delete(static_cast<slot_id_t>(rows - 1)).ok());
  for (;;) {
    auto slot = p.Insert(AsBytes("small"));
    if (!slot.ok()) break;
    small.push_back(slot.value());
  }
  ASSERT_GT(small.size(), 20u);

  for (auto it = small.rbegin(); it != small.rend(); ++it) ASSERT_TRUE(p.RedoDeleteAt(*it).ok());
  for (const int slot : {rows - 1, 4}) {
    const Status back = p.RedoPlaceAt(static_cast<slot_id_t>(slot), AsBytes(row));
    ASSERT_TRUE(back.ok()) << back.ToString();
  }
  EXPECT_EQ(p.LiveCount(), rows);
  for (slot_id_t slot = 0; slot < rows; ++slot) EXPECT_EQ(ToStr(p.Get(slot).value()), row);
  EXPECT_TRUE(p.Validate().ok());
}

}  // namespace
}  // namespace slate
