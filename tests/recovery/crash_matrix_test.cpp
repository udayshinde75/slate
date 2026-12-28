// Crash matrix: kill the process at N distinct points during a workload and
// require that what survives is always coherent.
//
// ===========================================================================
// WHY A REAL PROCESS, NOT A MOCK
//
// A mocked "crash" unwinds the stack, runs destructors, and flushes buffers --
// none of which a real crash does. SIGKILL to a forked child is the genuine
// article: no destructors, no atexit, no final flush, whatever the kernel had
// not yet written is simply gone.
//
// The design doc's rule for this phase is "build the harness first, then the
// recovery code", and this is that harness. Until ARIES lands (phase 7b) the
// assertions are STRUCTURAL rather than transactional:
//
//   * the database opens, or fails with a clean kCorruption -- never hangs,
//     never crashes, never silently returns wrong data
//   * every page below the high-water mark verifies its checksum and identity
//   * the free list is traversable and acyclic
//   * the catalog loads and every table still has a schema
//
// Once redo/undo exist, the transactional assertions (every committed txn is
// present, no uncommitted txn is even partially present) drop straight in here.
// ===========================================================================
#include <gtest/gtest.h>

#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include "catalog/catalog.h"
#include "recovery/log_manager.h"
#include "storage/disk/fault_injection.h"

#include <atomic>
#include <chrono>
#include <csignal>
#include <filesystem>
#include <string>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

// Shared with the child so the parent knows when to pull the trigger.
struct SharedProgress {
  std::atomic<uint64_t> operations{0};
  std::atomic<bool> ready{false};
};

SharedProgress* MapShared() {
  void* mem = ::mmap(nullptr, sizeof(SharedProgress), PROT_READ | PROT_WRITE,
                     MAP_SHARED | MAP_ANONYMOUS, -1, 0);
  if (mem == MAP_FAILED) return nullptr;
  return new (mem) SharedProgress();
}

class CrashMatrixTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_crash_" + std::to_string(::getpid()) + "_" +
            std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    db_ = dir_ / "c.slate";
    wal_ = dir_ / "c.slate.wal";
  }
  void TearDown() override {
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  // Runs the workload in a child and SIGKILLs it once it reports `kill_after`
  // completed operations. Returns true if the child was actually killed.
  bool RunAndKill(uint64_t kill_after) {
    SharedProgress* progress = MapShared();
    if (progress == nullptr) return false;

    const pid_t pid = ::fork();
    if (pid == 0) {
      Workload(progress);
      ::_exit(0);
    }

    // Wait for the child to reach the trigger, then kill without warning.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    bool killed = false;
    while (std::chrono::steady_clock::now() < deadline) {
      if (progress->operations.load(std::memory_order_acquire) >= kill_after) {
        ::kill(pid, SIGKILL);
        killed = true;
        break;
      }
      int status = 0;
      if (::waitpid(pid, &status, WNOHANG) == pid) break;  // finished before the trigger
      std::this_thread::sleep_for(std::chrono::microseconds(200));
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    ::munmap(progress, sizeof(SharedProgress));
    return killed;
  }

  // The child. Deliberately never closes anything cleanly.
  static void Workload(SharedProgress* progress) {
    DiskManagerOptions dopts;
    dopts.sync_mode = SyncMode::kFull;
    auto disk = DiskManager::Open(TestPath(), dopts);
    if (!disk.ok()) ::_exit(20);

    BufferPoolOptions bopts;
    bopts.pool_bytes = 16 * kPageSize;  // small: forces real eviction traffic
    bopts.num_shards = 2;
    auto pool = BufferPoolManager::Create(disk.value().get(), bopts);
    if (!pool.ok()) ::_exit(21);

    auto catalog = Catalog::Open(pool.value().get(), disk.value().get());
    if (!catalog.ok()) ::_exit(22);

    auto schema = Schema::Create({Column::Fixed("id", TypeId::kInteger),
                                  Column::Varchar("payload", 0)});
    if (!schema.ok()) ::_exit(23);

    auto table = catalog.value()->CreateTable("crash_target", schema.value());
    if (!table.ok()) ::_exit(24);

    for (int i = 0; i < 4000; ++i) {
      const std::string payload(20 + (i % 300), static_cast<char>('a' + i % 26));
      const std::vector<Value> values = {Value::Integer(i), Value::Varchar(payload)};
      auto tuple = Tuple::Build(table.value()->schema, values);
      if (!tuple.ok()) ::_exit(25);
      if (!table.value()->heap->InsertTuple(tuple.value()).ok()) ::_exit(26);

      // Checkpoint periodically so some state is genuinely durable and the
      // crash can land on either side of a header write.
      if (i % 500 == 499) {
        (void)pool.value()->FlushAll();
        (void)disk.value()->Checkpoint();
      }
      progress->operations.fetch_add(1, std::memory_order_release);
    }
    // Never reached when killed; deliberately no Close() even when it is.
  }

  static const char* TestPath() { return path_for_child_.c_str(); }
  static std::string path_for_child_;

  // Everything the reopened database must satisfy, whatever the crash timing.
  void AssertCoherentAfterCrash(uint64_t kill_after) {
    // The database MUST open. This is not leniency about corruption: the dual
    // header design guarantees it. Writes alternate slots, so a crash can only
    // ever damage the older one, and the newer remains valid. Accepting a clean
    // kCorruption here instead would be an escape hatch wide enough to hide the
    // very failure this test exists to detect.
    auto disk = DiskManager::Open(db_);
    ASSERT_TRUE(disk.ok()) << "kill_after=" << kill_after
                           << ": database failed to open after a crash, but the dual header "
                           << "is supposed to make that impossible: " << disk.status().ToString();

    // Every page the header claims exists must verify.
    std::vector<std::byte> page(kPageSize);
    const page_id_t count = disk.value()->page_count();
    for (page_id_t p = 0; p < count; ++p) {
      const Status s = disk.value()->ReadPage(p, page);
      ASSERT_TRUE(s.ok()) << "kill_after=" << kill_after << ": page " << p << " of " << count
                          << " unreadable after crash: " << s.ToString();
    }

    // The free list must be finite and well-formed.
    auto free_count = disk.value()->CountFreeList();
    ASSERT_TRUE(free_count.ok()) << "kill_after=" << kill_after << ": free list is corrupt: "
                                 << free_count.status().ToString();

    // The catalog must load, and every table it names must have a schema.
    BufferPoolOptions bopts;
    bopts.pool_bytes = 32 * kPageSize;
    auto pool = BufferPoolManager::Create(disk.value().get(), bopts);
    ASSERT_TRUE(pool.ok());

    auto catalog = Catalog::Open(pool.value().get(), disk.value().get());
    if (!catalog.ok()) {
      ASSERT_EQ(catalog.status().code(), StatusCode::kCorruption)
          << "kill_after=" << kill_after << ": " << catalog.status().ToString();
      return;
    }
    for (const std::string& name : catalog.value()->TableNames()) {
      TableInfo* info = catalog.value()->GetTable(name);
      ASSERT_NE(info, nullptr) << "kill_after=" << kill_after << ": table '" << name
                               << "' is named but missing";
      ASSERT_GT(info->schema.column_count(), 0u)
          << "kill_after=" << kill_after << ": table '" << name << "' lost its schema";
    }

    // If the target table survived, every row it still holds must decode.
    TableInfo* target = catalog.value()->GetTable("crash_target");
    if (target != nullptr) {
      uint64_t rows = 0;
      for (auto it = target->heap->Begin(); it != target->heap->End(); ++it) {
        ASSERT_TRUE(it.status().ok())
            << "kill_after=" << kill_after << ": scan failed: " << it.status().ToString();
        auto id = it.tuple().GetValue(target->schema, 0);
        auto payload = it.tuple().GetValue(target->schema, 1);
        ASSERT_TRUE(id.ok() && payload.ok())
            << "kill_after=" << kill_after << ": row " << rows << " does not decode";
        ++rows;
      }
    }
  }

  fs::path dir_, db_, wal_;
};

std::string CrashMatrixTest::path_for_child_;

// Sweeps the crash point across the workload. Each iteration is an independent
// database, killed at a different moment, then reopened and audited.
TEST_F(CrashMatrixTest, StorageStaysCoherentAcrossTheCrashSweep) {
  // Points chosen to straddle checkpoints (every 500 ops), page fills and
  // buffer-pool evictions rather than clustering in one regime.
  const std::vector<uint64_t> kill_points = {
      1, 5, 17, 40, 99, 150, 250, 375, 499, 500, 501, 620, 750,
      999, 1000, 1001, 1200, 1499, 1500, 1750, 2000, 2500, 3000, 3500,
  };

  int killed = 0;
  for (const uint64_t point : kill_points) {
    std::error_code ec;
    fs::remove_all(dir_, ec);
    fs::create_directories(dir_);
    path_for_child_ = db_.string();

    if (RunAndKill(point)) ++killed;
    ASSERT_NO_FATAL_FAILURE(AssertCoherentAfterCrash(point));
  }
  EXPECT_GT(killed, 15) << "the sweep did not actually kill the child often enough to be a test";
}

// Repeatedly crashing the same database must not degrade it: recovery has to be
// idempotent long before ARIES exists, because reopening already rewrites the
// header.
TEST_F(CrashMatrixTest, RepeatedCrashesOnTheSameDatabaseStayCoherent) {
  path_for_child_ = db_.string();
  for (int round = 0; round < 8; ++round) {
    RunAndKill(30 + round * 40);
    ASSERT_NO_FATAL_FAILURE(AssertCoherentAfterCrash(round))
        << "database degraded after " << round + 1 << " crashes";
  }
}

// ===========================================================================
// Enumerated write faults.
//
// The SIGKILL sweep above kills between operations and, as a mutation test
// showed, is effectively blind to faults inside a single short write window.
// This kills at physical write N for every N, which reaches every window --
// including the one-write-wide ones, which is exactly where the dual-header
// guarantee lives.
// ===========================================================================
class WriteFaultMatrixTest : public CrashMatrixTest {
 protected:
  // A release build compiles the injector out, so no write can be made to fail.
  // Skipping says so; running would report the missing faults as a failure.
  void SetUp() override {
#ifndef SLATE_FAULT_INJECTION
    GTEST_SKIP() << "needs a build with SLATE_FAULT_INJECTION=ON";
#endif
    CrashMatrixTest::SetUp();
  }

  // Runs the workload in a child that dies at physical write `n`.
  // Returns true if the child actually faulted (exit code 97 or 98).
  // Creates and cleanly closes the database, so every injected fault lands on
  // an ALREADY VALID database. Faulting during creation is a different (and
  // uninteresting) case: a database that was never written cannot be expected
  // to open, and asserting otherwise tests nothing.
  void PrepareDatabase() {
    auto disk = DiskManager::Open(db_);
    ASSERT_TRUE(disk.ok()) << disk.status().ToString();
    BufferPoolOptions bopts;
    bopts.pool_bytes = 8 * kPageSize;
    auto pool = BufferPoolManager::Create(disk.value().get(), bopts);
    ASSERT_TRUE(pool.ok());
    auto catalog = Catalog::Open(pool.value().get(), disk.value().get());
    ASSERT_TRUE(catalog.ok()) << catalog.status().ToString();
    auto schema = Schema::Create({Column::Fixed("id", TypeId::kInteger),
                                  Column::Varchar("payload", 0)});
    ASSERT_TRUE(catalog.value()->CreateTable("t", schema.value()).ok());
    ASSERT_TRUE(catalog.value()->Checkpoint().ok());
    ASSERT_TRUE(pool.value()->FlushAll().ok());
    ASSERT_TRUE(disk.value()->Close().ok());
  }

  bool RunUntilWrite(uint64_t n, fault::FaultKind kind) {
    const pid_t pid = ::fork();
    if (pid == 0) {
      fault::Injector injector;
      injector.trigger_at = n;
      injector.kind = kind;
      fault::Install(&injector);
      SmallWorkload();
      ::_exit(0);   // completed without reaching write n
    }
    int status = 0;
    ::waitpid(pid, &status, 0);
    if (!WIFEXITED(status)) return false;
    const int code = WEXITSTATUS(status);
    return code == 97 || code == 98;
  }

  // Deliberately small: enough to create a table, fill pages, and checkpoint
  // more than once, without so many writes that the sweep takes minutes.
  // Opens the pre-created database and writes into it. The injector is already
  // installed, so faults land on established state.
  static void SmallWorkload() {
    auto disk = DiskManager::Open(TestPath());
    if (!disk.ok()) ::_exit(20);
    BufferPoolOptions bopts;
    bopts.pool_bytes = 8 * kPageSize;
    bopts.num_shards = 1;
    auto pool = BufferPoolManager::Create(disk.value().get(), bopts);
    if (!pool.ok()) ::_exit(21);
    auto catalog = Catalog::Open(pool.value().get(), disk.value().get());
    if (!catalog.ok()) ::_exit(22);
    TableInfo* table_info = catalog.value()->GetTable("t");
    if (table_info == nullptr) ::_exit(24);
    struct Holder { TableInfo* p; TableInfo* operator->() const { return p; } };
    const Holder table{table_info};
    for (int i = 0; i < 400; ++i) {
      const std::string payload(40, static_cast<char>('a' + i % 26));
      const std::vector<Value> values = {Value::Integer(i), Value::Varchar(payload)};
      auto tuple = Tuple::Build(table->schema, values);
      if (!tuple.ok()) ::_exit(25);
      if (!table->heap->InsertTuple(tuple.value()).ok()) ::_exit(26);
      if (i % 80 == 79) {
        (void)pool.value()->FlushAll();
        (void)disk.value()->Checkpoint();
      }
    }
  }
};

TEST_F(WriteFaultMatrixTest, CoherentWhenKilledAtEveryPhysicalWrite) {
  int faulted = 0;
  for (uint64_t n = 1; n <= 120; ++n) {
    std::error_code ec;
    fs::remove_all(dir_, ec);
    fs::create_directories(dir_);
    path_for_child_ = db_.string();
    ASSERT_NO_FATAL_FAILURE(PrepareDatabase());

    if (RunUntilWrite(n, fault::FaultKind::kAbortBeforeWrite)) ++faulted;
    ASSERT_NO_FATAL_FAILURE(AssertCoherentAfterCrash(n)) << "abort before write " << n;
  }
  // The workload performs roughly 18 physical writes: the buffer pool absorbs
  // most inserts and only reaches the device on eviction and checkpoint. The
  // sweep therefore saturates well before 120, and every reachable write point
  // is covered. The floor guards against the injector silently doing nothing.
  EXPECT_GE(faulted, 10) << "only " << faulted
                         << " write points faulted; the injector may not be firing";
}

// A torn write leaves half a page on disk.
//
// THIS TEST DOCUMENTS THE GAP THAT PHASE 7B CLOSES. Without redo, a half-written
// data page stays half-written: the storage layer's job is to DETECT that (which
// the checksum does, reliably), and recovery's job is to REPAIR it by replaying
// the log. Asserting every page is readable would therefore be asserting that
// ARIES already exists.
//
// What is required today, and is genuinely load-bearing:
//   * the database still opens -- the dual header survives a torn write
//   * damage is always DETECTED, never silently served as valid data
//   * the failure is a clean kCorruption, not a crash, hang or wrong answer
//
// When redo lands, tighten this to full page readability. The test failing at
// that point will mean redo is not doing its job.
TEST_F(WriteFaultMatrixTest, TornWritesAreAlwaysDetectedNeverSilent) {
  int faulted = 0;
  int torn_pages_detected = 0;

  for (uint64_t n = 1; n <= 60; ++n) {
    std::error_code ec;
    fs::remove_all(dir_, ec);
    fs::create_directories(dir_);
    path_for_child_ = db_.string();
    ASSERT_NO_FATAL_FAILURE(PrepareDatabase());

    if (RunUntilWrite(n, fault::FaultKind::kTearWrite)) ++faulted;

    // The dual header must survive regardless: that guarantee does not depend
    // on recovery.
    auto disk = DiskManager::Open(db_);
    ASSERT_TRUE(disk.ok()) << "torn write " << n
                           << ": database would not open: " << disk.status().ToString();

    std::vector<std::byte> page(kPageSize);
    const page_id_t count = disk.value()->page_count();
    for (page_id_t p = 0; p < count; ++p) {
      const Status s = disk.value()->ReadPage(p, page);
      if (s.ok()) continue;
      // Anything unreadable must be reported as corruption -- loudly, and with
      // the page named. Silent bad data is the failure mode that matters.
      ASSERT_EQ(s.code(), StatusCode::kCorruption)
          << "torn write " << n << ": page " << p << " failed with " << s.ToString();
      ++torn_pages_detected;
    }
  }
  EXPECT_GE(faulted, 10) << "only " << faulted << " writes were torn";
  EXPECT_GT(torn_pages_detected, 0)
      << "no torn page was ever detected; the tear injector may not be working";
}

}  // namespace
}  // namespace slate
