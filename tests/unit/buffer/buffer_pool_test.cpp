#include "buffer/buffer_pool_manager.h"

#include <gtest/gtest.h>

#include "storage/page/page_layout.h"

#include <atomic>
#include <condition_variable>
#include <chrono>
#include <filesystem>
#include <mutex>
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

TEST_F(BufferPoolTest, APageSomeoneStillReadsIsFreedLater) {
  MakePool(8);
  const page_id_t id = pool_->NewPage().value().page_id();
  {
    auto reader = pool_->FetchPageRead(id);
    ASSERT_TRUE(reader.ok());
    EXPECT_TRUE(pool_->DeletePageAfter(id, kInvalidLsn).ok());
    EXPECT_NE(pool_->NewPage().value().page_id(), id) << "still being read";
  }
  EXPECT_EQ(pool_->NewPage().value().page_id(), id) << "nobody reads it now";
}

// ===========================================================================
// Reading without a pin or a latch
// ===========================================================================
class UnpinnedReadTest : public BufferPoolTest {
 protected:
  page_id_t NewPageWith(uint8_t value) {
    const page_id_t id = pool_->NewPage().value().page_id();
    Stamp(id, value);
    return id;
  }
  void Allow(page_id_t id) { pool_->AllowUnpinnedReads(pool_->FetchPageRead(id).value()); }
  // The byte every page's body is filled with, or -1 if it cannot be read so.
  int Read(page_id_t id) {
    int value = -1;
    (void)pool_->TryReadUnpinned(id, [&](std::span<const std::byte> bytes) {
      value = std::to_integer<int>(bytes[PageHeader::kSize]);
      if (std::to_integer<int>(bytes[kPageSize - 1]) != value) value = -2;   // torn
    });
    return value;
  }
};

TEST_F(UnpinnedReadTest, OnlyWhenAllowedAndUntilThePageIsWritten) {
  MakePool(16);
  const page_id_t id = NewPageWith(7);
  EXPECT_EQ(Read(id), -1) << "nobody allowed it";
  Allow(id);
  EXPECT_EQ(Read(id), 7);
  EXPECT_EQ(pool_->pinned_count(), 0u);

  Stamp(id, 8);
  EXPECT_EQ(Read(id), -1) << "a writer ends it";
  Allow(id);
  EXPECT_EQ(Read(id), 8);

  ASSERT_TRUE(pool_->DeletePage(id).ok());
  EXPECT_EQ(Read(id), -1) << "the page is gone";
}

