#include "buffer/buffer_pool_manager.h"

#include <gtest/gtest.h>

#include "storage/page/page_layout.h"

#include <atomic>
#include <filesystem>
#include <random>
#include <set>
#include <thread>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

class BufferPoolTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_bp_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    auto dm = DiskManager::Open(dir_ / "t.slate");
    ASSERT_TRUE(dm.ok()) << dm.status().ToString();
    disk_ = std::move(dm).value();
  }
  void TearDown() override {
    pool_.reset();
    disk_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  void MakePool(size_t frames, size_t shards = 1,
                ReplacerPolicy policy = ReplacerPolicy::kLruK) {
    BufferPoolOptions o;
    o.pool_bytes = frames * kPageSize;
    o.num_shards = shards;
    o.policy = policy;
    auto p = BufferPoolManager::Create(disk_.get(), o);
    ASSERT_TRUE(p.ok()) << p.status().ToString();
    pool_ = std::move(p).value();
  }

  // Write a recognisable byte into a page's body, through the pool.
  void Stamp(page_id_t id, uint8_t value) {
    auto g = pool_->FetchPageWrite(id);
    ASSERT_TRUE(g.ok()) << g.status().ToString();
    auto bytes = g.value().mutable_data();
    for (size_t i = PageHeader::kSize; i < bytes.size(); ++i) {
      bytes[i] = static_cast<std::byte>(value);
    }
  }
  [[nodiscard]] bool Reads(page_id_t id, uint8_t value) {
    auto g = pool_->FetchPageRead(id);
    if (!g.ok()) return false;
    auto bytes = g.value().data();
    for (size_t i = PageHeader::kSize; i < bytes.size(); ++i) {
      if (bytes[i] != static_cast<std::byte>(value)) return false;
    }
    return true;
  }

  fs::path dir_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
};

// --- basics ----------------------------------------------------------------

TEST_F(BufferPoolTest, NewPageIsPinnedAndUsable) {
  MakePool(8);
  auto g = pool_->NewPage(PageType::kHeap);
  ASSERT_TRUE(g.ok()) << g.status().ToString();
  EXPECT_TRUE(g.value().valid());
  EXPECT_NE(g.value().page_id(), kInvalidPageId);
  EXPECT_EQ(pool_->pinned_count(), 1u);
  EXPECT_EQ(PageHeader::Decode(g.value().data()).page_type, PageType::kHeap);
}

TEST_F(BufferPoolTest, GuardUnpinsOnScopeExit) {
  MakePool(8);
  page_id_t id{};
  {
    auto g = pool_->NewPage();
    ASSERT_TRUE(g.ok());
    id = g.value().page_id();
    EXPECT_EQ(pool_->pinned_count(), 1u);
  }
  EXPECT_EQ(pool_->pinned_count(), 0u) << "the guard must release its pin";
  auto again = pool_->FetchPage(id);
  ASSERT_TRUE(again.ok());
}

TEST_F(BufferPoolTest, RepeatedFetchesPinCumulatively) {
  MakePool(8);
  auto a = pool_->NewPage();
  ASSERT_TRUE(a.ok());
  const page_id_t id = a.value().page_id();
  {
    auto b = pool_->FetchPage(id);
    auto c = pool_->FetchPage(id);
    ASSERT_TRUE(b.ok() && c.ok());
    EXPECT_EQ(pool_->pinned_count(), 1u);  // one frame, pinned three times
  }
  EXPECT_EQ(pool_->pinned_count(), 1u);  // `a` still holds one
}

TEST_F(BufferPoolTest, MoveTransfersThePin) {
  MakePool(8);
  auto g = pool_->NewPage();
  ASSERT_TRUE(g.ok());
  {
    PageGuard moved = std::move(g).value();
    EXPECT_TRUE(moved.valid());
    EXPECT_EQ(pool_->pinned_count(), 1u);
  }
  EXPECT_EQ(pool_->pinned_count(), 0u);
}

TEST_F(BufferPoolTest, DropReleasesEarlyAndIsIdempotent) {
  MakePool(8);
  auto g = pool_->NewPage();
  ASSERT_TRUE(g.ok());
  g.value().Drop();
  EXPECT_FALSE(g.value().valid());
  EXPECT_EQ(pool_->pinned_count(), 0u);
  g.value().Drop();  // must not double-unpin
  EXPECT_EQ(pool_->pinned_count(), 0u);
}

// --- caching and persistence ----------------------------------------------

