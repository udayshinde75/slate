#include "replacer.h"

#include "clock_replacer.h"
#include "lru_k_replacer.h"
#include "lru_replacer.h"

namespace slate {

const char* ReplacerPolicyName(ReplacerPolicy policy) noexcept {
  switch (policy) {
    case ReplacerPolicy::kLru:   return "LRU";
    case ReplacerPolicy::kClock: return "CLOCK";
    case ReplacerPolicy::kLruK:  return "LRU-K";
  }
  return "unknown";
}

std::unique_ptr<Replacer> MakeReplacer(ReplacerPolicy policy, const ReplacerConfig& config) {
  switch (policy) {
    case ReplacerPolicy::kLru:
      return std::make_unique<LruReplacer>(config.num_frames);
    case ReplacerPolicy::kClock:
      return std::make_unique<ClockReplacer>(config.num_frames);
    case ReplacerPolicy::kLruK:
      return std::make_unique<LruKReplacer>(config.num_frames, config.k, config.correlated_period);
  }
  return nullptr;
}

}  // namespace slate
