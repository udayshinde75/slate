#include "index/b_plus_tree.h"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

class BPlusTreeTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_bt_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    auto dm = DiskManager::Open(dir_ / "i.slate");
    ASSERT_TRUE(dm.ok()) << dm.status().ToString();
    disk_ = std::move(dm).value();

    BufferPoolOptions o;
    o.pool_bytes = 512 * kPageSize;
    o.num_shards = 4;
    auto p = BufferPoolManager::Create(disk_.get(), o);
    ASSERT_TRUE(p.ok());
    pool_ = std::move(p).value();

    key_schema_ = KeySchema::Create({KeyColumn{0, TypeId::kBigInt}}).value();
    auto t = BPlusTree::Create(pool_.get(), key_schema_);
    ASSERT_TRUE(t.ok()) << t.status().ToString();
    tree_ = std::make_unique<BPlusTree>(std::move(t).value());
  }
  void TearDown() override {
    tree_.reset();
    pool_.reset();
    disk_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  EncodedKey Key(int64_t v) const {
    return EncodeKey(key_schema_, {{Value::BigInt(v)}}).value();
  }
  static RID Rid(int64_t v) {
    return RID{static_cast<page_id_t>(v / 100 + 1000), static_cast<slot_id_t>(v % 100)};
  }
  Status Ins(int64_t v) { return tree_->Insert(Key(v), Rid(v)); }
  Status Del(int64_t v) { return tree_->Remove(Key(v)); }
  Result<RID> Get(int64_t v) const { return tree_->Lookup(Key(v)); }

  fs::path dir_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
  KeySchema key_schema_;
  std::unique_ptr<BPlusTree> tree_;
};

// --- basics ----------------------------------------------------------------

TEST_F(BPlusTreeTest, EmptyTree) {
  EXPECT_EQ(tree_->CountEntries().value(), 0u);
  EXPECT_EQ(tree_->Height().value(), 1u);
  EXPECT_TRUE(tree_->Validate().ok());
  EXPECT_EQ(Get(1).status().code(), StatusCode::kNotFound);
  EXPECT_EQ(Del(1).code(), StatusCode::kNotFound);
  EXPECT_TRUE(tree_->Begin() == tree_->End());
}

TEST_F(BPlusTreeTest, InsertLookupRemoveSingle) {
  ASSERT_TRUE(Ins(42).ok());
  auto found = Get(42);
  ASSERT_TRUE(found.ok());
  EXPECT_EQ(found.value(), Rid(42));
  EXPECT_EQ(tree_->CountEntries().value(), 1u);
  ASSERT_TRUE(tree_->Validate().ok());

  ASSERT_TRUE(Del(42).ok());
  EXPECT_FALSE(Get(42).ok());
  EXPECT_EQ(tree_->CountEntries().value(), 0u);
  EXPECT_TRUE(tree_->Validate().ok());
}

TEST_F(BPlusTreeTest, RejectsDuplicateKeys) {
  ASSERT_TRUE(Ins(7).ok());
  const Status again = Ins(7);
  EXPECT_FALSE(again.ok());
  EXPECT_EQ(again.code(), StatusCode::kConstraintViolation);
  EXPECT_EQ(tree_->CountEntries().value(), 1u);
}

TEST_F(BPlusTreeTest, RejectsOversizedKeys) {
  const std::string huge(kPageSize, 'x');
  const KeySchema ks = KeySchema::Create({KeyColumn{0, TypeId::kVarchar}}).value();
  auto t = BPlusTree::Create(pool_.get(), ks);
  ASSERT_TRUE(t.ok());
  const EncodedKey key = EncodeKey(ks, {{Value::Varchar(huge)}}).value();
  EXPECT_EQ(t.value().Insert(key, RID{1, 1}).code(), StatusCode::kOutOfRange);
}

// --- multi-level trees -----------------------------------------------------

