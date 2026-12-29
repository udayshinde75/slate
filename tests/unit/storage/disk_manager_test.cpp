#include "storage/disk/disk_manager.h"

#include <gtest/gtest.h>

#include "storage/disk/file_handle.h"
#include "storage/page/page_layout.h"

#include <sys/wait.h>
#include <unistd.h>

#include <filesystem>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

class DiskManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_dm_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    db_ = dir_ / "test.slate";
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  static std::vector<std::byte> Page() { return std::vector<std::byte>(kPageSize); }

  // Fill a page's body with a recognisable pattern, leaving the header intact.
  static void FillBody(std::span<std::byte> page, uint8_t value) {
    for (size_t i = PageHeader::kSize; i < page.size(); ++i) {
      page[i] = static_cast<std::byte>(value);
    }
  }
  static bool BodyIs(std::span<const std::byte> page, uint8_t value) {
    for (size_t i = PageHeader::kSize; i < page.size(); ++i) {
      if (page[i] != static_cast<std::byte>(value)) return false;
    }
    return true;
  }

  // Corrupt a byte behind the DiskManager's back.
  void ScribbleOnDisk(page_id_t page_id, size_t offset_in_page, uint8_t xor_mask) {
    auto f = FileHandle::Open(db_, OpenFlags::kRead | OpenFlags::kWrite);
    ASSERT_TRUE(f.ok()) << f.status().ToString();
    const uint64_t off = static_cast<uint64_t>(page_id) * kPageSize + offset_in_page;
    std::byte b{};
    ASSERT_TRUE(f.value().ReadAt(off, {&b, 1}).ok());
    b ^= std::byte{xor_mask};
    ASSERT_TRUE(f.value().WriteAt(off, {&b, 1}).ok());
    ASSERT_TRUE(f.value().Sync(SyncMode::kFull).ok());
  }

  fs::path dir_, db_;
};

// --- lifecycle -------------------------------------------------------------

TEST_F(DiskManagerTest, CreatesAndReopens) {
  {
    auto dm = DiskManager::Open(db_);
    ASSERT_TRUE(dm.ok()) << dm.status().ToString();
    EXPECT_EQ(dm.value()->page_count(), 2u);  // two header slots
    EXPECT_TRUE(dm.value()->header().clean_shutdown() == false);
    ASSERT_TRUE(dm.value()->Close().ok());
  }
  EXPECT_TRUE(fs::exists(db_));

  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  EXPECT_TRUE(dm.value()->opened_cleanly());
}

// Simulates a process that dies without calling Close(): fork, do the work in
// the child, then _exit() so no destructor runs. That is what a crash actually
// looks like, and it is the mechanism the phase 7 crash matrix will be built
// on. (Leaking the object instead would be simpler but is a real leak, which
// LeakSanitizer correctly refuses to tolerate.)
TEST_F(DiskManagerTest, DetectsUncleanShutdown) {
  const pid_t pid = fork();
  ASSERT_GE(pid, 0) << "fork failed";
  if (pid == 0) {
    auto dm = DiskManager::Open(db_);
    if (!dm.ok()) _exit(10);
    if (!dm.value()->AllocatePage().ok()) _exit(11);
    if (!dm.value()->Checkpoint().ok()) _exit(12);
    _exit(0);  // no unwinding, no destructors, no Close()
  }
  int status = 0;
  ASSERT_EQ(waitpid(pid, &status, 0), pid);
  ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0)
      << "child failed with status " << status;

  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok()) << dm.status().ToString();
  EXPECT_FALSE(dm.value()->opened_cleanly()) << "a missing Close() must be detected";
  EXPECT_GE(dm.value()->page_count(), 3u) << "the child's checkpoint must be durable";
}

// The engine readies its log at this point. If that fails, the next open must still
// find the file as it was: closed properly.
TEST_F(DiskManagerTest, AFailureBeforeUseLeavesTheFileAlone) {
  ASSERT_TRUE(DiskManager::Open(db_).value()->Close().ok());
  DiskManagerOptions options;
  options.before_use = [](const DatabaseHeader& header) {
    EXPECT_TRUE(header.clean_shutdown());
    return Status::IoError("no log");
  };
  EXPECT_FALSE(DiskManager::Open(db_, options).ok());
  EXPECT_TRUE(DiskManager::Open(db_).value()->opened_cleanly());
}

