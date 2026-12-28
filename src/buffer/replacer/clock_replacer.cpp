#include "clock_replacer.h"

#include "../../common/macros.h"

namespace slate {

ClockReplacer::ClockReplacer(size_t num_frames) : slots_(num_frames) {}

void ClockReplacer::RecordAccess(frame_id_t frame, AccessType type) {
  SLATE_CHECK(frame < slots_.size(), "frame id out of range");
  // A page dragged in by a sequential scan is touched once and then never
  // again. Refusing to set its reference bit means the hand reclaims it on the
  // next pass instead of giving it a second chance it does not deserve.
  if (type == AccessType::kScan) return;
  slots_[frame].referenced = true;
}

void ClockReplacer::SetEvictable(frame_id_t frame, bool evictable) {
  SLATE_CHECK(frame < slots_.size(), "frame id out of range");
  Slot& s = slots_[frame];
  if (s.evictable == evictable) return;
  s.evictable = evictable;
  size_ += evictable ? 1 : static_cast<size_t>(-1);
}

std::optional<frame_id_t> ClockReplacer::Evict() {
  if (size_ == 0) return std::nullopt;

  // At most two full sweeps: the first clears reference bits, the second is
  // guaranteed to find a clear one because size_ > 0.
  const size_t limit = slots_.size() * 2;
  for (size_t step = 0; step < limit; ++step) {
    const size_t idx = hand_;
    hand_ = (hand_ + 1) % slots_.size();

    Slot& s = slots_[idx];
    if (!s.evictable) continue;
    if (s.referenced) {
      s.referenced = false;  // second chance
      continue;
    }
    s.evictable = false;
    --size_;
    return static_cast<frame_id_t>(idx);
  }
  SLATE_UNREACHABLE("CLOCK swept twice with evictable frames present");
}

void ClockReplacer::Remove(frame_id_t frame) {
  SLATE_CHECK(frame < slots_.size(), "frame id out of range");
  Slot& s = slots_[frame];
  if (s.evictable) --size_;
  s = Slot{};
}

}  // namespace slate