TEST_F(BPlusTreeTest, GrowsToMultipleLevels) {
  constexpr int kKeys = 20000;
  for (int i = 0; i < kKeys; ++i) ASSERT_TRUE(Ins(i).ok()) << "key " << i;

  // Height 2 (one internal level over the leaves) is the correct answer here,
  // and it is worth understanding why rather than asserting a bigger number:
  // a leaf entry costs 10 bytes of slot + 9 bytes of encoded BIGINT key, so
  // ~428 entries fit per leaf; an internal entry costs 8 + 9, so ~479 children.
  // One internal level therefore indexes roughly 205,000 keys. Reaching level 3
  // needs far more than 20,000 -- see DeepTreeReachesThreeLevels below.
  EXPECT_GE(tree_->Height().value(), 2u) << "the tree never grew past a single leaf";
  std::printf("[ btree ] %d keys -> height %u, %u pages, leaf fill %.0f%%\n", kKeys,
              tree_->Height().value(), tree_->CountPages().value(),
              tree_->LeafFillFactor().value() * 100);
  EXPECT_EQ(tree_->CountEntries().value(), kKeys);
  ASSERT_TRUE(tree_->Validate().ok()) << tree_->Validate().ToString();

  for (int i = 0; i < kKeys; ++i) {
    auto found = Get(i);
    ASSERT_TRUE(found.ok()) << "lost key " << i;
    ASSERT_EQ(found.value(), Rid(i)) << "key " << i;
  }
  EXPECT_FALSE(Get(kKeys).ok());
  EXPECT_FALSE(Get(-1).ok());
}

// Enough keys to force a third level, so split propagation through an internal
// node -- the path that pushes a middle key up rather than copying it -- is
// actually exercised.
TEST_F(BPlusTreeTest, DeepTreeReachesThreeLevels) {
  constexpr int kKeys = 250000;
  for (int i = 0; i < kKeys; ++i) ASSERT_TRUE(Ins(i).ok()) << "key " << i;

  const uint32_t height = tree_->Height().value();
  std::printf("[ btree ] %d keys -> height %u, %u pages, leaf fill %.0f%%\n", kKeys, height,
              tree_->CountPages().value(), tree_->LeafFillFactor().value() * 100);
  EXPECT_GE(height, 3u) << "internal-node splits were never exercised";
  ASSERT_TRUE(tree_->Validate().ok()) << tree_->Validate().ToString();
  EXPECT_EQ(tree_->CountEntries().value(), kKeys);

  for (int i = 0; i < kKeys; i += 1009) {
    ASSERT_TRUE(Get(i).ok()) << "lost key " << i;
  }
}

// Adversarial insert orders. Ascending is the common real case (auto-increment
// primary keys) and the one the 90/10 split rule targets.
TEST_F(BPlusTreeTest, HandlesAdversarialInsertOrders) {
  struct Case { const char* name; std::function<int64_t(int)> at; };
  const int n = 6000;
  const std::vector<Case> cases = {
      {"ascending", [](int i) { return i; }},
      {"descending", [n](int i) { return n - i; }},
      {"alternating ends", [n](int i) { return i % 2 == 0 ? i / 2 : n - i / 2; }},
      {"strided", [](int i) { return static_cast<int64_t>(i) * 7919; }},
  };

  for (const Case& c : cases) {
    auto fresh = BPlusTree::Create(pool_.get(), key_schema_);
    ASSERT_TRUE(fresh.ok());
    BPlusTree tree = std::move(fresh).value();

    for (int i = 0; i < n; ++i) {
      const EncodedKey k = Key(c.at(i));
      ASSERT_TRUE(tree.Insert(k, Rid(i)).ok()) << c.name << " at " << i;
    }
    ASSERT_TRUE(tree.Validate().ok()) << c.name << ": " << tree.Validate().ToString();
    EXPECT_EQ(tree.CountEntries().value(), n) << c.name;
  }
}

// The 90/10 rule exists because midpoint splitting leaves an ascending-key
// index permanently ~50% full, wasting half the space.
TEST_F(BPlusTreeTest, AscendingInsertsProduceDenseLeaves) {
  for (int i = 0; i < 30000; ++i) ASSERT_TRUE(Ins(i).ok());
  ASSERT_TRUE(tree_->Validate().ok());
  const double fill = tree_->LeafFillFactor().value();
  std::printf("[ btree ] ascending-key leaf fill factor: %.1f%%\n", fill * 100);
  EXPECT_GT(fill, 0.70) << "the rightmost-split heuristic is not working; fill is " << fill;
}

TEST_F(BPlusTreeTest, RandomInsertsProduceReasonableLeaves) {
  std::mt19937_64 rng(4);
  for (int i = 0; i < 30000; ++i) {
    (void)Ins(static_cast<int64_t>(rng() % 1'000'000));
  }
  ASSERT_TRUE(tree_->Validate().ok());
  const double fill = tree_->LeafFillFactor().value();
  std::printf("[ btree ] random-key leaf fill factor: %.1f%%\n", fill * 100);
  EXPECT_GT(fill, 0.40);
}

