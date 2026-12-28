// Page replacement policy.
//
// This interface exists so the three policies can be swapped and *measured*
// against each other rather than argued about. The comparative benchmark in
// benchmarks/micro/replacer_bench.cpp is the deliverable; the interface is
// what makes it possible.
//
// Contract, identical for every implementation (enforced by the shared
// conformance suite in tests/unit/buffer/replacer_test.cpp):
//   * A frame is a candidate for eviction only while it is marked evictable.
//   * Evict() returns nullopt when nothing is evictable, never a pinned frame.
//   * RecordAccess on an unknown frame implicitly introduces it, non-evictable.
//   * Remove() forgets a frame entirely; a later RecordAccess reintroduces it.
//
// Implementations are NOT internally synchronized. The owning shard holds its
// latch across every call, which keeps the policy code free of locking and
// makes the cost of the policy itself measurable.
#pragma once

#include <slate/config.h>

#include <cstddef>
#include <memory>
#include <optional>

namespace slate {

// Why a page was touched. Lets a policy refuse to promote pages dragged in by
// a sequential scan, which is the single most destructive access pattern for a
// naive LRU.
enum class AccessType {
  kUnknown = 0,
  kLookup,   // point access: index descent, single-row fetch
  kScan,     // sequential scan: touched once, almost certainly never again
};

enum class ReplacerPolicy { kLru, kClock, kLruK };

const char* ReplacerPolicyName(ReplacerPolicy policy) noexcept;

class Replacer {
 public:
  virtual ~Replacer() = default;

  virtual void RecordAccess(frame_id_t frame, AccessType type = AccessType::kUnknown) = 0;
  virtual void SetEvictable(frame_id_t frame, bool evictable) = 0;
  virtual std::optional<frame_id_t> Evict() = 0;
  virtual void Remove(frame_id_t frame) = 0;

  // Number of frames currently eligible for eviction.
  [[nodiscard]] virtual size_t Size() const = 0;
  [[nodiscard]] virtual const char* Name() const = 0;
};

struct ReplacerConfig {
  size_t num_frames = 0;
  size_t k = 2;                       // LRU-K only
  uint64_t correlated_period = 0;     // LRU-K only; 0 disables. See lru_k_replacer.h
};

std::unique_ptr<Replacer> MakeReplacer(ReplacerPolicy policy, const ReplacerConfig& config);

}  // namespace slate