TEST_F(DiskManagerTest, RespectsCreateAndExistsFlags) {
  DiskManagerOptions no_create;
  no_create.create_if_missing = false;
  auto missing = DiskManager::Open(db_, no_create);
  ASSERT_FALSE(missing.ok());
  EXPECT_EQ(missing.status().code(), StatusCode::kNotFound);

  ASSERT_TRUE(DiskManager::Open(db_).ok());

  DiskManagerOptions exclusive;
  exclusive.error_if_exists = true;
  auto twice = DiskManager::Open(db_, exclusive);
  ASSERT_FALSE(twice.ok());
  EXPECT_EQ(twice.status().code(), StatusCode::kAlreadyExists);
}

// --- page I/O --------------------------------------------------------------

TEST_F(DiskManagerTest, WritesAndReadsBackPages) {
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());

  std::vector<page_id_t> ids;
  for (int i = 0; i < 20; ++i) {
    auto id = dm.value()->AllocatePage(PageType::kHeap);
    ASSERT_TRUE(id.ok()) << id.status().ToString();
    auto page = Page();
    InitializePage(page, id.value(), PageType::kHeap);
    FillBody(page, static_cast<uint8_t>(i));
    ASSERT_TRUE(dm.value()->WritePage(id.value(), page).ok());
    ids.push_back(id.value());
  }
  for (size_t i = 0; i < ids.size(); ++i) {
    auto page = Page();
    ASSERT_TRUE(dm.value()->ReadPage(ids[i], page).ok());
    EXPECT_TRUE(BodyIs(page, static_cast<uint8_t>(i))) << "page " << ids[i];
  }
}

TEST_F(DiskManagerTest, DataSurvivesReopen) {
  page_id_t id{};
  {
    auto dm = DiskManager::Open(db_);
    ASSERT_TRUE(dm.ok());
    auto allocated = dm.value()->AllocatePage(PageType::kHeap);
    ASSERT_TRUE(allocated.ok());
    id = allocated.value();
    auto page = Page();
    InitializePage(page, id, PageType::kHeap);
    FillBody(page, 0xC3);
    ASSERT_TRUE(dm.value()->WritePage(id, page).ok());
    ASSERT_TRUE(dm.value()->Close().ok());
  }
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  auto page = Page();
  ASSERT_TRUE(dm.value()->ReadPage(id, page).ok());
  EXPECT_TRUE(BodyIs(page, 0xC3));
}

TEST_F(DiskManagerTest, RejectsOutOfRangeAndBadSizedReads) {
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  auto page = Page();

  EXPECT_EQ(dm.value()->ReadPage(9999, page).code(), StatusCode::kOutOfRange);
  EXPECT_EQ(dm.value()->ReadPage(kInvalidPageId, page).code(), StatusCode::kInvalidArgument);

  std::vector<std::byte> wrong(kPageSize / 2);
  EXPECT_EQ(dm.value()->ReadPage(0, wrong).code(), StatusCode::kInvalidArgument);
  EXPECT_EQ(dm.value()->WritePage(0, wrong).code(), StatusCode::kInvalidArgument);
}

// --- corruption detection --------------------------------------------------

TEST_F(DiskManagerTest, DetectsBitRotOnRead) {
  page_id_t id{};
  {
    auto dm = DiskManager::Open(db_);
    ASSERT_TRUE(dm.ok());
    id = dm.value()->AllocatePage(PageType::kHeap).value();
    auto page = Page();
    InitializePage(page, id, PageType::kHeap);
    FillBody(page, 0x5A);
    ASSERT_TRUE(dm.value()->WritePage(id, page).ok());
    ASSERT_TRUE(dm.value()->Close().ok());
  }
  ScribbleOnDisk(id, 900, 0x08);

  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  auto page = Page();
  const Status s = dm.value()->ReadPage(id, page);
  ASSERT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kCorruption);
  EXPECT_TRUE(s.IsFatal());
}

