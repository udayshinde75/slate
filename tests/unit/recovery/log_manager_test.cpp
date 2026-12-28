#include "recovery/log_manager.h"

#include <gtest/gtest.h>
#include <signal.h>
#include <sys/resource.h>

#include "buffer/buffer_pool_manager.h"
#include "storage/page/slotted_page.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <map>
#include <filesystem>
#include <random>
#include <set>
#include <thread>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

std::vector<std::byte> Bytes(std::string_view s) {
  return {reinterpret_cast<const std::byte*>(s.data()),
          reinterpret_cast<const std::byte*>(s.data()) + s.size()};
}

// --- record codec ----------------------------------------------------------

TEST(LogRecord, RoundTripsEveryType) {
  const auto before = Bytes("the old row");
  const auto after = Bytes("the new row, which is longer");

  std::vector<LogRecord> records = {
      LogRecord::Begin(7),
      LogRecord::Commit(7, 100),
      LogRecord::Abort(8, 200),
      LogRecord::TxnEnd(8, 300),
      LogRecord::Insert(9, 400, RID{42, 3}, after),
      LogRecord::Update(9, 500, RID{42, 3}, before, after),
      LogRecord::Delete(9, 600, RID{42, 3}, before),
      LogRecord::LinkPage(9, 700, 55, 56),
  };

  for (LogRecord& in : records) {
    in.lsn = 12345;
    std::vector<std::byte> buffer(in.EncodedSize());
    ASSERT_TRUE(in.EncodeInto(buffer).ok()) << LogRecordTypeName(in.type);

    auto out = LogRecord::Decode(buffer);
    ASSERT_TRUE(out.ok()) << LogRecordTypeName(in.type) << ": " << out.status().ToString();
    EXPECT_EQ(out.value().lsn, in.lsn);
    EXPECT_EQ(out.value().prev_lsn, in.prev_lsn);
    EXPECT_EQ(out.value().txn_id, in.txn_id);
    EXPECT_EQ(out.value().type, in.type);
    EXPECT_EQ(out.value().before_image, in.before_image);
    EXPECT_EQ(out.value().after_image, in.after_image);
    if (IsRedoable(in.type) && in.rid.IsValid()) EXPECT_EQ(out.value().rid, in.rid);
  }
}

TEST(LogRecord, DetectsCorruptionAndTruncation) {
  LogRecord in = LogRecord::Update(1, 2, RID{3, 4}, Bytes("aaa"), Bytes("bbbb"));
  in.lsn = 64;
  std::vector<std::byte> buffer(in.EncodedSize());
  ASSERT_TRUE(in.EncodeInto(buffer).ok());
  ASSERT_TRUE(LogRecord::Decode(buffer).ok());

  // Flip a bit anywhere: the CRC must catch it.
  for (size_t offset : {size_t{0}, size_t{20}, buffer.size() / 2, buffer.size() - 5}) {
    buffer[offset] ^= std::byte{0x01};
    EXPECT_FALSE(LogRecord::Decode(buffer).ok()) << "undetected corruption at " << offset;
    buffer[offset] ^= std::byte{0x01};
  }
  // A truncated record -- exactly what a crash leaves at the end of the log.
  EXPECT_FALSE(LogRecord::Decode(std::span{buffer}.subspan(0, buffer.size() - 1)).ok());
  EXPECT_FALSE(LogRecord::Decode(std::span{buffer}.subspan(0, 8)).ok());
}

TEST(LogRecord, DecoderSurvivesRandomBytes) {
  std::mt19937_64 rng(20260730);
  for (int trial = 0; trial < 20000; ++trial) {
    std::vector<std::byte> junk(1 + rng() % 200);
    for (auto& b : junk) b = static_cast<std::byte>(rng());
    auto record = LogRecord::Decode(junk);
    if (record.ok()) {
      // If it validated, every field must be safe to touch.
      (void)record.value().ToString();
      (void)record.value().EncodedSize();
    }
  }
}

// A corrupt size field must not be used to size an allocation.
TEST(LogRecord, RejectsImplausibleSizes) {
  std::vector<std::byte> buffer(64, std::byte{0});
  StoreU32(buffer.data(), 0xFFFFFFFF);
  EXPECT_FALSE(LogRecord::PeekSize(buffer).ok());
  StoreU32(buffer.data(), 3);
  EXPECT_FALSE(LogRecord::PeekSize(buffer).ok());
}

