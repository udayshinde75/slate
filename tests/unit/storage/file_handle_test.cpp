#include "storage/disk/file_handle.h"

#include <gtest/gtest.h>

#include <slate/config.h>

#include <algorithm>
#include <cstring>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

class FileHandleTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_test_" + std::to_string(::testing::UnitTest::GetInstance()->random_seed()) +
            "_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }
  fs::path Path(std::string_view name) const { return dir_ / name; }

  static std::span<const std::byte> AsBytes(const std::vector<uint8_t>& v) {
    return {reinterpret_cast<const std::byte*>(v.data()), v.size()};
  }
  static std::span<std::byte> AsWritableBytes(std::vector<uint8_t>& v) {
    return {reinterpret_cast<std::byte*>(v.data()), v.size()};
  }

  fs::path dir_;
};

TEST_F(FileHandleTest, DefaultConstructedIsClosed) {
  FileHandle h;
  EXPECT_FALSE(h.IsOpen());
}

TEST_F(FileHandleTest, OpenMissingFileWithoutCreateIsNotFound) {
  auto r = FileHandle::Open(Path("absent.slate"), OpenFlags::kRead);
  ASSERT_FALSE(r.ok());
  EXPECT_EQ(r.status().code(), StatusCode::kNotFound);
}

TEST_F(FileHandleTest, ExclusiveCreateFailsOnSecondAttempt) {
  const auto p = Path("once.slate");
  auto first = FileHandle::Open(p, OpenFlags::kWrite | OpenFlags::kCreate | OpenFlags::kExclusive);
  ASSERT_TRUE(first.ok()) << first.status().ToString();

  auto second = FileHandle::Open(p, OpenFlags::kWrite | OpenFlags::kCreate | OpenFlags::kExclusive);
  ASSERT_FALSE(second.ok());
  EXPECT_EQ(second.status().code(), StatusCode::kAlreadyExists);
}

TEST_F(FileHandleTest, WriteThenReadRoundTrips) {
  auto r = FileHandle::Open(Path("rt.slate"),
                            OpenFlags::kRead | OpenFlags::kWrite | OpenFlags::kCreate);
  ASSERT_TRUE(r.ok()) << r.status().ToString();
  FileHandle file = std::move(r).value();

  std::vector<uint8_t> page(kPageSize);
  std::mt19937_64 rng(1234);
  for (auto& b : page) b = static_cast<uint8_t>(rng());

  ASSERT_TRUE(file.WriteAt(0, AsBytes(page)).ok());

  std::vector<uint8_t> read_back(kPageSize, 0);
  ASSERT_TRUE(file.ReadAt(0, AsWritableBytes(read_back)).ok());
  EXPECT_EQ(page, read_back);
}

TEST_F(FileHandleTest, PositionalIoIsIndependentOfOrder) {
  auto r = FileHandle::Open(Path("pos.slate"),
                            OpenFlags::kRead | OpenFlags::kWrite | OpenFlags::kCreate);
  ASSERT_TRUE(r.ok());
  FileHandle file = std::move(r).value();

  // Write pages 0..7 out of order; each page is filled with its own index.
  const std::vector<int> order = {3, 0, 7, 1, 6, 2, 5, 4};
  for (int i : order) {
    std::vector<uint8_t> page(kPageSize, static_cast<uint8_t>(i));
    ASSERT_TRUE(file.WriteAt(static_cast<uint64_t>(i) * kPageSize, AsBytes(page)).ok());
  }

  for (int i = 0; i < 8; ++i) {
    std::vector<uint8_t> page(kPageSize, 0);
    ASSERT_TRUE(file.ReadAt(static_cast<uint64_t>(i) * kPageSize, AsWritableBytes(page)).ok());
    EXPECT_TRUE(std::all_of(page.begin(), page.end(),
                            [i](uint8_t b) { return b == static_cast<uint8_t>(i); }))
        << "page " << i << " has wrong contents";
  }

  auto size = file.Size();
  ASSERT_TRUE(size.ok());
  EXPECT_EQ(size.value(), 8u * kPageSize);
}

// Reading past the end must be reported as corruption, not silently accepted
// as a short read. A short read that returns success is exactly how a torn
// file turns into wrong query results.
TEST_F(FileHandleTest, ReadPastEndOfFileIsCorruption) {
  auto r = FileHandle::Open(Path("short.slate"),
                            OpenFlags::kRead | OpenFlags::kWrite | OpenFlags::kCreate);
  ASSERT_TRUE(r.ok());
  FileHandle file = std::move(r).value();

  std::vector<uint8_t> half(kPageSize / 2, 0xAB);
  ASSERT_TRUE(file.WriteAt(0, AsBytes(half)).ok());

  std::vector<uint8_t> full(kPageSize, 0);
  const Status s = file.ReadAt(0, AsWritableBytes(full));
  ASSERT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kCorruption);
  EXPECT_TRUE(s.IsFatal());
}