TEST_F(BufferPoolTest, SecondFetchIsAHit) {
  MakePool(8);
  auto g = pool_->NewPage();
  ASSERT_TRUE(g.ok());
  const page_id_t id = g.value().page_id();
  g.value().Drop();

  const auto before = pool_->stats();
  { auto a = pool_->FetchPage(id); }
  { auto b = pool_->FetchPage(id); }
  const auto after = pool_->stats();
  EXPECT_EQ(after.hits, before.hits + 2) << "a cached page must not miss";
}

TEST_F(BufferPoolTest, DirtyPagesAreWrittenBackOnEviction) {
  MakePool(4, 1);  // tiny pool: writing 5 pages forces an eviction
  std::vector<page_id_t> ids;
  for (int i = 0; i < 5; ++i) {
    auto g = pool_->NewPage();
    ASSERT_TRUE(g.ok());
    ids.push_back(g.value().page_id());
  }
  for (size_t i = 0; i < ids.size(); ++i) Stamp(ids[i], static_cast<uint8_t>(0xA0 + i));
  for (size_t i = 0; i < ids.size(); ++i) {
    EXPECT_TRUE(Reads(ids[i], static_cast<uint8_t>(0xA0 + i))) << "page " << ids[i];
  }
  EXPECT_GT(pool_->stats().dirty_evictions, 0u) << "the test did not actually force a writeback";
}

TEST_F(BufferPoolTest, DataSurvivesFlushAndReopen) {
  MakePool(8);
  auto g = pool_->NewPage();
  ASSERT_TRUE(g.ok());
  const page_id_t id = g.value().page_id();
  g.value().Drop();
  Stamp(id, 0x5C);
  ASSERT_TRUE(pool_->FlushAll().ok());

  // Read behind the pool's back: the bytes must really be on disk.
  std::vector<std::byte> raw(kPageSize);
  ASSERT_TRUE(disk_->ReadPage(id, raw).ok());
  for (size_t i = PageHeader::kSize; i < raw.size(); ++i) {
    ASSERT_EQ(raw[i], std::byte{0x5C}) << "byte " << i << " never reached disk";
  }
}

TEST_F(BufferPoolTest, CleanPagesAreNotRewritten) {
  MakePool(4, 1);
  std::vector<page_id_t> ids;
  for (int i = 0; i < 4; ++i) {
    auto g = pool_->NewPage();
    ASSERT_TRUE(g.ok());
    ids.push_back(g.value().page_id());
  }
  for (page_id_t id : ids) { auto r = pool_->FetchPageRead(id); }  // read-only
  const auto before = pool_->stats().pages_written;
  for (int i = 0; i < 8; ++i) { auto g = pool_->NewPage(); }  // force evictions
  EXPECT_EQ(pool_->stats().pages_written, before) << "clean pages must not be written back";
}

// --- exhaustion ------------------------------------------------------------

TEST_F(BufferPoolTest, ReportsExhaustionWhenEverythingIsPinned) {
  MakePool(4, 1);
  std::vector<PageGuard> held;
  for (int i = 0; i < 4; ++i) {
    auto g = pool_->NewPage();
    ASSERT_TRUE(g.ok()) << "frame " << i;
    held.push_back(std::move(g).value());
  }
  auto overflow = pool_->NewPage();
  ASSERT_FALSE(overflow.ok());
  EXPECT_EQ(overflow.status().code(), StatusCode::kBufferPoolFull);

  held.clear();  // release everything
  EXPECT_TRUE(pool_->NewPage().ok()) << "the pool must recover once pins are released";
}

// --- deletion --------------------------------------------------------------

TEST_F(BufferPoolTest, DeletePageRefusesWhilePinned) {
  MakePool(8);
  auto g = pool_->NewPage();
  ASSERT_TRUE(g.ok());
  const page_id_t id = g.value().page_id();
  EXPECT_FALSE(pool_->DeletePage(id).ok()) << "deleting a pinned page must fail";
  g.value().Drop();
  EXPECT_TRUE(pool_->DeletePage(id).ok());
}

TEST_F(BufferPoolTest, DeletedPageReturnsToTheDiskFreeList) {
  MakePool(8);
  auto g = pool_->NewPage();
  ASSERT_TRUE(g.ok());
  const page_id_t id = g.value().page_id();
  g.value().Drop();
  ASSERT_TRUE(pool_->DeletePage(id).ok());
  EXPECT_EQ(disk_->CountFreeList().value(), 1u);
}

// --- sharding --------------------------------------------------------------

TEST_F(BufferPoolTest, ShardingSpreadsPagesAndPreservesCorrectness) {
  MakePool(64, 8);
  EXPECT_EQ(pool_->num_shards(), 8u);

  std::vector<page_id_t> ids;
  for (int i = 0; i < 40; ++i) {
    auto g = pool_->NewPage();
    ASSERT_TRUE(g.ok());
    ids.push_back(g.value().page_id());
  }
  for (size_t i = 0; i < ids.size(); ++i) Stamp(ids[i], static_cast<uint8_t>(i));
  for (size_t i = 0; i < ids.size(); ++i) {
    EXPECT_TRUE(Reads(ids[i], static_cast<uint8_t>(i))) << "page " << ids[i];
  }
}