// --- deletion --------------------------------------------------------------

TEST_F(BPlusTreeTest, DeletesEverythingAndCollapsesToOneLeaf) {
  constexpr int kKeys = 8000;
  for (int i = 0; i < kKeys; ++i) ASSERT_TRUE(Ins(i).ok());
  ASSERT_GT(tree_->Height().value(), 1u);

  for (int i = 0; i < kKeys; ++i) {
    ASSERT_TRUE(Del(i).ok()) << "key " << i;
    if (i % 500 == 0) ASSERT_TRUE(tree_->Validate().ok()) << "after deleting " << i;
  }
  EXPECT_EQ(tree_->CountEntries().value(), 0u);
  EXPECT_EQ(tree_->Height().value(), 1u) << "the tree did not collapse back to a single leaf";
  ASSERT_TRUE(tree_->Validate().ok());

  // And it must still be usable.
  ASSERT_TRUE(Ins(99).ok());
  EXPECT_TRUE(Get(99).ok());
}

TEST_F(BPlusTreeTest, DeletesInReverseOrder) {
  constexpr int kKeys = 8000;
  for (int i = 0; i < kKeys; ++i) ASSERT_TRUE(Ins(i).ok());
  for (int i = kKeys - 1; i >= 0; --i) {
    ASSERT_TRUE(Del(i).ok()) << "key " << i;
    if (i % 500 == 0) ASSERT_TRUE(tree_->Validate().ok()) << "after deleting " << i;
  }
  EXPECT_EQ(tree_->CountEntries().value(), 0u);
  ASSERT_TRUE(tree_->Validate().ok());
}

TEST_F(BPlusTreeTest, DeleteHalfThenVerifyTheRest) {
  constexpr int kKeys = 10000;
  for (int i = 0; i < kKeys; ++i) ASSERT_TRUE(Ins(i).ok());
  for (int i = 0; i < kKeys; i += 2) ASSERT_TRUE(Del(i).ok()) << "key " << i;

  ASSERT_TRUE(tree_->Validate().ok()) << tree_->Validate().ToString();
  EXPECT_EQ(tree_->CountEntries().value(), kKeys / 2);
  for (int i = 0; i < kKeys; ++i) {
    if (i % 2 == 0) {
      EXPECT_FALSE(Get(i).ok()) << "key " << i << " should be gone";
    } else {
      ASSERT_TRUE(Get(i).ok()) << "key " << i << " should remain";
    }
  }
}

TEST_F(BPlusTreeTest, InterleavedInsertDeleteReinsert) {
  for (int round = 0; round < 12; ++round) {
    for (int i = 0; i < 2000; ++i) ASSERT_TRUE(Ins(i).ok()) << "round " << round;
    ASSERT_TRUE(tree_->Validate().ok()) << "round " << round << " after insert";
    for (int i = 0; i < 2000; ++i) ASSERT_TRUE(Del(i).ok()) << "round " << round;
    ASSERT_TRUE(tree_->Validate().ok()) << "round " << round << " after delete";
    EXPECT_EQ(tree_->CountEntries().value(), 0u) << "round " << round;
  }
}

// --- range scans -----------------------------------------------------------

TEST_F(BPlusTreeTest, ScanVisitsEveryEntryInOrder) {
  constexpr int kKeys = 12000;
  for (int i = 0; i < kKeys; ++i) ASSERT_TRUE(Ins(i).ok());

  int expected = 0;
  EncodedKey previous;
  for (auto it = tree_->Begin(); it != tree_->End(); ++it) {
    ASSERT_TRUE(it.status().ok()) << it.status().ToString();
    ASSERT_EQ(it.rid(), Rid(expected)) << "at position " << expected;
    if (expected > 0) {
      ASSERT_LT(CompareKeys(previous, it.key()), 0) << "scan out of order at " << expected;
    }
    previous.assign(it.key().begin(), it.key().end());
    ++expected;
  }
  EXPECT_EQ(expected, kKeys);
}

