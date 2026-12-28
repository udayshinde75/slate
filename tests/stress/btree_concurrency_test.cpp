// Is the B+ tree safe under concurrent writers?
//
// ===========================================================================
// WRITTEN AS A FALSIFIER. It is expected to FAIL against the current tree, and
// making it pass is the definition of done for concurrent B+ tree access.
//
// The gap it targets: DescendToLeaf takes a READ latch per level and releases
// each one as it moves down, then Insert re-fetches the leaf with a WRITE
// latch. Between those two acts the leaf can split, merge, or be reused for a
// different key range -- so the writer mutates a page that is no longer the one
// its descent selected.
//
// The failure is not a crash. It is a key that was inserted successfully and
// then cannot be found, which is why a test that only checks "no crash" would
// pass and prove nothing. Every assertion here is about the DATA.
// ===========================================================================
#include <gtest/gtest.h>

#include "engine/engine.h"
#include "index/b_plus_tree.h"

#include <atomic>
#include <filesystem>
#include <random>
#include <set>
#include <thread>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

class BTreeConcurrencyTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_btcc_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);

    EngineOptions o;
    o.buffer_pool.pool_bytes = 256 * kPageSize;
    o.buffer_pool.num_shards = 4;
    o.log.group_commit_us = 0;
    auto engine = Engine::Open(dir_ / "c.slate", o);
    ASSERT_TRUE(engine.ok()) << engine.status().ToString();
    engine_ = std::move(engine).value();

    key_schema_ = std::make_unique<KeySchema>(
        KeySchema::Create({KeyColumn{0, TypeId::kInteger, SortOrder::kAscending,
                                     NullOrder::kNullsFirst}}).value());
    auto tree = BPlusTree::Create(engine_->pool(), *key_schema_);
    ASSERT_TRUE(tree.ok());
    tree_ = std::make_unique<BPlusTree>(std::move(tree).value());
  }
  void TearDown() override {
    tree_.reset();
    engine_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  EncodedKey Key(int32_t id) const {
    return EncodeKey(*key_schema_, {Value::Integer(id)}).value();
  }

  fs::path dir_;
  std::unique_ptr<Engine> engine_;
  std::unique_ptr<KeySchema> key_schema_;
  std::unique_ptr<BPlusTree> tree_;
};

// Every key a thread inserted successfully must afterwards be findable, and the
// tree must still satisfy its structural invariants.
TEST_F(BTreeConcurrencyTest, ConcurrentInsertsAreAllRetrievable) {
  constexpr int kThreads = 4;
  constexpr int kPerThread = 500;

  std::atomic<int> failed_inserts{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&, t] {
      for (int i = 0; i < kPerThread; ++i) {
        // Interleaved rather than blocked, so threads contend for the same
        // leaves instead of each owning a disjoint key range.
        const int32_t id = i * kThreads + t;
        if (!tree_->Insert(Key(id), RID{700, static_cast<slot_id_t>(id % 1000)}).ok()) {
          ++failed_inserts;
        }
      }
    });
  }
  for (auto& th : threads) th.join();

  EXPECT_EQ(failed_inserts.load(), 0) << "some inserts reported failure";

  // Structure first: a corrupt tree makes the lookup results meaningless.
  const Status valid = tree_->Validate();
  EXPECT_TRUE(valid.ok()) << "the tree is structurally invalid: " << valid.ToString();

  size_t missing = 0;
  for (int i = 0; i < kThreads * kPerThread; ++i) {
    if (!tree_->Lookup(Key(i)).ok()) ++missing;
  }
  EXPECT_EQ(missing, 0u) << missing << " of " << kThreads * kPerThread
                         << " successfully inserted keys cannot be found";

  // The scan must agree with the point lookups. A tree can satisfy Lookup and
  // still have a broken leaf chain.
  size_t scanned = 0;
  for (auto it = tree_->Begin(); it != tree_->End(); ++it) {
    ASSERT_TRUE(it.status().ok()) << it.status().ToString();
    ++scanned;
  }
  EXPECT_EQ(scanned, static_cast<size_t>(kThreads * kPerThread))
      << "the leaf chain and the point lookups disagree";
}

// Readers running alongside writers must never observe a malformed page.
TEST_F(BTreeConcurrencyTest, ReadersSeeConsistentStateWhileWritersSplit) {
  constexpr int kKeys = 2000;
  std::atomic<bool> stop{false};
  std::atomic<int> corrupt_reads{0};

  // Seed enough that readers have something to find from the start.
  for (int i = 0; i < 100; ++i) {
    ASSERT_TRUE(tree_->Insert(Key(i), RID{700, static_cast<slot_id_t>(i)}).ok());
  }

  std::thread writer([&] {
    for (int i = 100; i < kKeys; ++i) {
      (void)tree_->Insert(Key(i), RID{700, static_cast<slot_id_t>(i % 1000)});
    }
    stop = true;
  });

  std::vector<std::thread> readers;
  for (int r = 0; r < 3; ++r) {
    // `r` by VALUE: capturing the loop variable by reference races with the
    // loop that increments it. TSan caught this in the test itself, which is a
    // useful reminder that a concurrency test is concurrent code too.
    readers.emplace_back([&, r] {
      std::mt19937_64 rng(static_cast<uint64_t>(r) + 1);
      while (!stop.load()) {
        // Keys 0..99 were inserted before any reader started and are never
        // removed, so a lookup that misses one is a real inconsistency.
        const int32_t id = static_cast<int32_t>(rng() % 100);
        if (!tree_->Lookup(Key(id)).ok()) ++corrupt_reads;
      }
    });
  }
  writer.join();
  for (auto& th : readers) th.join();

  EXPECT_EQ(corrupt_reads.load(), 0)
      << corrupt_reads.load() << " reads lost a key that was present before they started";
  EXPECT_TRUE(tree_->Validate().ok()) << tree_->Validate().ToString();
}

// Validate used to latch a page while still holding its parent, the opposite order
// to a split, so the two could wait for each other for ever.
TEST_F(BTreeConcurrencyTest, ValidateRunsAlongsideWriters) {
  constexpr int kThreads = 3;
  constexpr int kPerThread = 700;
  std::atomic<int> writing{kThreads};
  std::vector<std::thread> writers;
  for (int t = 0; t < kThreads; ++t) {
    writers.emplace_back([&, t] {
      for (int i = 0; i < kPerThread; ++i) {
        const int32_t id = i * kThreads + t;
        EXPECT_TRUE(tree_->Insert(Key(id), RID{700, static_cast<slot_id_t>(id % 1000)}).ok());
      }
      --writing;
    });
  }
  do {
    const Status valid = tree_->Validate();
    EXPECT_TRUE(valid.ok()) << valid.ToString();
  } while (writing.load() > 0);
  for (auto& writer : writers) writer.join();
  EXPECT_EQ(tree_->CountEntries().value(), static_cast<uint64_t>(kThreads * kPerThread));
}

}  // namespace
}  // namespace slate