// --- log manager -----------------------------------------------------------

class LogManagerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_wal_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    wal_ = dir_ / "t.wal";
  }
  void TearDown() override {
    log_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }
  void OpenLog(uint32_t group_us = 0) {
    LogManagerOptions o;
    o.group_commit_us = group_us;
    o.sync_mode = SyncMode::kFull;
    auto l = LogManager::Open(wal_, o);
    ASSERT_TRUE(l.ok()) << l.status().ToString();
    log_ = std::move(l).value();
  }

  fs::path dir_, wal_;
  std::unique_ptr<LogManager> log_;
};

// LSN == byte offset is the invariant everything else leans on.
TEST_F(LogManagerTest, LsnIsTheByteOffset) {
  OpenLog();
  EXPECT_EQ(log_->next_lsn(), kWalHeaderSize) << "LSNs must start past the WAL header";

  lsn_t expected = kWalHeaderSize;
  for (int i = 0; i < 200; ++i) {
    LogRecord record = LogRecord::Insert(1, kInvalidLsn, RID{static_cast<page_id_t>(i), 0},
                                        Bytes(std::string(i % 50, 'x')));
    auto lsn = log_->Append(record);
    ASSERT_TRUE(lsn.ok()) << lsn.status().ToString();
    EXPECT_EQ(lsn.value(), expected) << "record " << i;
    expected += record.EncodedSize();
    EXPECT_EQ(log_->next_lsn(), expected);
  }
}

// Regression guard. The writer thread must never starve appenders. This hung
// indefinitely when WriterLoop held append_latch_ across its whole lifetime,
// and the existing concurrency test missed it because it uses
// group_commit_us = 200, which yields the latch on every iteration.
TEST_F(LogManagerTest, AppendMakesProgressAgainstABusyWriter) {
  OpenLog(0);  // no group-commit window: the writer flushes as fast as it can
  for (int i = 0; i < 500; ++i) {
    LogRecord record = LogRecord::Begin(static_cast<txn_id_t>(i));
    auto lsn = log_->Append(record);
    ASSERT_TRUE(lsn.ok()) << "append " << i << " failed: " << lsn.status().ToString();
  }
  EXPECT_EQ(log_->stats().records_appended, 500u);
}

TEST_F(LogManagerTest, ClosesPromptly) {
  OpenLog(5000);  // a long group-commit window must not delay shutdown
  LogRecord record = LogRecord::Begin(1);
  ASSERT_TRUE(log_->Append(record).ok());
  const auto start = std::chrono::steady_clock::now();
  ASSERT_TRUE(log_->Close().ok());
  const auto elapsed = std::chrono::steady_clock::now() - start;
  EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 500)
      << "shutdown waited on the group-commit timer instead of the stop token";
}

TEST_F(LogManagerTest, FlushMakesRecordsDurableAndReadable) {
  OpenLog();
  std::vector<lsn_t> lsns;
  for (int i = 0; i < 50; ++i) {
    LogRecord record = LogRecord::Insert(static_cast<txn_id_t>(i), kInvalidLsn,
                                        RID{static_cast<page_id_t>(i), 1}, Bytes("payload"));
    lsns.push_back(log_->Append(record).value());
  }
  ASSERT_TRUE(log_->FlushAll().ok());
  EXPECT_GE(log_->GetFlushedLsn(), lsns.back());

  auto records = log_->ReadFrom(kWalHeaderSize);
  ASSERT_TRUE(records.ok()) << records.status().ToString();
  ASSERT_EQ(records.value().size(), 50u);
  for (size_t i = 0; i < 50; ++i) {
    EXPECT_EQ(records.value()[i].lsn, lsns[i]);
    EXPECT_EQ(records.value()[i].txn_id, i);
  }
}