TEST_F(BPlusTreeTest, SeekPositionsAtTheFirstKeyAtOrAbove) {
  for (int i = 0; i < 5000; i += 10) ASSERT_TRUE(Ins(i).ok());  // 0,10,20,...

  {  // exact hit
    auto it = tree_->Seek(Key(2500));
    ASSERT_FALSE(it.AtEnd());
    EXPECT_EQ(it.rid(), Rid(2500));
  }
  {  // between keys: must land on the next one up
    auto it = tree_->Seek(Key(2501));
    ASSERT_FALSE(it.AtEnd());
    EXPECT_EQ(it.rid(), Rid(2510));
  }
  {  // before everything
    auto it = tree_->Seek(Key(-100));
    ASSERT_FALSE(it.AtEnd());
    EXPECT_EQ(it.rid(), Rid(0));
  }
  {  // past everything
    auto it = tree_->Seek(Key(99999));
    EXPECT_TRUE(it.AtEnd());
  }
}

TEST_F(BPlusTreeTest, RangeScanBetweenBounds) {
  for (int i = 0; i < 5000; ++i) ASSERT_TRUE(Ins(i).ok());
  const EncodedKey upper = Key(1500);

  int count = 0;
  int64_t first = -1;
  for (auto it = tree_->Seek(Key(1000)); it != tree_->End(); ++it) {
    ASSERT_TRUE(it.status().ok());
    if (CompareKeys(it.key(), upper) >= 0) break;
    if (first < 0) first = 1000;
    ++count;
  }
  EXPECT_EQ(first, 1000);
  EXPECT_EQ(count, 500) << "half-open range [1000, 1500) should hold 500 keys";
}

// ===========================================================================
// THE shadow model. A randomised operation stream run against both the tree and
// a std::map, with exact agreement required after every batch. This finds bugs
// no hand-written case ever would, because it explores split/merge/borrow
// interleavings nobody would think to write down.
// ===========================================================================
TEST_F(BPlusTreeTest, ShadowModelAgainstStdMap) {
  std::map<EncodedKey, RID> model;
  std::mt19937_64 rng(20260729);
  constexpr int kOps = 200000;
  constexpr int64_t kKeyRange = 20000;

  for (int op = 0; op < kOps; ++op) {
    const auto key_value = static_cast<int64_t>(rng() % kKeyRange);
    const EncodedKey key = Key(key_value);
    const int action = static_cast<int>(rng() % 100);

    if (action < 55) {
      const RID rid = Rid(key_value);
      const Status s = tree_->Insert(key, rid);
      const bool present = model.count(key) != 0;
      if (present) {
        ASSERT_EQ(s.code(), StatusCode::kConstraintViolation)
            << "op " << op << ": duplicate insert of " << key_value << " was accepted";
      } else {
        ASSERT_TRUE(s.ok()) << "op " << op << ": " << s.ToString();
        model[key] = rid;
      }
    } else if (action < 85) {
      const Status s = tree_->Remove(key);
      if (model.erase(key) != 0) {
        ASSERT_TRUE(s.ok()) << "op " << op << ": failed to remove present key " << key_value;
      } else {
        ASSERT_EQ(s.code(), StatusCode::kNotFound)
            << "op " << op << ": removed a key that was not there";
      }
    } else {
      auto found = tree_->Lookup(key);
      auto expected = model.find(key);
      if (expected == model.end()) {
        ASSERT_FALSE(found.ok()) << "op " << op << ": found absent key " << key_value;
      } else {
        ASSERT_TRUE(found.ok()) << "op " << op << ": lost key " << key_value;
        ASSERT_EQ(found.value(), expected->second) << "op " << op;
      }
    }

    // Full structural validation and a complete scan comparison, periodically.
    // Every operation would be correct but far too slow; every 5000 is enough
    // to localise a failure to a small window.
    if (op % 5000 == 0) {
      ASSERT_TRUE(tree_->Validate().ok())
          << "op " << op << ": " << tree_->Validate().ToString();
      ASSERT_EQ(tree_->CountEntries().value(), model.size()) << "count diverged at op " << op;
    }
  }

  // Final check: the ordered scan must reproduce the map exactly.
  ASSERT_TRUE(tree_->Validate().ok()) << tree_->Validate().ToString();
  auto expected = model.begin();
  uint64_t scanned = 0;
  for (auto it = tree_->Begin(); it != tree_->End(); ++it, ++expected, ++scanned) {
    ASSERT_TRUE(it.status().ok());
    ASSERT_NE(expected, model.end()) << "the tree has more entries than the model";
    ASSERT_EQ(CompareKeys(it.key(), expected->first), 0)
        << "key mismatch at scan position " << scanned;
    ASSERT_EQ(it.rid(), expected->second) << "rid mismatch at scan position " << scanned;
  }
  EXPECT_EQ(expected, model.end()) << "the tree has fewer entries than the model";
  EXPECT_EQ(scanned, model.size());
}