TEST_F(UnpinnedReadTest, AWriterWaitsForTheReader) {
  MakePool(16);
  const page_id_t id = NewPageWith(1);
  Allow(id);
  std::atomic<bool> reading{false}, finish{false}, written{false};
  std::thread reader([&] {
    EXPECT_TRUE(pool_->TryReadUnpinned(id, [&](std::span<const std::byte> bytes) {
      reading = true;
      while (!finish) std::this_thread::yield();
      EXPECT_EQ(bytes[kPageSize - 1], std::byte{1});
    }));
  });
  while (!reading) std::this_thread::yield();
  std::thread writer([&] {
    Stamp(id, 2);
    written = true;
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_FALSE(written);
  finish = true;
  reader.join();
  writer.join();
  EXPECT_TRUE(Reads(id, 2));
}

// The replacer never hears of these reads, and would take the busiest page for
// one that nobody wants.
TEST_F(UnpinnedReadTest, APageInUseIsNotEvicted) {
  for (auto policy : {ReplacerPolicy::kLru, ReplacerPolicy::kClock, ReplacerPolicy::kLruK}) {
    MakePool(8, 1, policy);
    const page_id_t busy = NewPageWith(1);
    std::vector<page_id_t> others;
    for (int i = 0; i < 30; ++i) others.push_back(NewPageWith(2));
    Allow(busy);
    for (int round = 0; round < 10; ++round) {
      for (const page_id_t other : others) {
        ASSERT_EQ(Read(busy), 1) << ReplacerPolicyName(policy);
        ASSERT_TRUE(pool_->FetchPage(other, AccessType::kLookup).ok());
      }
    }
    // Once nobody reads it, it goes like any other, and its frame is reused.
    for (int round = 0; round < 10; ++round) {
      for (const page_id_t other : others) (void)pool_->FetchPage(other, AccessType::kLookup);
    }
    EXPECT_EQ(Read(busy), -1) << ReplacerPolicyName(policy);
    EXPECT_TRUE(Reads(busy, 1));
  }
}

TEST_F(UnpinnedReadTest, EveryFrameBeingSparedStillLeavesOneToReuse) {
  MakePool(4);
  std::vector<page_id_t> ids;
  for (uint8_t i = 0; i < 4; ++i) ids.push_back(NewPageWith(i));
  for (const page_id_t id : ids) {
    Allow(id);
    ASSERT_GE(Read(id), 0);
  }
  EXPECT_TRUE(Reads(NewPageWith(9), 9));
  for (uint8_t i = 0; i < 4; ++i) EXPECT_TRUE(Reads(ids[i], i));
}

TEST_F(UnpinnedReadTest, MoreThreadsThanMarksFallBack) {
  MakePool(16);
  const page_id_t id = NewPageWith(5);
  Allow(id);
  constexpr int kThreads = 300;
  std::atomic<int> tried{0}, read{0}, wrong{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < kThreads; ++t) {
    threads.emplace_back([&] {
      const int value = Read(id);
      if (value == 5) ++read;
      else if (value != -1) ++wrong;
      ++tried;
      while (tried < kThreads) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
  }
  for (auto& thread : threads) thread.join();
  EXPECT_EQ(wrong, 0);
  EXPECT_GT(read, 100);
  EXPECT_LT(read, kThreads);
  EXPECT_EQ(Read(id), 5) << "marks of finished threads can be used again";
}

// Readers without a pin, readers with one, writers and evictions, all at once.
TEST_F(UnpinnedReadTest, ConcurrentWritersAndEvictionsNeverShowATornPage) {
  MakePool(24, 2);
  constexpr size_t kPages = 40;
  std::vector<page_id_t> ids;
  for (size_t i = 0; i < kPages; ++i) ids.push_back(NewPageWith(static_cast<uint8_t>(i)));

  std::atomic<int> wrong{0}, unpinned{0};
  std::vector<std::thread> threads;
  for (int t = 0; t < 8; ++t) {
    threads.emplace_back([&, t] {
      std::mt19937_64 rng(static_cast<uint64_t>(t) + 1);
      for (int i = 0; i < 6000; ++i) {
        // Mostly a few pages, so that these are also written while being read.
        const size_t page = rng() % 4 != 0 ? rng() % 4 : rng() % kPages;
        if (rng() % 16 == 0) {
          // The page's number in the low bits; what else is in there changes.
          Stamp(ids[page], static_cast<uint8_t>(page + (rng() % 6) * kPages));
          continue;
        }
        int value = Read(ids[page]);
        if (value >= 0) ++unpinned;
        if (value == -1) {
          auto guard = pool_->FetchPageRead(ids[page]);
          if (!guard.ok()) continue;
          pool_->AllowUnpinnedReads(guard.value());
          value = std::to_integer<int>(guard.value().data()[kPageSize - 1]);
        }
        if (value < 0 || static_cast<size_t>(value) % kPages != page) ++wrong;
      }
    });
  }
  for (auto& thread : threads) thread.join();
  EXPECT_EQ(wrong, 0);
  EXPECT_GT(unpinned, 0);
  EXPECT_EQ(pool_->pinned_count(), 0u);
}

// While a changed page is written out, the pool's lock is let go. These hold a
// thread exactly there and let others in.
class WhileWritingTest : public BufferPoolTest {
 protected:
  // Writing a page asks for its log first, which is where a thread can be held.
  class HoldingLog final : public LogFlushInterface {
   public:
    lsn_t GetFlushedLsn() const override { return 1000; }
    Status EnsureFlushed(lsn_t lsn) override {
      std::unique_lock lock(latch_);
      if (lsn != hold_) return Status::Ok();
      held_ = true;
      changed_.notify_all();
      changed_.wait(lock, [&] { return hold_ != lsn; });
      return Status::Ok();
    }
    void Hold(lsn_t lsn) {
      std::lock_guard lock(latch_);
      hold_ = lsn;
      held_ = false;
    }
    void WaitUntilHeld() {
      std::unique_lock lock(latch_);
      ASSERT_TRUE(changed_.wait_for(lock, std::chrono::seconds(20), [&] { return held_; }));
    }
    void LetGo() {
      std::lock_guard lock(latch_);
      hold_ = kInvalidLsn;
      changed_.notify_all();
    }

   private:
    std::mutex latch_;
    std::condition_variable changed_;
    lsn_t hold_ = kInvalidLsn;
    bool held_ = false;
  };
  static constexpr lsn_t kHeld = 77;

  // Three pages on disk and room for two. `old_` is in memory, changed, and next
  // to go; `other_` is in memory; `wanted_` is not.
  void SetUp() override {
    BufferPoolTest::SetUp();
    MakePool(2);
    pool_->set_log(&log_);
    for (page_id_t* id : {&old_, &other_, &wanted_}) {
      *id = pool_->NewPage().value().page_id();
      Stamp(*id, 1);
    }
    ASSERT_TRUE(pool_->FlushAll().ok());
    Stamp(old_, 2);
    {
      auto guard = pool_->FetchPageWrite(old_).value();
      PageHeader header = PageHeader::Decode(guard.data());
      header.lsn = kHeld;
      header.Encode(guard.mutable_data());
    }
    ASSERT_TRUE(Reads(other_, 1));
    ASSERT_TRUE(Reads(other_, 1));
    log_.Hold(kHeld);
  }
  void TearDown() override {
    log_.LetGo();
    BufferPoolTest::TearDown();
  }

  HoldingLog log_;
  page_id_t old_ = 0, other_ = 0, wanted_ = 0;
};

TEST_F(WhileWritingTest, APageSomeoneElseBringsInIsNotBroughtInTwice) {
  bool first_saw_it = false;
  std::thread first([&] { first_saw_it = Reads(wanted_, 9); });
  log_.WaitUntilHeld();
  Stamp(wanted_, 9);
  log_.LetGo();
  first.join();
  EXPECT_TRUE(first_saw_it) << "it read the page from disk, from before the change";
  EXPECT_TRUE(Reads(wanted_, 9));
  for (const page_id_t id : {old_, other_, old_, other_}) (void)Reads(id, 0);
  EXPECT_TRUE(Reads(wanted_, 9)) << "the change is lost";
  EXPECT_TRUE(Reads(old_, 2));
  EXPECT_EQ(pool_->pinned_count(), 0u);
}

TEST_F(WhileWritingTest, APageIsDeletedOnlyOnceItIsWritten) {
  bool kept = false;
  std::atomic<bool> has_it{false}, look{false};
  std::thread first([&] {
    auto guard = pool_->FetchPageRead(wanted_);
    has_it = true;
    while (!look) std::this_thread::yield();
    kept = guard.ok() && guard.value().data()[kPageSize - 1] == std::byte{1} &&
           guard.value().page_id() == wanted_;
  });
  log_.WaitUntilHeld();
  std::thread second([&] { EXPECT_TRUE(pool_->DeletePage(old_).ok()); });
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  log_.LetGo();
  second.join();
  while (!has_it) std::this_thread::yield();
  // Were the memory of the deleted page given out twice, this would take it.
  Stamp(other_, 5);
  const page_id_t fresh = pool_->NewPage().value().page_id();
  Stamp(fresh, 6);
  look = true;
  first.join();
  EXPECT_TRUE(kept) << "another page was read into the same memory";
  EXPECT_TRUE(Reads(other_, 5));
  EXPECT_TRUE(Reads(fresh, 6));
  EXPECT_EQ(pool_->pinned_count(), 0u);
}

TEST_F(WhileWritingTest, APageBeingFlushedIsNotEvicted) {
  std::thread first([&] { EXPECT_TRUE(pool_->FlushPage(old_).ok()); });
  log_.WaitUntilHeld();
  EXPECT_TRUE(Reads(wanted_, 1));
  log_.LetGo();
  first.join();
  EXPECT_TRUE(Reads(old_, 2)) << "another page was written in its place";
  EXPECT_TRUE(Reads(other_, 1));
  EXPECT_TRUE(Reads(wanted_, 1));
  EXPECT_TRUE(Reads(old_, 2));
}

// As when a page is changed while a flush is under way. The later change has to be
// written as well, whenever the page goes.
TEST_F(WhileWritingTest, AChangeDuringAFlushIsNotForgotten) {
  auto guard = std::make_unique<WritePageGuard>(pool_->FetchPageWrite(old_).value());
  std::thread first([&] { EXPECT_TRUE(pool_->FlushPage(old_).ok()); });
  log_.WaitUntilHeld();
  guard->MarkDirty();
  guard.reset();
  log_.LetGo();
  first.join();
  const uint64_t before = pool_->stats().pages_written;
  ASSERT_TRUE(pool_->FlushPage(old_).ok());
  EXPECT_EQ(pool_->stats().pages_written, before + 1);
}

}  // namespace
}  // namespace slate