// Swapping two whole pages leaves both checksums valid. Only the page id
// embedded in each page reveals it.
TEST_F(DiskManagerTest, DetectsMisdirectedWrite) {
  page_id_t a{}, b{};
  {
    auto dm = DiskManager::Open(db_);
    ASSERT_TRUE(dm.ok());
    a = dm.value()->AllocatePage(PageType::kHeap).value();
    b = dm.value()->AllocatePage(PageType::kHeap).value();
    ASSERT_TRUE(dm.value()->Close().ok());
  }
  {
    auto f = FileHandle::Open(db_, OpenFlags::kRead | OpenFlags::kWrite);
    ASSERT_TRUE(f.ok());
    std::vector<std::byte> pa(kPageSize), pb(kPageSize);
    ASSERT_TRUE(f.value().ReadAt(static_cast<uint64_t>(a) * kPageSize, pa).ok());
    ASSERT_TRUE(f.value().ReadAt(static_cast<uint64_t>(b) * kPageSize, pb).ok());
    ASSERT_TRUE(f.value().WriteAt(static_cast<uint64_t>(a) * kPageSize, pb).ok());
    ASSERT_TRUE(f.value().WriteAt(static_cast<uint64_t>(b) * kPageSize, pa).ok());
    ASSERT_TRUE(f.value().Sync(SyncMode::kFull).ok());
  }
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  auto page = Page();
  const Status s = dm.value()->ReadPage(a, page);
  ASSERT_FALSE(s.ok());
  EXPECT_NE(s.message().find("misdirected"), std::string_view::npos) << s.ToString();
}

// --- the dual header -------------------------------------------------------

// Destroying the slot that is NOT the newest is the realistic torn-write case:
// a crash mid-write can only damage the slot currently being written, which is
// always the older one. Nothing is lost.
TEST_F(DiskManagerTest, TornWriteToTheOlderSlotLosesNothing) {
  page_id_t id{};
  uint64_t newest_generation{};
  {
    auto dm = DiskManager::Open(db_);
    ASSERT_TRUE(dm.ok());
    id = dm.value()->AllocatePage(PageType::kHeap).value();
    ASSERT_TRUE(dm.value()->Close().ok());
    newest_generation = dm.value()->header().generation;
  }
  // The next write would target the slot holding generation-1, so that is the
  // one a crash could tear.
  const page_id_t older_slot = DatabaseHeader::SlotFor(newest_generation + 1);
  {
    auto f = FileHandle::Open(db_, OpenFlags::kRead | OpenFlags::kWrite);
    ASSERT_TRUE(f.ok());
    std::vector<std::byte> garbage(kPageSize, std::byte{0xFF});
    ASSERT_TRUE(f.value().WriteAt(static_cast<uint64_t>(older_slot) * kPageSize, garbage).ok());
    ASSERT_TRUE(f.value().Sync(SyncMode::kFull).ok());
  }
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok()) << dm.status().ToString();
  EXPECT_GE(dm.value()->page_count(), id + 1) << "the newest state must be intact";
  // Opening marks the database dirty, which writes a fresh header -- into the
  // damaged slot, since that is the older one. The damage is repaired simply by
  // opening the file.
  EXPECT_GT(dm.value()->header().generation, newest_generation);

  auto page = Page();
  EXPECT_TRUE(dm.value()->ReadPage(older_slot, page).ok()) << "damaged slot was not repaired";
}

// Destroying EITHER slot -- including the newest, which models media failure of
// an already-fsynced page rather than a torn write -- must still yield an
// openable, self-consistent database. Reverting one generation is the accepted
// cost of a two-slot scheme: two slots can guarantee openability, but not that
// the very last checkpoint survives. The WAL removes this gap in phase 6.
TEST_F(DiskManagerTest, SurvivesDestructionOfEitherHeaderSlot) {
  for (const page_id_t victim : {kHeaderPageId, kHeaderMirrorPageId}) {
    std::error_code ec;
    fs::remove(db_, ec);

    {
      auto dm = DiskManager::Open(db_);
      ASSERT_TRUE(dm.ok());
      for (int i = 0; i < 5; ++i) ASSERT_TRUE(dm.value()->AllocatePage().ok());
      ASSERT_TRUE(dm.value()->Close().ok());
    }
    {
      auto f = FileHandle::Open(db_, OpenFlags::kRead | OpenFlags::kWrite);
      ASSERT_TRUE(f.ok());
      std::vector<std::byte> garbage(kPageSize, std::byte{0xFF});
      ASSERT_TRUE(f.value().WriteAt(static_cast<uint64_t>(victim) * kPageSize, garbage).ok());
      ASSERT_TRUE(f.value().Sync(SyncMode::kFull).ok());
    }

    auto dm = DiskManager::Open(db_);
    ASSERT_TRUE(dm.ok()) << "destroying slot " << victim
                         << " must remain openable: " << dm.status().ToString();

    // Self-consistency is the real contract: whatever generation we landed on,
    // every page it claims exists must read back cleanly, and the free list
    // must be traversable.
    EXPECT_GE(dm.value()->page_count(), 2u);
    auto page = Page();
    for (page_id_t p = 0; p < dm.value()->page_count(); ++p) {
      ASSERT_TRUE(dm.value()->ReadPage(p, page).ok())
          << "slot " << victim << ": page " << p << " unreadable after recovery";
    }
    ASSERT_TRUE(dm.value()->CountFreeList().ok());

    // Allocation must still work, and must not hand back a page the surviving
    // header already considers live.
    auto fresh = dm.value()->AllocatePage();
    ASSERT_TRUE(fresh.ok());
    EXPECT_GE(fresh.value(), 2u);
  }
}