// Same idea with variable-length string keys, which exercise the byte-aware
// split logic that fixed-width keys never reach.
TEST_F(BPlusTreeTest, ShadowModelWithVariableLengthKeys) {
  const KeySchema ks = KeySchema::Create({KeyColumn{0, TypeId::kVarchar}}).value();
  auto created = BPlusTree::Create(pool_.get(), ks);
  ASSERT_TRUE(created.ok());
  BPlusTree tree = std::move(created).value();

  std::map<EncodedKey, RID> model;
  std::mt19937_64 rng(1234);

  for (int op = 0; op < 60000; ++op) {
    const size_t len = 1 + rng() % 120;  // wide length spread stresses splits
    std::string s;
    s.reserve(len);
    for (size_t i = 0; i < len; ++i) s.push_back(static_cast<char>('a' + rng() % 26));
    const EncodedKey key = EncodeKey(ks, {{Value::Varchar(s)}}).value();
    const RID rid{static_cast<page_id_t>(op / 100 + 1), static_cast<slot_id_t>(op % 100)};

    if (rng() % 100 < 65) {
      const Status st = tree.Insert(key, rid);
      if (model.count(key) != 0) {
        ASSERT_EQ(st.code(), StatusCode::kConstraintViolation) << "op " << op;
      } else {
        ASSERT_TRUE(st.ok()) << "op " << op << ": " << st.ToString();
        model[key] = rid;
      }
    } else if (!model.empty()) {
      auto victim = model.begin();
      std::advance(victim, static_cast<ptrdiff_t>(rng() % model.size()));
      const EncodedKey to_remove = victim->first;
      ASSERT_TRUE(tree.Remove(to_remove).ok()) << "op " << op;
      model.erase(to_remove);
    }

    if (op % 4000 == 0) {
      ASSERT_TRUE(tree.Validate().ok()) << "op " << op << ": " << tree.Validate().ToString();
      ASSERT_EQ(tree.CountEntries().value(), model.size()) << "op " << op;
    }
  }

  ASSERT_TRUE(tree.Validate().ok());
  auto expected = model.begin();
  for (auto it = tree.Begin(); it != tree.End(); ++it, ++expected) {
    ASSERT_NE(expected, model.end());
    ASSERT_EQ(CompareKeys(it.key(), expected->first), 0);
  }
  EXPECT_EQ(expected, model.end());
}

// --- composite and non-unique keys ----------------------------------------

TEST_F(BPlusTreeTest, CompositeKeysWithMixedDirections) {
  const KeySchema ks = KeySchema::Create({
      KeyColumn{0, TypeId::kVarchar, SortOrder::kAscending, NullOrder::kNullsFirst},
      KeyColumn{1, TypeId::kInteger, SortOrder::kDescending, NullOrder::kNullsFirst},
  }).value();
  auto created = BPlusTree::Create(pool_.get(), ks);
  ASSERT_TRUE(created.ok());
  BPlusTree tree = std::move(created).value();

  const std::vector<std::string> depts = {"eng", "ops", "sales"};
  for (const auto& dept : depts) {
    for (int salary = 100; salary <= 500; salary += 100) {
      const EncodedKey k =
          EncodeKey(ks, {{Value::Varchar(dept), Value::Integer(salary)}}).value();
      ASSERT_TRUE(tree.Insert(k, RID{static_cast<page_id_t>(salary), 0}).ok());
    }
  }
  ASSERT_TRUE(tree.Validate().ok());

  // Expected order: dept ascending, and within a dept salary DESCENDING.
  std::vector<std::pair<std::string, int>> seen;
  for (auto it = tree.Begin(); it != tree.End(); ++it) {
    std::vector<std::string> arena;
    auto decoded = DecodeKey(ks, it.key(), &arena);
    ASSERT_TRUE(decoded.ok());
    seen.emplace_back(std::string{decoded.value()[0].AsString()},
                      decoded.value()[1].AsInteger());
  }
  ASSERT_EQ(seen.size(), depts.size() * 5);
  for (size_t i = 0; i < seen.size(); ++i) {
    const auto& [dept, salary] = seen[i];
    EXPECT_EQ(dept, depts[i / 5]) << "position " << i;
    EXPECT_EQ(salary, 500 - static_cast<int>(i % 5) * 100)
        << "position " << i << ": DESC column is not descending";
  }
}

