// CLOCK (second-chance): an LRU approximation with far cheaper hits.
//
// Every frame carries one reference bit. A hit just sets the bit -- no list
// surgery, no shared state to reposition -- which is the whole point: LRU
// mutates a global list on *every* access, and that becomes the contention
// bottleneck long before the policy's accuracy does.
//
// Eviction sweeps a hand around the ring, clearing set bits and taking the
// first clear one. It inherits LRU's sequential-flooding weakness, just more
// cheaply.
#pragma once

#include "replacer.h"

#include <vector>

namespace slate {

class ClockReplacer final : public Replacer {
 public:
  explicit ClockReplacer(size_t num_frames);

  void RecordAccess(frame_id_t frame, AccessType type = AccessType::kUnknown) override;
  void SetEvictable(frame_id_t frame, bool evictable) override;
  std::optional<frame_id_t> Evict() override;
  void Remove(frame_id_t frame) override;
  [[nodiscard]] size_t Size() const override { return size_; }
  [[nodiscard]] const char* Name() const override { return "CLOCK"; }

 private:
  struct Slot {
    bool evictable = false;
    bool referenced = false;
  };

  std::vector<Slot> slots_;
  size_t hand_ = 0;
  size_t size_ = 0;
};

}  // namespace slate