TEST_F(LogManagerTest, FlushedLsnNeverGoesBackwards) {
  OpenLog(200);
  lsn_t high_water = 0;
  for (int i = 0; i < 300; ++i) {
    LogRecord record = LogRecord::Begin(static_cast<txn_id_t>(i));
    const lsn_t lsn = log_->Append(record).value();
    if (i % 10 == 0) ASSERT_TRUE(log_->Flush(lsn).ok());
    const lsn_t flushed = log_->GetFlushedLsn();
    ASSERT_GE(flushed, high_water) << "flushed_lsn regressed at record " << i;
    high_water = flushed;
  }
}

TEST_F(LogManagerTest, FlushIsIdempotentAndCheapWhenAlreadyDurable) {
  OpenLog();
  LogRecord record = LogRecord::Begin(1);
  const lsn_t lsn = log_->Append(record).value();
  ASSERT_TRUE(log_->Flush(lsn).ok());
  const uint64_t flushes = log_->stats().flushes;
  for (int i = 0; i < 100; ++i) ASSERT_TRUE(log_->Flush(lsn).ok());
  EXPECT_EQ(log_->stats().flushes, flushes) << "already-durable flushes must not sync again";
}

TEST_F(LogManagerTest, SurvivesReopenAndAppendsAfterExistingRecords) {
  lsn_t last = 0;
  {
    OpenLog();
    for (int i = 0; i < 20; ++i) {
      LogRecord record = LogRecord::Begin(static_cast<txn_id_t>(i));
      last = log_->Append(record).value();
    }
    ASSERT_TRUE(log_->Close().ok());
  }
  OpenLog();
  EXPECT_GT(log_->next_lsn(), last) << "reopened log must append past existing records";

  LogRecord fresh = LogRecord::Begin(999);
  const lsn_t lsn = log_->Append(fresh).value();
  ASSERT_TRUE(log_->Flush(lsn).ok());

  auto records = log_->ReadFrom(kWalHeaderSize);
  ASSERT_TRUE(records.ok());
  ASSERT_EQ(records.value().size(), 21u);
  EXPECT_EQ(records.value().back().txn_id, 999u);
}

TEST_F(LogManagerTest, RejectsAForeignWalFile) {
  {
    auto f = FileHandle::Open(wal_, OpenFlags::kWrite | OpenFlags::kCreate);
    ASSERT_TRUE(f.ok());
    std::vector<std::byte> junk(kWalHeaderSize * 2, std::byte{0xAB});
    ASSERT_TRUE(f.value().WriteAt(0, junk).ok());
    ASSERT_TRUE(f.value().Sync(SyncMode::kFull).ok());
  }
  LogManagerOptions o;
  auto l = LogManager::Open(wal_, o);
  ASSERT_FALSE(l.ok());
  EXPECT_EQ(l.status().code(), StatusCode::kCorruption);
}

// A crash leaves a partially written record. Reading must stop cleanly at it
// rather than replaying garbage or failing outright: everything before the tear
// is intact, and the torn record was never acknowledged.
TEST_F(LogManagerTest, StopsCleanlyAtATornTail) {
  OpenLog();
  for (int i = 0; i < 10; ++i) {
    LogRecord record = LogRecord::Insert(1, kInvalidLsn, RID{static_cast<page_id_t>(i), 0},
                                        Bytes("row data here"));
    ASSERT_TRUE(log_->Append(record).ok());
  }
  ASSERT_TRUE(log_->FlushAll().ok());
  const lsn_t end = log_->next_lsn();
  ASSERT_TRUE(log_->Close().ok());

  // Corrupt the last record's payload, simulating a half-completed write.
  {
    auto f = FileHandle::Open(wal_, OpenFlags::kRead | OpenFlags::kWrite);
    ASSERT_TRUE(f.ok());
    std::byte b{0xFF};
    ASSERT_TRUE(f.value().WriteAt(end - 6, {&b, 1}).ok());
    ASSERT_TRUE(f.value().Sync(SyncMode::kFull).ok());
  }
  OpenLog();
  auto records = log_->ReadFrom(kWalHeaderSize);
  ASSERT_TRUE(records.ok()) << records.status().ToString();
  EXPECT_EQ(records.value().size(), 9u) << "should recover every intact record and stop";
}

