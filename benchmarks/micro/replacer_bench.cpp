// Trace-driven comparison of the three replacement policies.
//
// Runs directly against the Replacer interface rather than a real pool: no
// disk, no latches, no noise -- just the policy's decisions on a reference
// trace. That isolates exactly the thing being compared.
//
// The three traces are chosen because they discriminate:
//   uniform   -- no locality; every policy degenerates to the same thing
//   zipfian   -- realistic OLTP skew; a good policy keeps the hot set resident
//   scan-mix  -- a hot working set with a large sequential scan cutting
//                through it. This is the workload that destroys naive LRU, and
//                the reason LRU-K exists.
#include "buffer/replacer/replacer.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <numeric>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

namespace slate {
namespace {

struct Ref {
  uint32_t page;
  AccessType type;
};

// Zipf via precomputed CDF: exact, and the setup cost is irrelevant here.
class Zipf {
 public:
  Zipf(uint32_t n, double theta, uint64_t seed) : n_(n), rng_(seed) {
    cdf_.resize(n);
    double sum = 0.0;
    for (uint32_t i = 0; i < n; ++i) sum += 1.0 / std::pow(i + 1, theta);
    double acc = 0.0;
    for (uint32_t i = 0; i < n; ++i) {
      acc += (1.0 / std::pow(i + 1, theta)) / sum;
      cdf_[i] = acc;
    }
  }
  uint32_t operator()() {
    const double u = std::uniform_real_distribution<double>(0.0, 1.0)(rng_);
    return static_cast<uint32_t>(
        std::lower_bound(cdf_.begin(), cdf_.end(), u) - cdf_.begin());
  }