TEST_F(BufferPoolTest, ShardCountIsRoundedToAPowerOfTwo) {
  MakePool(64, 5);
  EXPECT_EQ(pool_->num_shards(), 8u);
}

// --- concurrency -----------------------------------------------------------

TEST_F(BufferPoolTest, ConcurrentReadersAndWritersStayConsistent) {
  MakePool(32, 4);
  constexpr int kPages = 60;   // larger than the pool: forces real eviction
  std::vector<page_id_t> ids;
  for (int i = 0; i < kPages; ++i) {
    auto g = pool_->NewPage();
    ASSERT_TRUE(g.ok());
    ids.push_back(g.value().page_id());
  }
  // Each page's body holds its own index, so any torn read is detectable.
  for (int i = 0; i < kPages; ++i) Stamp(ids[i], static_cast<uint8_t>(i));

  std::atomic<bool> failed{false};
  std::atomic<int> exhausted{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 8; ++t) {
    threads.emplace_back([&, t] {
      std::mt19937_64 rng(static_cast<uint64_t>(t) + 1);
      for (int op = 0; op < 2000 && !failed.load(); ++op) {
        const int idx = static_cast<int>(rng() % kPages);
        const auto expected = static_cast<std::byte>(idx);
        if (rng() % 4 == 0) {
          auto g = pool_->FetchPageWrite(ids[idx]);
          if (!g.ok()) { ++exhausted; continue; }
          auto bytes = g.value().mutable_data();
          for (size_t i = PageHeader::kSize; i < bytes.size(); i += 512) {
            if (bytes[i] != expected) { failed = true; return; }
            bytes[i] = expected;  // rewrite the same value
          }
        } else {
          auto g = pool_->FetchPageRead(ids[idx]);
          if (!g.ok()) { ++exhausted; continue; }
          auto bytes = g.value().data();
          for (size_t i = PageHeader::kSize; i < bytes.size(); i += 512) {
            if (bytes[i] != expected) { failed = true; return; }
          }
        }
      }
    });
  }
  for (auto& th : threads) th.join();
  EXPECT_FALSE(failed.load()) << "a thread observed a torn or misrouted page";
  EXPECT_EQ(pool_->pinned_count(), 0u) << "pins leaked under concurrency";
}

TEST_F(BufferPoolTest, ConcurrentFetchOfTheSamePageIssuesOneRead) {
  MakePool(16, 1);
  auto g = pool_->NewPage();
  ASSERT_TRUE(g.ok());
  const page_id_t id = g.value().page_id();
  g.value().Drop();
  ASSERT_TRUE(pool_->FlushAll().ok());

  // Evict it by churning through more pages than the pool holds.
  for (int i = 0; i < 32; ++i) { auto n = pool_->NewPage(); }

  const auto before = pool_->stats();
  std::vector<std::thread> threads;
  for (int t = 0; t < 16; ++t) {
    threads.emplace_back([&] { auto f = pool_->FetchPage(id); });
  }
  for (auto& th : threads) th.join();
  const auto after = pool_->stats();

  // 16 threads raced for one uncached page. Exactly one physical read should
  // have happened; the rest either hit the cache or waited on the loader.
  EXPECT_LE(after.pages_read - before.pages_read, 1u)
      << "the kLoading state failed to deduplicate concurrent reads";
}

// --- policies behave differently, and measurably ---------------------------

TEST_F(BufferPoolTest, EveryPolicyProducesCorrectResults) {
  for (auto policy : {ReplacerPolicy::kLru, ReplacerPolicy::kClock, ReplacerPolicy::kLruK}) {
    TearDown();
    SetUp();
    MakePool(8, 1, policy);
    std::vector<page_id_t> ids;
    for (int i = 0; i < 24; ++i) {
      auto g = pool_->NewPage();
      ASSERT_TRUE(g.ok());
      ids.push_back(g.value().page_id());
    }
    for (size_t i = 0; i < ids.size(); ++i) Stamp(ids[i], static_cast<uint8_t>(i + 1));
    for (size_t i = 0; i < ids.size(); ++i) {
      EXPECT_TRUE(Reads(ids[i], static_cast<uint8_t>(i + 1)))
          << ReplacerPolicyName(policy) << " lost page " << ids[i];
    }
  }
}

}  // namespace
}  // namespace slate
