// How much does the tree-wide write latch cost, and where does it stop hurting?
//
// The point is not a single number. It is the SHAPE of three curves:
//
//   readers only   -- should scale, since reads take page latches only
//   writers only   -- should NOT scale, since writers are serialized today
//   mixed          -- what a real workload looks like
//
// Latch crabbing is expected to change the second curve and leave the first
// alone. Without this baseline, "crabbing made it faster" is unfalsifiable.
#include "engine/engine.h"
#include "index/b_plus_tree.h"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <random>
#include <thread>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

double Seconds(Clock::duration d) { return std::chrono::duration<double>(d).count(); }

struct Fixture {
  fs::path dir;
  std::unique_ptr<Engine> engine;
  std::unique_ptr<KeySchema> key_schema;
  std::unique_ptr<BPlusTree> tree;

  Fixture() {
    dir = fs::temp_directory_path() / "slate_bench_btcc";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);

    EngineOptions o;
    o.buffer_pool.pool_bytes = 4096 * kPageSize;   // whole tree resident
    o.buffer_pool.num_shards = 8;
    o.log.group_commit_us = 0;
    o.sync_mode = SyncMode::kNone;   // isolate latch cost from device latency
    engine = Engine::Open(dir / "b.slate", o).value();

    key_schema = std::make_unique<KeySchema>(
        KeySchema::Create({KeyColumn{0, TypeId::kBigInt, SortOrder::kAscending,
                                     NullOrder::kNullsFirst}}).value());
    tree = std::make_unique<BPlusTree>(BPlusTree::Create(engine->pool(), *key_schema).value());
  }
  ~Fixture() {
    tree.reset();
    engine.reset();
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
  EncodedKey Key(int64_t id) const {
    return EncodeKey(*key_schema, {Value::BigInt(id)}).value();
  }
};

// Rows per second, given `threads` workers each running `op` over its own slice.
template <typename Op>
double Throughput(int threads, int64_t total_ops, Op op) {
  std::vector<std::thread> workers;
  const auto start = Clock::now();
  for (int t = 0; t < threads; ++t) {
    workers.emplace_back([&, t] {
      for (int64_t i = t; i < total_ops; i += threads) op(i, t);
    });
  }
  for (auto& w : workers) w.join();
  return static_cast<double>(total_ops) / Seconds(Clock::now() - start);
}

