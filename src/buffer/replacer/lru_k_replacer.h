// LRU-K (O'Neil, O'Neil & Weikum, SIGMOD 1993), K=2 by default.
//
// LRU asks "when was this page last touched?", which cannot distinguish a page
// touched once by a passing scan from a page touched constantly by an index
// descent. LRU-K asks "when was this page touched K times ago?" -- a page with
// fewer than K accesses has infinite backward-K-distance and is evicted first.
// That single change is what makes a scan stop destroying the working set.
//
// Correlated reference period: a burst of accesses to the same page in quick
// succession reflects one logical use, not several. Without damping, a scan
// that touches a page twice (say, header then body) would promote it to full
// K-history and defeat the policy. Accesses within `correlated_period` ticks
// of the previous one update the recency but do not push a new history entry.
//
// Eviction cost. A naive implementation scans every frame to find the largest
// backward-K-distance, which the benchmark measured at 924 ns per reference --
// 24x LRU, and far too expensive to ship.
//
// The fix follows from the algorithm rather than working around it: a frame
// with fewer than K accesses has *infinite* K-distance, so cold frames are
// always evicted before any hot frame. Keeping the evictable cold frames in an
// LRU-ordered intrusive list makes the overwhelmingly common eviction O(1),
// and the scan is only reached when every evictable frame is hot. Semantics
// are unchanged; only the victim search is.
#pragma once

#include "replacer.h"

#include <cstdint>
#include <vector>

namespace slate {

class LruKReplacer final : public Replacer {
 public:
  explicit LruKReplacer(size_t num_frames, size_t k = 2, uint64_t correlated_period = 0);

  void RecordAccess(frame_id_t frame, AccessType type = AccessType::kUnknown) override;
  void SetEvictable(frame_id_t frame, bool evictable) override;
  std::optional<frame_id_t> Evict() override;
  void Remove(frame_id_t frame) override;
  [[nodiscard]] size_t Size() const override { return size_; }
  [[nodiscard]] const char* Name() const override { return "LRU-K"; }

 private:
  static constexpr frame_id_t kNil = kInvalidFrameId;

  struct Entry {
    // Ring buffer of the last k access timestamps, oldest at `head`.
    std::vector<uint64_t> history;
    size_t head = 0;
    size_t count = 0;
    uint64_t last_access = 0;
    bool evictable = false;
    bool known = false;

    // Intrusive membership of the cold list (frames with count < k that are
    // evictable), kept in ascending last_access order.
    frame_id_t prev = kNil;
    frame_id_t next = kNil;
    bool in_cold = false;

    [[nodiscard]] uint64_t KthMostRecent() const { return history[head]; }
  };

  void ColdUnlink(frame_id_t frame);
  void ColdPushBack(frame_id_t frame);   // back == most recently accessed

  // Logical clock: deterministic, monotonic, and free. Wall time would make
  // tests non-reproducible for no benefit.
  uint64_t now_ = 0;
  size_t k_;
  uint64_t correlated_period_;
  std::vector<Entry> entries_;
  frame_id_t cold_head_ = kNil;   // oldest cold frame: the preferred victim
  frame_id_t cold_tail_ = kNil;
  size_t size_ = 0;
};

}  // namespace slate