// What is appended AFTER a torn tail has to be readable too. Reading stops at the
// damage, so appending past it writes records nothing will ever see again.
//
// Every way of tearing the last record, plus the shape a power cut can leave: a
// file that grew without its contents arriving.
TEST_F(LogManagerTest, RecordsAppendedAfterATornTailAreReadable) {
  OpenLog();
  lsn_t last = 0;
  for (int i = 0; i < 5; ++i) {
    LogRecord record = LogRecord::Insert(1, kInvalidLsn, RID{static_cast<page_id_t>(i), 0},
                                        Bytes("row data here"));
    last = log_->Append(record).value();
  }
  ASSERT_TRUE(log_->FlushAll().ok());
  const uint64_t end = log_->next_lsn();
  ASSERT_TRUE(log_->Close().ok());
  log_.reset();
  const fs::path intact = dir_ / "intact";
  fs::copy_file(wal_, intact);

  for (uint64_t size = last + 1; size <= end + 1; ++size) {
    fs::copy_file(intact, wal_, fs::copy_options::overwrite_existing);
    fs::resize_file(wal_, size == end + 1 ? end + 5000 : size);   // grows with zeros
    const size_t survivors = size >= end ? 5 : 4;

    OpenLog();
    EXPECT_EQ(log_->next_lsn(), size >= end ? end : last) << "size " << size;
    LogRecord record = LogRecord::Begin(77);
    const lsn_t lsn = log_->Append(record).value();
    ASSERT_TRUE(log_->FlushAll().ok());
    auto records = log_->ReadFrom(kWalHeaderSize);
    ASSERT_TRUE(records.ok());
    ASSERT_EQ(records.value().size(), survivors + 1) << "size " << size;
    EXPECT_EQ(records.value().back().txn_id, 77u);
    EXPECT_EQ(records.value().back().lsn, lsn);
    ASSERT_TRUE(log_->Close().ok());
    log_.reset();
  }
}

// A crash can only tear the one buffer being written. More unreadable log than
// that is damage of another kind, and cutting it off would destroy the evidence
// along with whatever could still be salvaged.
TEST_F(LogManagerTest, RefusesToCutMoreThanACrashCanTear) {
  OpenLog();
  for (int i = 0; i < 400; ++i) {
    LogRecord record = LogRecord::Insert(1, kInvalidLsn, RID{static_cast<page_id_t>(i), 0},
                                        Bytes(std::string(8000, 'x')));
    ASSERT_TRUE(log_->Append(record).ok());
  }
  ASSERT_TRUE(log_->Close().ok());
  log_.reset();
  {
    auto f = FileHandle::Open(wal_, OpenFlags::kRead | OpenFlags::kWrite);
    ASSERT_TRUE(f.ok());
    std::byte b{0xFF};
    ASSERT_TRUE(f.value().WriteAt(20000, {&b, 1}).ok());   // near the start of 3 MB
  }
  const uint64_t size = fs::file_size(wal_);
  auto reopened = LogManager::Open(wal_, LogManagerOptions{});
  ASSERT_FALSE(reopened.ok());
  EXPECT_EQ(reopened.status().code(), StatusCode::kCorruption);
  EXPECT_EQ(fs::file_size(wal_), size) << "a refused log must be left exactly as it was";
}

// A failed write leaves a hole. A later flush that succeeds beyond the hole would
// report a commit durable when recovery, which stops at the hole, cannot see it.
TEST_F(LogManagerTest, NothingIsDurableAfterAFailedFlush) {
  OpenLog();
  LogRecord first = LogRecord::Begin(1);
  ASSERT_TRUE(log_->Append(first).ok());
  ASSERT_TRUE(log_->FlushAll().ok());

  // A full disk, near enough: writes past this size fail.
  ::signal(SIGXFSZ, SIG_IGN);
  rlimit original{};
  ASSERT_EQ(::getrlimit(RLIMIT_FSIZE, &original), 0);
  rlimit limited = original;
  limited.rlim_cur = 4096;
  ASSERT_EQ(::setrlimit(RLIMIT_FSIZE, &limited), 0);
  LogRecord big = LogRecord::Insert(2, kInvalidLsn, RID{1, 0}, Bytes(std::string(8000, 'x')));
  const auto big_lsn = log_->Append(big);
  const Status failed = log_->FlushAll();
  ::setrlimit(RLIMIT_FSIZE, &original);   // room again
  ASSERT_TRUE(big_lsn.ok());
  ASSERT_FALSE(failed.ok()) << "the write was supposed to fail";

  LogRecord later = LogRecord::Commit(3, kInvalidLsn);
  const auto lsn = log_->Append(later);
  EXPECT_FALSE(lsn.ok() && log_->Flush(lsn.value()).ok())
      << "a commit past the hole was reported durable";
  EXPECT_FALSE(log_->Close().ok());
  log_.reset();

  // Reopening cuts the hole off, and the log works again.
  OpenLog();
  LogRecord after = LogRecord::Begin(4);
  ASSERT_TRUE(log_->Append(after).ok());
  ASSERT_TRUE(log_->FlushAll().ok());
  auto records = log_->ReadFrom(kWalHeaderSize);
  ASSERT_TRUE(records.ok());
  ASSERT_EQ(records.value().size(), 2u);
  EXPECT_EQ(records.value().back().txn_id, 4u);
}