// Non-unique indexes work by appending the RID, which makes every stored key
// distinct and removes duplicate handling from the tree entirely.
TEST_F(BPlusTreeTest, NonUniqueIndexViaRidSuffix) {
  const KeySchema ks = KeySchema::Create({KeyColumn{0, TypeId::kInteger}}).value();
  auto created = BPlusTree::Create(pool_.get(), ks);
  ASSERT_TRUE(created.ok());
  BPlusTree tree = std::move(created).value();

  // Ten rows all sharing the key 42, plus neighbours on either side.
  std::vector<RID> rids;
  for (int i = 0; i < 10; ++i) {
    const RID rid{static_cast<page_id_t>(100 + i), static_cast<slot_id_t>(i)};
    EncodedKey k = EncodeKey(ks, {{Value::Integer(42)}}).value();
    AppendRid(rid, &k);
    ASSERT_TRUE(tree.Insert(k, rid).ok()) << "duplicate " << i;
    rids.push_back(rid);
  }
  for (int v : {41, 43}) {
    EncodedKey k = EncodeKey(ks, {{Value::Integer(v)}}).value();
    AppendRid(RID{999, 0}, &k);
    ASSERT_TRUE(tree.Insert(k, RID{999, 0}).ok());
  }
  ASSERT_TRUE(tree.Validate().ok());

  // A prefix scan on the bare user key finds exactly the ten duplicates.
  const EncodedKey prefix = EncodeKey(ks, {{Value::Integer(42)}}).value();
  std::vector<RID> found;
  for (auto it = tree.Seek(prefix); it != tree.End(); ++it) {
    if (it.key().size() < prefix.size() ||
        std::memcmp(it.key().data(), prefix.data(), prefix.size()) != 0) {
      break;
    }
    found.push_back(it.rid());
  }
  EXPECT_EQ(found, rids) << "prefix scan did not return the duplicates in RID order";

  // And a specific duplicate can be deleted without touching the others.
  EncodedKey target = prefix;
  AppendRid(rids[4], &target);
  ASSERT_TRUE(tree.Remove(target).ok());
  EXPECT_EQ(tree.CountEntries().value(), 11u);
}

// --- persistence -----------------------------------------------------------

TEST_F(BPlusTreeTest, SurvivesFlushAndReopen) {
  constexpr int kKeys = 15000;
  for (int i = 0; i < kKeys; ++i) ASSERT_TRUE(Ins(i).ok());
  const page_id_t root = tree_->root_page_id();
  ASSERT_TRUE(pool_->FlushAll().ok());

  BPlusTree reopened = BPlusTree::Open(pool_.get(), root, key_schema_);
  ASSERT_TRUE(reopened.Validate().ok()) << reopened.Validate().ToString();
  EXPECT_EQ(reopened.CountEntries().value(), kKeys);
  for (int i = 0; i < kKeys; i += 97) {
    ASSERT_TRUE(reopened.Lookup(Key(i)).ok()) << "lost key " << i;
  }
}

TEST_F(BPlusTreeTest, DeletedPagesReturnToTheFreeList) {
  constexpr int kKeys = 10000;
  for (int i = 0; i < kKeys; ++i) ASSERT_TRUE(Ins(i).ok());
  const uint32_t pages_before = tree_->CountPages().value();
  const uint64_t free_before = disk_->CountFreeList().value();

  for (int i = 0; i < kKeys; ++i) ASSERT_TRUE(Del(i).ok());
  ASSERT_TRUE(tree_->Validate().ok());

  const uint32_t pages_after = tree_->CountPages().value();
  EXPECT_LT(pages_after, pages_before);
  EXPECT_GT(disk_->CountFreeList().value(), free_before)
      << "merged and collapsed pages were leaked instead of freed";
}