 private:
  uint32_t n_;
  std::mt19937_64 rng_;
  std::vector<double> cdf_;
};

std::vector<Ref> MakeUniform(uint32_t pages, size_t length, uint64_t seed) {
  std::mt19937_64 rng(seed);
  std::vector<Ref> t;
  t.reserve(length);
  for (size_t i = 0; i < length; ++i) {
    t.push_back({static_cast<uint32_t>(rng() % pages), AccessType::kLookup});
  }
  return t;
}

std::vector<Ref> MakeZipfian(uint32_t pages, size_t length, uint64_t seed) {
  Zipf z(pages, 0.99, seed);
  std::vector<Ref> t;
  t.reserve(length);
  for (size_t i = 0; i < length; ++i) t.push_back({z(), AccessType::kLookup});
  return t;
}

// A hot OLTP working set, periodically interrupted by a full scan of a much
// larger table. The scan pages are marked kScan, which a scan-aware policy may
// use to avoid promoting them.
std::vector<Ref> MakeScanMix(uint32_t hot_pages, uint32_t scan_pages, size_t length,
                             uint64_t seed) {
  Zipf z(hot_pages, 0.99, seed);
  std::mt19937_64 rng(seed ^ 0x5DEECE66Dull);
  std::vector<Ref> t;
  t.reserve(length);
  uint32_t scan_cursor = 0;
  while (t.size() < length) {
    for (int i = 0; i < 200 && t.size() < length; ++i) {
      t.push_back({z(), AccessType::kLookup});
    }
    const uint32_t run = 300 + static_cast<uint32_t>(rng() % 200);
    for (uint32_t i = 0; i < run && t.size() < length; ++i) {
      t.push_back({hot_pages + (scan_cursor++ % scan_pages), AccessType::kScan});
    }
  }
  return t;
}

struct Outcome {
  double hit_rate;
  double ns_per_ref;
};

Outcome Simulate(ReplacerPolicy policy, size_t frames, const std::vector<Ref>& trace) {
  ReplacerConfig cfg;
  cfg.num_frames = frames;
  cfg.k = 2;
  cfg.correlated_period = 8;
  auto replacer = MakeReplacer(policy, cfg);

  std::unordered_map<uint32_t, frame_id_t> resident;
  resident.reserve(frames * 2);
  std::vector<uint32_t> frame_to_page(frames, UINT32_MAX);
  std::vector<frame_id_t> free_frames(frames);
  std::iota(free_frames.begin(), free_frames.end(), 0);

  uint64_t hits = 0;
  const auto start = std::chrono::steady_clock::now();

  for (const Ref& ref : trace) {
    auto it = resident.find(ref.page);
    if (it != resident.end()) {
      ++hits;
      replacer->RecordAccess(it->second, ref.type);
      continue;
    }
    frame_id_t fid;
    if (!free_frames.empty()) {
      fid = free_frames.back();
      free_frames.pop_back();
    } else {
      auto victim = replacer->Evict();
      if (!victim) break;
      fid = *victim;
      resident.erase(frame_to_page[fid]);
    }
    frame_to_page[fid] = ref.page;
    resident[ref.page] = fid;
    replacer->RecordAccess(fid, ref.type);
    replacer->SetEvictable(fid, true);
  }

  const auto elapsed = std::chrono::steady_clock::now() - start;
  const double ns =
      static_cast<double>(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count());
  return {static_cast<double>(hits) / static_cast<double>(trace.size()),
          ns / static_cast<double>(trace.size())};
}

void RunSuite(const char* name, const std::vector<Ref>& trace, const std::vector<size_t>& sizes,
              uint32_t distinct_pages) {
  std::printf("\n### %s  (%zu refs over %u distinct pages)\n\n", name, trace.size(),
              distinct_pages);
  std::printf("| pool (%% of working set) | LRU | CLOCK | LRU-K |\n");
  std::printf("|---|---|---|---|\n");

  for (size_t frames : sizes) {
    const double pct = 100.0 * static_cast<double>(frames) / distinct_pages;
    const Outcome lru   = Simulate(ReplacerPolicy::kLru, frames, trace);
    const Outcome clock = Simulate(ReplacerPolicy::kClock, frames, trace);
    const Outcome lruk  = Simulate(ReplacerPolicy::kLruK, frames, trace);

    const double best = std::max({lru.hit_rate, clock.hit_rate, lruk.hit_rate});
    auto cell = [&](double v) {
      return (v == best && best > 0.0) ? std::string("**") + std::to_string(v * 100).substr(0, 5) +
                                             "%**"
                                       : std::to_string(v * 100).substr(0, 5) + "%";
    };
    std::printf("| %zu (%.0f%%) | %s | %s | %s |\n", frames, pct, cell(lru.hit_rate).c_str(),
                cell(clock.hit_rate).c_str(), cell(lruk.hit_rate).c_str());
  }
}

void RunCostSuite(const std::vector<Ref>& trace, size_t frames) {
  std::printf("\n### Policy cost per reference (pool = %zu frames)\n\n", frames);
  std::printf("| policy | ns / reference |\n|---|---|\n");
  for (auto p : {ReplacerPolicy::kLru, ReplacerPolicy::kClock, ReplacerPolicy::kLruK}) {
    const Outcome o = Simulate(p, frames, trace);
    std::printf("| %-5s | %.1f |\n", ReplacerPolicyName(p), o.ns_per_ref);
  }
}

int Main() {
  constexpr size_t kLength = 2'000'000;
  constexpr uint32_t kPages = 20'000;

  std::printf("# Buffer pool replacement policy comparison\n");
  std::printf("\n_%zu references per trace, page size %u bytes._\n", kLength, kPageSize);

  const auto uniform = MakeUniform(kPages, kLength, 1);
  const auto zipfian = MakeZipfian(kPages, kLength, 2);
  const auto scanmix = MakeScanMix(/*hot=*/2'000, /*scan=*/40'000, kLength, 3);

  const std::vector<size_t> sizes = {500, 1000, 2000, 4000, 8000};
  RunSuite("Uniform random", uniform, sizes, kPages);
  RunSuite("Zipfian (theta = 0.99)", zipfian, sizes, kPages);
  RunSuite("Hot working set with interleaved sequential scan", scanmix,
           {250, 500, 1000, 2000, 4000}, 42'000);
  RunCostSuite(zipfian, 2000);
  return 0;
}

}  // namespace
}  // namespace slate

int main() { return slate::Main(); }