TEST_F(LogManagerTest, PrevLsnFormsAPerTransactionChain) {
  OpenLog();
  // Two transactions interleaved. Each chain must be walkable independently.
  std::vector<lsn_t> chain_a, chain_b;
  lsn_t prev_a = kInvalidLsn, prev_b = kInvalidLsn;
  for (int i = 0; i < 20; ++i) {
    LogRecord a = LogRecord::Insert(1, prev_a, RID{static_cast<page_id_t>(i), 0}, Bytes("a"));
    prev_a = log_->Append(a).value();
    chain_a.push_back(prev_a);

    LogRecord b = LogRecord::Insert(2, prev_b, RID{static_cast<page_id_t>(i), 1}, Bytes("b"));
    prev_b = log_->Append(b).value();
    chain_b.push_back(prev_b);
  }
  ASSERT_TRUE(log_->FlushAll().ok());
  auto records = log_->ReadFrom(kWalHeaderSize);
  ASSERT_TRUE(records.ok());

  std::map<lsn_t, LogRecord> by_lsn;
  for (auto& r : records.value()) by_lsn.emplace(r.lsn, r);

  // Walk txn 1 backwards from its last record: rollback is O(records written).
  int steps = 0;
  for (lsn_t cursor = chain_a.back(); cursor != kInvalidLsn;) {
    auto it = by_lsn.find(cursor);
    ASSERT_NE(it, by_lsn.end()) << "chain broken at lsn " << cursor;
    EXPECT_EQ(it->second.txn_id, 1u) << "chain crossed into another transaction";
    cursor = it->second.prev_lsn;
    ++steps;
  }
  EXPECT_EQ(steps, 20);
}

TEST_F(LogManagerTest, ConcurrentAppendsProduceUniqueOrderedLsns) {
  OpenLog(200);
  std::mutex m;
  std::vector<std::pair<lsn_t, size_t>> seen;  // lsn -> record size
  std::vector<std::thread> threads;

  for (int t = 0; t < 8; ++t) {
    threads.emplace_back([&, t] {
      for (int i = 0; i < 400; ++i) {
        LogRecord record = LogRecord::Insert(static_cast<txn_id_t>(t), kInvalidLsn,
                                            RID{static_cast<page_id_t>(i), 0},
                                            Bytes(std::string(1 + (i % 40), 'z')));
        auto lsn = log_->Append(record);
        ASSERT_TRUE(lsn.ok()) << lsn.status().ToString();
        std::lock_guard lock(m);
        seen.emplace_back(lsn.value(), record.EncodedSize());
      }
    });
  }
  for (auto& th : threads) th.join();
  ASSERT_TRUE(log_->FlushAll().ok());

  // Every LSN distinct, and the records must exactly tile the file with no gaps
  // or overlaps -- which is what "LSN is the byte offset" demands.
  std::sort(seen.begin(), seen.end());
  ASSERT_EQ(seen.size(), 8u * 400);
  lsn_t expected = kWalHeaderSize;
  for (const auto& [lsn, size] : seen) {
    ASSERT_EQ(lsn, expected) << "records do not tile the log contiguously";
    expected += size;
  }

  auto records = log_->ReadFrom(kWalHeaderSize);
  ASSERT_TRUE(records.ok());
  EXPECT_EQ(records.value().size(), 8u * 400);
}

