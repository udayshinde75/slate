// End-to-end insert and scan throughput through the real stack:
// TableHeap -> SlottedPage -> BufferPool -> DiskManager -> file.
#include "storage/table/table_heap.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <random>
#include <string>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

double Seconds(Clock::duration d) {
  return std::chrono::duration<double>(d).count();
}

struct Fixture {
  fs::path dir;
  std::unique_ptr<DiskManager> disk;
  std::unique_ptr<BufferPoolManager> pool;
  std::unique_ptr<Schema> schema;

  explicit Fixture(size_t pool_pages) {
    dir = fs::temp_directory_path() / "slate_bench_heap";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);

    DiskManagerOptions dopts;
    dopts.sync_mode = SyncMode::kNone;  // isolate CPU/cache cost from fsync latency
    disk = DiskManager::Open(dir / "bench.slate", dopts).value();

    BufferPoolOptions bopts;
    bopts.pool_bytes = pool_pages * kPageSize;
    bopts.num_shards = 8;
    pool = BufferPoolManager::Create(disk.get(), bopts).value();

    schema = std::make_unique<Schema>(
        Schema::Create({Column::Fixed("id", TypeId::kBigInt),
                        Column::Fixed("score", TypeId::kInteger),
                        Column::Varchar("name", 0)})
            .value());
  }
  ~Fixture() {
    pool.reset();
    disk.reset();
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};

void Run(const char* label, size_t rows, size_t pool_pages) {
  Fixture f(pool_pages);
  auto heap = TableHeap::Create(f.pool.get()).value();

  std::mt19937_64 rng(20260729);
  const std::string alphabet = "abcdefghijklmnopqrstuvwxyz";

  // --- insert -------------------------------------------------------------
  size_t bytes = 0;
  const auto t0 = Clock::now();
  for (size_t i = 0; i < rows; ++i) {
    const size_t len = 8 + (rng() % 48);
    std::string name;
    name.reserve(len);
    for (size_t c = 0; c < len; ++c) name += alphabet[rng() % alphabet.size()];

    const std::vector<Value> values = {Value::BigInt(static_cast<int64_t>(i)),
                                       Value::Integer(static_cast<int32_t>(rng() % 1000)),
                                       Value::Varchar(name)};
    auto tuple = Tuple::Build(*f.schema, values).value();
    bytes += tuple.size();
    if (!heap.InsertTuple(tuple).ok()) {
      std::printf("insert failed at row %zu\n", i);
      return;
    }
  }
  const auto t1 = Clock::now();
  (void)f.pool->FlushAll();
  const auto t2 = Clock::now();

  // --- scan ---------------------------------------------------------------
  uint64_t scanned = 0;
  int64_t checksum = 0;
  const auto t3 = Clock::now();
  for (auto it = heap.Begin(); it != heap.End(); ++it) {
    ++scanned;
    checksum += it.tuple().GetValue(*f.schema, 0).value().AsBigInt();
  }
  const auto t4 = Clock::now();

  const double insert_s = Seconds(t1 - t0);
  const double flush_s = Seconds(t2 - t1);
  const double scan_s = Seconds(t4 - t3);
  const auto pages = heap.CountPages().value();
  const auto stats = f.pool->stats();

  std::printf("\n### %s\n\n", label);
  std::printf("| metric | value |\n|---|---|\n");
  std::printf("| rows | %zu |\n", rows);
  std::printf("| pages | %u (%.1f MiB) |\n", pages,
              static_cast<double>(pages) * kPageSize / (1024.0 * 1024.0));
  std::printf("| buffer pool | %zu pages (%.0f%% of table) |\n", pool_pages,
              100.0 * static_cast<double>(pool_pages) / pages);
  std::printf("| mean row size | %.0f bytes |\n", static_cast<double>(bytes) / rows);
  std::printf("| insert | **%.2f M rows/s** (%.0f MiB/s) |\n",
              rows / insert_s / 1e6,
              static_cast<double>(bytes) / insert_s / (1024 * 1024));
  std::printf("| flush | %.2f s |\n", flush_s);
  std::printf("| scan | **%.2f M rows/s** (%.0f MiB/s) |\n",
              scanned / scan_s / 1e6,
              static_cast<double>(bytes) / scan_s / (1024 * 1024));
  std::printf("| pool hit rate during scan | %.1f%% |\n", stats.hit_rate() * 100);
  std::printf("| pages read from disk | %llu |\n",
              static_cast<unsigned long long>(stats.pages_read));
  if (scanned != rows) std::printf("| **MISMATCH** | scanned %llu of %zu |\n",
                                   static_cast<unsigned long long>(scanned), rows);
  (void)checksum;
}

int Main() {
  std::printf("# Table heap throughput\n");
  std::printf("\n_Full stack: TableHeap -> SlottedPage -> BufferPool -> DiskManager -> file._\n");
  std::printf("_SyncMode::kNone so the numbers reflect CPU and cache cost, not fsync latency._\n");

  // Pool larger than the table: measures the in-memory path.
  Run("2M rows, table fits in the buffer pool", 2'000'000, 24'000);
  // Pool much smaller: every scan page must come from disk.
  Run("2M rows, buffer pool 10x smaller than the table", 2'000'000, 1'500);
  return 0;
}

}  // namespace
}  // namespace slate

int main() { return slate::Main(); }