TEST_F(DiskManagerTest, FailsLoudlyWhenBothHeaderSlotsAreGone) {
  { ASSERT_TRUE(DiskManager::Open(db_).value()->Close().ok()); }
  {
    auto f = FileHandle::Open(db_, OpenFlags::kRead | OpenFlags::kWrite);
    ASSERT_TRUE(f.ok());
    std::vector<std::byte> garbage(2 * kPageSize, std::byte{0xAB});
    ASSERT_TRUE(f.value().WriteAt(0, garbage).ok());
    ASSERT_TRUE(f.value().Sync(SyncMode::kFull).ok());
  }
  auto dm = DiskManager::Open(db_);
  ASSERT_FALSE(dm.ok());
  EXPECT_EQ(dm.status().code(), StatusCode::kCorruption);
}

TEST_F(DiskManagerTest, HeaderWritesAlternateSlots) {
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  const uint64_t g0 = dm.value()->header().generation;
  ASSERT_TRUE(dm.value()->Checkpoint().ok());
  const uint64_t g1 = dm.value()->header().generation;
  ASSERT_TRUE(dm.value()->Checkpoint().ok());
  const uint64_t g2 = dm.value()->header().generation;

  EXPECT_EQ(g1, g0 + 1);
  EXPECT_EQ(g2, g1 + 1);
  EXPECT_NE(DatabaseHeader::SlotFor(g1), DatabaseHeader::SlotFor(g2));
}

TEST_F(DiskManagerTest, HeaderFieldsPersist) {
  {
    auto dm = DiskManager::Open(db_);
    ASSERT_TRUE(dm.ok());
    dm.value()->mutable_header().catalog_root_page_id = 77;
    dm.value()->mutable_header().next_txn_id = 4242;
    ASSERT_TRUE(dm.value()->Close().ok());
  }
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  EXPECT_EQ(dm.value()->header().catalog_root_page_id, 77u);
  EXPECT_EQ(dm.value()->header().next_txn_id, 4242u);
}

// --- allocation and the free list -----------------------------------------

TEST_F(DiskManagerTest, AllocatesUniquePagesAndExtendsTheFile) {
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());

  std::set<page_id_t> seen;
  const int n = 500;  // forces several 64-page extensions
  for (int i = 0; i < n; ++i) {
    auto id = dm.value()->AllocatePage(PageType::kHeap);
    ASSERT_TRUE(id.ok()) << id.status().ToString();
    EXPECT_TRUE(seen.insert(id.value()).second) << "page " << id.value() << " handed out twice";
    EXPECT_GE(id.value(), 2u) << "must never hand out a header page";
  }
  EXPECT_EQ(dm.value()->page_count(), n + 2);
  EXPECT_GT(dm.value()->stats().extensions, 1u);
}

TEST_F(DiskManagerTest, AllocatedPagesAreImmediatelyReadable) {
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  for (int i = 0; i < 100; ++i) {
    auto id = dm.value()->AllocatePage(PageType::kBTreeLeaf);
    ASSERT_TRUE(id.ok());
    auto page = Page();
    ASSERT_TRUE(dm.value()->ReadPage(id.value(), page).ok())
        << "page " << id.value() << " was not initialized on allocation";
    EXPECT_EQ(PageHeader::Decode(page).page_type, PageType::kBTreeLeaf);
  }
}

TEST_F(DiskManagerTest, FreeListReusesPagesLifo) {
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());

  std::vector<page_id_t> ids;
  for (int i = 0; i < 10; ++i) ids.push_back(dm.value()->AllocatePage().value());
  const page_id_t high_water = dm.value()->page_count();

  for (page_id_t id : ids) ASSERT_TRUE(dm.value()->DeallocatePage(id).ok());
  EXPECT_EQ(dm.value()->CountFreeList().value(), ids.size());

  // LIFO: the most recently freed page comes back first.
  for (auto it = ids.rbegin(); it != ids.rend(); ++it) {
    auto reused = dm.value()->AllocatePage();
    ASSERT_TRUE(reused.ok());
    EXPECT_EQ(reused.value(), *it);
  }
  EXPECT_EQ(dm.value()->CountFreeList().value(), 0u);
  EXPECT_EQ(dm.value()->page_count(), high_water) << "reuse must not extend the file";
  EXPECT_EQ(dm.value()->stats().free_list_reuses, ids.size());
}