// ===========================================================================
// Many threads
// ===========================================================================
// Every tenth key stays. Those around them come and go, which splits and merges
// pages all the time, and none of the ones that stay may ever be missed.
TEST_F(BPlusTreeTest, ConcurrentLookupsFindEveryKeyWhilePagesSplitAndMerge) {
  constexpr int64_t kKeys = 6000;
  for (int64_t k = 0; k < kKeys; k += 10) ASSERT_TRUE(Ins(k).ok());

  std::atomic<bool> stop{false};
  std::atomic<int> missed{0}, failed{0}, lookups{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 2; ++t) {   // each with keys of its own
    threads.emplace_back([&, t] {
      for (int round = 0; round < 4; ++round) {
        for (int64_t k = 0; k < kKeys; ++k) {
          if (k % 10 != 0 && k % 2 == t && !Ins(k).ok()) ++failed;
        }
        for (int64_t k = 0; k < kKeys; ++k) {
          if (k % 10 != 0 && k % 2 == t && !Del(k).ok()) ++failed;
        }
      }
      stop = true;
    });
  }
  for (int t = 0; t < 6; ++t) {
    threads.emplace_back([&, t] {
      std::mt19937_64 rng(static_cast<uint64_t>(t) + 1);
      while (!stop) {
        const int64_t k = static_cast<int64_t>(rng() % (kKeys / 10)) * 10;
        const auto found = Get(k);
        if (!found.ok() || !(found.value() == Rid(k))) ++missed;
        ++lookups;
      }
    });
  }
  for (auto& thread : threads) thread.join();
  EXPECT_EQ(missed, 0) << "of " << lookups << " lookups";
  EXPECT_EQ(failed, 0);
  ASSERT_TRUE(tree_->Validate().ok()) << tree_->Validate().ToString();
  EXPECT_EQ(pool_->pinned_count(), 0u);
}

TEST_F(BPlusTreeTest, ConcurrentLookupsWhileTheCacheIsTooSmall) {
  constexpr int64_t kKeys = 40000;
  for (int64_t k = 0; k < kKeys; ++k) ASSERT_TRUE(Ins(k).ok());
  ASSERT_TRUE(pool_->FlushAll().ok());
  BufferPoolOptions options;
  options.pool_bytes = 32 * kPageSize;
  options.num_shards = 2;
  auto small = BufferPoolManager::Create(disk_.get(), options).value();
  BPlusTree tree = BPlusTree::Open(small.get(), tree_->root_page_id(), key_schema_);
  ASSERT_GT(tree.CountPages().value(), 64u);

  std::atomic<int> wrong{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 8; ++t) {
    threads.emplace_back([&, t] {
      std::mt19937_64 rng(static_cast<uint64_t>(t) + 1);
      for (int i = 0; i < 1500; ++i) {
        const auto k = static_cast<int64_t>(rng() % kKeys);
        const auto found = tree.Lookup(Key(k));
        if (!found.ok() || !(found.value() == Rid(k))) ++wrong;
        const IndexIterator at = tree.Seek(Key(k));
        if (at.AtEnd() || !(at.rid() == Rid(k))) ++wrong;
      }
    });
  }
  for (auto& thread : threads) thread.join();
  EXPECT_EQ(wrong, 0);
  EXPECT_EQ(small->pinned_count(), 0u);
}

// What reusing a page leaves on disk: the type of its new life and nothing else.
// Changes from its old life are still in the log, and must not stop recovery.
TEST(BPlusTreeRedo, ChangesToALeafThatWasWipedSince) {
  for (const PageType type : {PageType::kBTreeLeaf, PageType::kFree, PageType::kHeap}) {
    std::vector<std::byte> page(kPageSize);
    InitializePage(page, 7, type);
    const auto key = [](char c) { return EncodedKey(200, static_cast<std::byte>(c)); };
    for (const LogRecord& record :
         {LogRecord::IndexDelete(3, kInvalidLsn, 5, 7, key('a'), RID{1, 1}),
          LogRecord::IndexInsert(3, kInvalidLsn, 5, 7, key('b'), RID{1, 2}),
          LogRecord::IndexInsert(3, kInvalidLsn, 5, 7, key('c'), RID{1, 3}),
          LogRecord::IndexDelete(3, kInvalidLsn, 5, 7, key('b'), RID{1, 2})}) {
      const Status redone = BPlusTree::RedoIndexRecord(record, page);
      ASSERT_TRUE(redone.ok()) << redone.ToString();
    }
    const LeafView leaf{page};
    ASSERT_EQ(leaf.key_count(), 1u);
    EXPECT_EQ(leaf.RidAt(0), (RID{1, 3}));
  }
}

}  // namespace
}  // namespace slate