TEST_F(FileHandleTest, DataSurvivesCloseAndReopen) {
  const auto p = Path("persist.slate");
  std::vector<uint8_t> page(kPageSize, 0x5A);
  {
    auto r = FileHandle::Open(p, OpenFlags::kRead | OpenFlags::kWrite | OpenFlags::kCreate);
    ASSERT_TRUE(r.ok());
    FileHandle file = std::move(r).value();
    ASSERT_TRUE(file.WriteAt(0, AsBytes(page)).ok());
    ASSERT_TRUE(file.Sync(SyncMode::kFull).ok());
    ASSERT_TRUE(file.Close().ok());
    EXPECT_FALSE(file.IsOpen());
    EXPECT_TRUE(file.Close().ok());  // idempotent
  }
  auto r = FileHandle::Open(p, OpenFlags::kRead);
  ASSERT_TRUE(r.ok());
  std::vector<uint8_t> back(kPageSize, 0);
  ASSERT_TRUE(r.value().ReadAt(0, AsWritableBytes(back)).ok());
  EXPECT_EQ(page, back);
}

TEST_F(FileHandleTest, AllSyncModesSucceed) {
  auto r = FileHandle::Open(Path("sync.slate"),
                            OpenFlags::kRead | OpenFlags::kWrite | OpenFlags::kCreate);
  ASSERT_TRUE(r.ok());
  FileHandle file = std::move(r).value();
  std::vector<uint8_t> data(512, 0x11);
  ASSERT_TRUE(file.WriteAt(0, AsBytes(data)).ok());

  for (SyncMode mode : {SyncMode::kNone, SyncMode::kBarrier, SyncMode::kFull}) {
    EXPECT_TRUE(file.Sync(mode).ok()) << "sync mode " << SyncModeName(mode);
  }
}

TEST_F(FileHandleTest, PreallocateReservesSpace) {
  auto r = FileHandle::Open(Path("prealloc.slate"),
                            OpenFlags::kRead | OpenFlags::kWrite | OpenFlags::kCreate);
  ASSERT_TRUE(r.ok());
  FileHandle file = std::move(r).value();

  const uint64_t want = static_cast<uint64_t>(kFileExtendChunkPages) * kPageSize;
  ASSERT_TRUE(file.Preallocate(want).ok());

  auto size = file.Size();
  ASSERT_TRUE(size.ok());
  EXPECT_GE(size.value(), want);

  // Preallocated space must read back as zeros, not as whatever was on the disk.
  std::vector<uint8_t> page(kPageSize, 0xFF);
  ASSERT_TRUE(file.ReadAt(0, AsWritableBytes(page)).ok());
  EXPECT_TRUE(std::all_of(page.begin(), page.end(), [](uint8_t b) { return b == 0; }));
}

TEST_F(FileHandleTest, TruncateShrinksAndGrows) {
  auto r = FileHandle::Open(Path("trunc.slate"),
                            OpenFlags::kRead | OpenFlags::kWrite | OpenFlags::kCreate);
  ASSERT_TRUE(r.ok());
  FileHandle file = std::move(r).value();

  std::vector<uint8_t> data(4 * kPageSize, 0x77);
  ASSERT_TRUE(file.WriteAt(0, AsBytes(data)).ok());
  ASSERT_TRUE(file.Truncate(kPageSize).ok());
  EXPECT_EQ(file.Size().value(), kPageSize);

  ASSERT_TRUE(file.Truncate(2 * kPageSize).ok());
  EXPECT_EQ(file.Size().value(), 2u * kPageSize);
}

TEST_F(FileHandleTest, MoveTransfersOwnership) {
  auto r = FileHandle::Open(Path("move.slate"),
                            OpenFlags::kRead | OpenFlags::kWrite | OpenFlags::kCreate);
  ASSERT_TRUE(r.ok());
  FileHandle a = std::move(r).value();
  ASSERT_TRUE(a.IsOpen());

  FileHandle b = std::move(a);
  EXPECT_TRUE(b.IsOpen());
  EXPECT_FALSE(a.IsOpen());  // NOLINT(bugprone-use-after-move)

  std::vector<uint8_t> data(64, 0x42);
  EXPECT_TRUE(b.WriteAt(0, AsBytes(data)).ok());

  FileHandle c;
  c = std::move(b);
  EXPECT_TRUE(c.IsOpen());
  EXPECT_FALSE(b.IsOpen());  // NOLINT(bugprone-use-after-move)
}

TEST_F(FileHandleTest, SyncDirectorySucceeds) {
  // Creating a file and syncing only its contents is not enough: the directory
  // entry needs its own fsync or the file may not exist after a crash.
  auto r = FileHandle::Open(Path("indir.slate"), OpenFlags::kWrite | OpenFlags::kCreate);
  ASSERT_TRUE(r.ok());
  EXPECT_TRUE(FileHandle::SyncDirectory(dir_).ok());
}

TEST_F(FileHandleTest, LargeWriteBeyondSingleSyscall) {
  auto r = FileHandle::Open(Path("large.slate"),
                            OpenFlags::kRead | OpenFlags::kWrite | OpenFlags::kCreate);
  ASSERT_TRUE(r.ok());
  FileHandle file = std::move(r).value();

  std::vector<uint8_t> big(8u << 20);  // 8 MiB
  std::mt19937_64 rng(2026);
  for (auto& b : big) b = static_cast<uint8_t>(rng());

  ASSERT_TRUE(file.WriteAt(0, AsBytes(big)).ok());
  std::vector<uint8_t> back(big.size(), 0);
  ASSERT_TRUE(file.ReadAt(0, AsWritableBytes(back)).ok());
  EXPECT_EQ(big, back);
}

}  // namespace
}  // namespace slate