// Single-threaded insert rate. Runs everywhere, including on one core, and
// answers the only question a uniprocessor can answer: does taking the write
// latch cost anything when nobody is competing for it?
void RunUncontendedCost() {
  std::printf("\n### Single-threaded insert cost (uncontended latch)\n\n");
  std::printf("| keys | inserts/sec | ns/insert |\n|---|---|---|\n");
  for (int64_t keys : {int64_t{50'000}, int64_t{200'000}, int64_t{500'000}}) {
    Fixture f;
    const auto start = Clock::now();
    for (int64_t i = 0; i < keys; ++i) {
      (void)f.tree->Insert(f.Key(i), RID{700, static_cast<slot_id_t>(i % 1000)});
    }
    const double seconds = Seconds(Clock::now() - start);
    std::printf("| %ld | %.0f | %.0f |\n", static_cast<long>(keys),
                static_cast<double>(keys) / seconds,
                seconds * 1e9 / static_cast<double>(keys));
  }
}

void RunInsertScaling() {
  std::printf("\n### Insert throughput vs. threads\n\n");
  std::printf("| threads | inserts/sec | speedup vs 1 thread |\n|---|---|---|\n");
  constexpr int64_t kOps = 200'000;
  double baseline = 0.0;

  for (int threads : {1, 2, 4, 8}) {
    Fixture f;
    const double rate = Throughput(threads, kOps, [&](int64_t i, int) {
      (void)f.tree->Insert(f.Key(i), RID{700, static_cast<slot_id_t>(i % 1000)});
    });
    if (threads == 1) baseline = rate;
    std::printf("| %d | %.0f | %.2fx |\n", threads, rate, rate / baseline);
  }
}

void RunLookupScaling() {
  std::printf("\n### Lookup throughput vs. threads (reads take page latches only)\n\n");
  std::printf("| threads | lookups/sec | speedup vs 1 thread |\n|---|---|---|\n");
  constexpr int64_t kKeys = 200'000;
  constexpr int64_t kOps = 400'000;
  double baseline = 0.0;

  for (int threads : {1, 2, 4, 8}) {
    Fixture f;
    for (int64_t i = 0; i < kKeys; ++i) {
      (void)f.tree->Insert(f.Key(i), RID{700, static_cast<slot_id_t>(i % 1000)});
    }
    const double rate = Throughput(threads, kOps, [&](int64_t i, int t) {
      thread_local std::mt19937_64 rng(static_cast<uint64_t>(t) + 1);
      (void)i;
      (void)f.tree->Lookup(f.Key(static_cast<int64_t>(rng() % kKeys)));
    });
    if (threads == 1) baseline = rate;
    std::printf("| %d | %.0f | %.2fx |\n", threads, rate, rate / baseline);
  }
}

void RunMixed() {
  // A realistic index workload is read-dominated. If writers serialize but
  // readers do not, a 90/10 mix should still scale reasonably -- and that is
  // the number that says whether the coarse lock is tolerable in practice.
  std::printf("\n### Mixed 90%% lookup / 10%% insert\n\n");
  std::printf("| threads | ops/sec | speedup vs 1 thread |\n|---|---|---|\n");
  constexpr int64_t kKeys = 100'000;
  constexpr int64_t kOps = 200'000;
  double baseline = 0.0;

  for (int threads : {1, 2, 4, 8}) {
    Fixture f;
    for (int64_t i = 0; i < kKeys; ++i) {
      (void)f.tree->Insert(f.Key(i), RID{700, static_cast<slot_id_t>(i % 1000)});
    }
    std::atomic<int64_t> next_key{kKeys};
    const double rate = Throughput(threads, kOps, [&](int64_t i, int t) {
      thread_local std::mt19937_64 rng(static_cast<uint64_t>(t) + 1);
      if ((i % 10) == 0) {
        const int64_t k = next_key.fetch_add(1);
        (void)f.tree->Insert(f.Key(k), RID{700, static_cast<slot_id_t>(k % 1000)});
      } else {
        (void)f.tree->Lookup(f.Key(static_cast<int64_t>(rng() % kKeys)));
      }
    });
    if (threads == 1) baseline = rate;
    std::printf("| %d | %.0f | %.2fx |\n", threads, rate, rate / baseline);
  }
}

int Main() {
  const unsigned cores = std::thread::hardware_concurrency();

  std::printf("# B+ tree concurrency baseline\n");
  std::printf("\n_Tree-wide write latch (step one of three). Whole tree resident, "
              "SyncMode::kNone, so these measure latch and CPU cost, not I/O._\n");
  std::printf("\n_Machine: %u hardware thread(s)._\n", cores);

  if (cores < 2) {
    // Refuse to produce numbers that look like a scaling result and are not.
    //
    // On one core every "speedup" column measures context-switch overhead, and
    // a serialized writer is indistinguishable from a parallel one because
    // nothing was ever going to run in parallel. Printing the table anyway
    // would hand a future reader a baseline that cannot detect the very thing
    // latch crabbing is supposed to change.
    std::printf(
        "\n**Refusing to run: this machine has %u hardware thread(s).**\n\n"
        "Every measurement below would be context-switch overhead rather than\n"
        "parallelism, and a serialized writer would be indistinguishable from a\n"
        "concurrent one. Run on a machine with at least 4 cores before treating\n"
        "any of this as a baseline for latch crabbing.\n",
        cores);
    // One thing IS measurable on a single core: what the latch costs when it is
    // never contended. That is a real regression risk -- an uncontended mutex
    // should be a few nanoseconds, and if it is not, the fault is in how it is
    // taken rather than in concurrency.
    RunUncontendedCost();
    return 0;
  }
  RunInsertScaling();
  RunLookupScaling();
  RunMixed();
  return 0;
}

}  // namespace
}  // namespace slate

int main() { return slate::Main(); }
