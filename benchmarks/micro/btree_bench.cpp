// B+ tree: lookup latency against std::map, and the measured cost of the
// rightmost-split heuristic.
#include "index/b_plus_tree.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <map>
#include <random>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
double Ns(Clock::duration d, size_t ops) {
  return std::chrono::duration<double, std::nano>(d).count() / static_cast<double>(ops);
}

struct Fixture {
  fs::path dir;
  std::unique_ptr<DiskManager> disk;
  std::unique_ptr<BufferPoolManager> pool;
  KeySchema ks;

  Fixture() {
    dir = fs::temp_directory_path() / "slate_bench_btree";
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir);
    DiskManagerOptions d;
    d.sync_mode = SyncMode::kNone;
    disk = DiskManager::Open(dir / "b.slate", d).value();
    BufferPoolOptions o;
    o.pool_bytes = 8000 * kPageSize;  // whole index resident: isolates CPU cost
    o.num_shards = 8;
    pool = BufferPoolManager::Create(disk.get(), o).value();
    ks = KeySchema::Create({KeyColumn{0, TypeId::kBigInt}}).value();
  }
  ~Fixture() {
    pool.reset();
    disk.reset();
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
  EncodedKey Key(int64_t v) const { return EncodeKey(ks, {{Value::BigInt(v)}}).value(); }
};

void SplitPolicy(size_t n) {
  std::printf("\n### Rightmost-split heuristic, %zu ascending keys\n\n", n);
  std::printf("| split policy | leaf fill | leaf pages | height |\n|---|---|---|---|\n");
  for (const bool heuristic : {false, true}) {
    Fixture f;
    auto tree = BPlusTree::Create(f.pool.get(), f.ks).value();
    tree.set_rightmost_split_heuristic(heuristic);
    for (size_t i = 0; i < n; ++i) {
      (void)tree.Insert(f.Key(static_cast<int64_t>(i)), RID{1, 1});
    }
    std::printf("| %-18s | **%.0f%%** | %u | %u |\n",
                heuristic ? "90/10 (rightmost)" : "50/50 (midpoint)",
                tree.LeafFillFactor().value() * 100, tree.CountPages().value(),
                tree.Height().value());
  }
}

// Keeps a loop with no observable side effect from being deleted outright.
template <typename T>
inline void Consume(T&& value) {
  asm volatile("" : : "r,m"(value) : "memory");
}

void Lookups(size_t n, size_t probes) {
  Fixture f;
  auto tree = BPlusTree::Create(f.pool.get(), f.ks).value();
  std::map<int64_t, RID> reference;

  std::mt19937_64 rng(20260729);
  std::vector<int64_t> keys(n);
  for (size_t i = 0; i < n; ++i) keys[i] = static_cast<int64_t>(rng());

  const auto build_start = Clock::now();
  for (int64_t k : keys) (void)tree.Insert(f.Key(k), RID{1, 1});
  const auto build_tree = Clock::now();
  for (int64_t k : keys) reference[k] = RID{1, 1};
  const auto build_map = Clock::now();

  std::vector<int64_t> probe(probes);
  for (size_t i = 0; i < probes; ++i) probe[i] = keys[rng() % n];

  // Pre-encoded, so the tree measurement is the tree rather than the allocator
  // that EncodeKey's std::vector return value goes through.
  std::vector<EncodedKey> encoded;
  encoded.reserve(probes);
  for (int64_t k : probe) encoded.push_back(f.Key(k));

  uint64_t hits = 0;
  const auto t0 = Clock::now();
  for (const EncodedKey& k : encoded) {
    if (tree.Lookup(k).ok()) ++hits;
  }
  const auto t1 = Clock::now();
  Consume(hits);

  // Same probes, but paying for encoding inside the loop: the difference is the
  // cost of allocating a key per lookup, which a production path would avoid by
  // encoding into a reusable buffer.
  const auto t2 = Clock::now();
  for (int64_t k : probe) {
    if (tree.Lookup(f.Key(k)).ok()) ++hits;
  }
  const auto t3 = Clock::now();
  Consume(hits);

  const auto t4 = Clock::now();
  for (int64_t k : probe) {
    if (reference.find(k) != reference.end()) ++hits;
  }
  const auto t5 = Clock::now();
  Consume(hits);

  std::printf("\n### Point lookup, %zu random BIGINT keys (index fully resident)\n\n", n);
  std::printf("| path | build | lookup |\n|---|---|---|\n");
  std::printf("| slate B+ tree, pre-encoded key | %.0f ns/insert | **%.0f ns** |\n",
              Ns(build_tree - build_start, n), Ns(t1 - t0, probes));
  std::printf("| slate B+ tree, encoding per lookup | - | %.0f ns |\n", Ns(t3 - t2, probes));
  std::printf("| std::map<int64_t> | %.0f ns/insert | %.0f ns |\n",
              Ns(build_map - build_tree, n), Ns(t5 - t4, probes));
  std::printf("\n_Height %u, so each B+ tree probe is 3 page fetches: hash lookup, mutex, "
              "pin, binary search, unpin. std::map is a bare pointer chase with no paging, "
              "no encoding and no latching -- the comparison is a floor, not a rival._\n",
              tree.Height().value());
}

void RangeScan(size_t n) {
  Fixture f;
  auto tree = BPlusTree::Create(f.pool.get(), f.ks).value();
  for (size_t i = 0; i < n; ++i) (void)tree.Insert(f.Key(static_cast<int64_t>(i)), RID{1, 1});

  uint64_t seen = 0;
  const auto t0 = Clock::now();
  for (auto it = tree.Begin(); it != tree.End(); ++it) ++seen;
  const auto t1 = Clock::now();
  std::printf("\n### Full ordered scan via the leaf sibling chain\n\n");
  std::printf("| entries | ns/entry | M entries/s |\n|---|---|---|\n");
  std::printf("| %llu | %.0f | **%.2f** |\n", static_cast<unsigned long long>(seen),
              Ns(t1 - t0, seen),
              static_cast<double>(seen) / std::chrono::duration<double>(t1 - t0).count() / 1e6);
}

int Main() {
  std::printf("# B+ tree benchmarks\n");
  SplitPolicy(300000);
  Lookups(300000, 200000);
  RangeScan(300000);
  return 0;
}

}  // namespace
}  // namespace slate

int main() { return slate::Main(); }