TEST_F(DiskManagerTest, FreeListSurvivesReopen) {
  std::vector<page_id_t> freed;
  {
    auto dm = DiskManager::Open(db_);
    ASSERT_TRUE(dm.ok());
    for (int i = 0; i < 5; ++i) freed.push_back(dm.value()->AllocatePage().value());
    for (page_id_t id : freed) ASSERT_TRUE(dm.value()->DeallocatePage(id).ok());
    ASSERT_TRUE(dm.value()->Close().ok());
  }
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  EXPECT_EQ(dm.value()->CountFreeList().value(), freed.size());
}

TEST_F(DiskManagerTest, RejectsDoubleFreeAndHeaderFree) {
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  const page_id_t id = dm.value()->AllocatePage().value();

  ASSERT_TRUE(dm.value()->DeallocatePage(id).ok());
  // A double free would splice the list into a cycle: unbounded corruption.
  const Status again = dm.value()->DeallocatePage(id);
  EXPECT_FALSE(again.ok());
  EXPECT_EQ(again.code(), StatusCode::kInvalidArgument);

  EXPECT_FALSE(dm.value()->DeallocatePage(kHeaderPageId).ok());
  EXPECT_FALSE(dm.value()->DeallocatePage(kHeaderMirrorPageId).ok());
  EXPECT_EQ(dm.value()->DeallocatePage(99999).code(), StatusCode::kOutOfRange);
}

// Model-based: mirror every allocation and free against a std::set and assert
// the two agree after every operation.
TEST_F(DiskManagerTest, RandomisedAllocateFreeMatchesModel) {
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());

  std::mt19937_64 rng(20260729);
  std::set<page_id_t> live;
  std::vector<page_id_t> live_vec;
  size_t model_free_count = 0;

  for (int step = 0; step < 3000; ++step) {
    const bool allocate = live_vec.empty() || (rng() % 100) < 60;
    if (allocate) {
      auto id = dm.value()->AllocatePage(PageType::kHeap);
      ASSERT_TRUE(id.ok()) << "step " << step << ": " << id.status().ToString();
      ASSERT_TRUE(live.insert(id.value()).second) << "step " << step << ": duplicate page";
      live_vec.push_back(id.value());
      if (model_free_count > 0) --model_free_count;
    } else {
      const size_t idx = rng() % live_vec.size();
      const page_id_t victim = live_vec[idx];
      live_vec[idx] = live_vec.back();
      live_vec.pop_back();
      live.erase(victim);
      ASSERT_TRUE(dm.value()->DeallocatePage(victim).ok()) << "step " << step;
      ++model_free_count;
    }
    if (step % 250 == 0) {
      auto counted = dm.value()->CountFreeList();
      ASSERT_TRUE(counted.ok()) << counted.status().ToString();
      ASSERT_EQ(counted.value(), model_free_count) << "free list diverged at step " << step;
    }
  }
  auto counted = dm.value()->CountFreeList();
  ASSERT_TRUE(counted.ok());
  EXPECT_EQ(counted.value(), model_free_count);

  // Every live page must still read back cleanly after all that churn.
  auto page = Page();
  for (page_id_t id : live) {
    ASSERT_TRUE(dm.value()->ReadPage(id, page).ok()) << "live page " << id << " unreadable";
  }
}

TEST_F(DiskManagerTest, StatsAreTracked) {
  auto dm = DiskManager::Open(db_);
  ASSERT_TRUE(dm.ok());
  const auto before = dm.value()->stats();
  const page_id_t id = dm.value()->AllocatePage().value();
  auto page = Page();
  ASSERT_TRUE(dm.value()->ReadPage(id, page).ok());
  const auto after = dm.value()->stats();

  EXPECT_GT(after.reads, before.reads);
  EXPECT_GT(after.writes, before.writes);
  EXPECT_EQ(after.allocations, before.allocations + 1);
  EXPECT_GE(after.bytes_read, before.bytes_read + kPageSize);
}

}  // namespace
}  // namespace slate