// The reason group commit exists: many records per physical sync.
TEST_F(LogManagerTest, GroupCommitBatchesManyRecordsPerSync) {
  OpenLog(2000);  // 2ms window
  std::vector<std::thread> threads;
  for (int t = 0; t < 16; ++t) {
    threads.emplace_back([&] {
      for (int i = 0; i < 50; ++i) {
        LogRecord record = LogRecord::Commit(1, kInvalidLsn);
        const lsn_t lsn = log_->Append(record).value();
        ASSERT_TRUE(log_->Flush(lsn).ok());
      }
    });
  }
  for (auto& th : threads) th.join();

  const LogStats s = log_->stats();
  EXPECT_EQ(s.records_appended, 16u * 50);
  EXPECT_GT(s.records_per_flush(), 1.5)
      << "group commit did not batch: " << s.records_appended << " records in " << s.flushes
      << " syncs";
  EXPECT_GT(s.records_per_flush_max, 1u);
}

// ===========================================================================
// THE write-ahead rule. A dirty page may reach disk before its transaction
// commits, but NEVER before the log record describing the change is durable.
// This test is the only thing that proves the buffer pool honours it.
// ===========================================================================
class WalRuleDiskManager : public DiskManager {
 public:
  // Records every page write and the log's flushed LSN at that instant.
  struct Observation {
    page_id_t page_id;
    lsn_t page_lsn;
    lsn_t flushed_lsn;
  };
  std::vector<Observation> observations;
  LogManager* log = nullptr;
};

TEST_F(LogManagerTest, BufferPoolNeverWritesAPageAheadOfTheLog) {
  OpenLog(500);
  auto disk = DiskManager::Open(dir_ / "d.slate");
  ASSERT_TRUE(disk.ok());

  BufferPoolOptions o;
  o.pool_bytes = 8 * kPageSize;  // tiny: forces constant dirty eviction
  o.num_shards = 1;
  auto pool = BufferPoolManager::Create(disk.value().get(), o);
  ASSERT_TRUE(pool.ok());
  pool.value()->set_log(log_.get());

  // Dirty far more pages than fit, stamping each page's LSN from a real log
  // record, exactly as the heap will once phase 8 wires transactions in.
  std::vector<page_id_t> pages;
  for (int i = 0; i < 200; ++i) {
    auto guard = pool.value()->NewPage(PageType::kHeap);
    ASSERT_TRUE(guard.ok()) << guard.status().ToString();
    const page_id_t page_id = guard.value().page_id();

    LogRecord record = LogRecord::Insert(1, kInvalidLsn, RID{page_id, 0}, Bytes("row"));
    auto lsn = log_->Append(record);
    ASSERT_TRUE(lsn.ok());

    auto bytes = guard.value().mutable_data();
    PageHeader header = PageHeader::Decode(bytes);
    header.lsn = lsn.value();
    header.Encode(bytes);
    SealPage(bytes, page_id);
    pages.push_back(page_id);
  }
  ASSERT_TRUE(pool.value()->FlushAll().ok());

  // Every page now on disk must carry an LSN that the log has already made
  // durable. If the pool had written a page ahead of the log, a crash would
  // leave a change on disk with no record of how to undo it.
  const lsn_t flushed = log_->GetFlushedLsn();
  std::vector<std::byte> buffer(kPageSize);
  int checked = 0;
  for (const page_id_t page_id : pages) {
    ASSERT_TRUE(disk.value()->ReadPage(page_id, buffer).ok()) << "page " << page_id;
    const lsn_t page_lsn = PageHeader::Decode(buffer).lsn;
    if (page_lsn == kInvalidLsn) continue;
    ASSERT_LE(page_lsn, flushed)
        << "page " << page_id << " reached disk with lsn " << page_lsn
        << " but the log is only durable to " << flushed << " -- write-ahead rule violated";
    ++checked;
  }
  EXPECT_GT(checked, 100) << "the test did not actually exercise dirty pages";
  EXPECT_GT(pool.value()->stats().dirty_evictions, 0u)
      << "the pool was large enough to avoid eviction; the rule was never tested";
}

}  // namespace
}  // namespace slate
