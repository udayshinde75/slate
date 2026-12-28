#include "lru_k_replacer.h"

#include "../../common/macros.h"

#include <limits>

namespace slate {

LruKReplacer::LruKReplacer(size_t num_frames, size_t k, uint64_t correlated_period)
    : k_(k), correlated_period_(correlated_period), entries_(num_frames) {
  SLATE_CHECK(k >= 1, "LRU-K requires k >= 1");
  for (Entry& e : entries_) e.history.assign(k, 0);
}

void LruKReplacer::ColdUnlink(frame_id_t frame) {
  Entry& e = entries_[frame];
  if (!e.in_cold) return;
  if (e.prev != kNil) entries_[e.prev].next = e.next; else cold_head_ = e.next;
  if (e.next != kNil) entries_[e.next].prev = e.prev; else cold_tail_ = e.prev;
  e.prev = e.next = kNil;
  e.in_cold = false;
}

void LruKReplacer::ColdPushBack(frame_id_t frame) {
  Entry& e = entries_[frame];
  if (e.in_cold) return;
  e.prev = cold_tail_;
  e.next = kNil;
  if (cold_tail_ != kNil) entries_[cold_tail_].next = frame; else cold_head_ = frame;
  cold_tail_ = frame;
  e.in_cold = true;
}

void LruKReplacer::RecordAccess(frame_id_t frame, AccessType type) {
  SLATE_CHECK(frame < entries_.size(), "frame id out of range");
  Entry& e = entries_[frame];
  const uint64_t ts = ++now_;

  if (!e.known) {
    e.known = true;
    e.head = 0;
    e.count = 0;
    e.last_access = ts;
  }

  // A scan touch never earns history: it updates recency so the page is not
  // evicted out from under the scan itself, but leaves the K-distance
  // infinite so it is reclaimed as soon as the scan moves on.
  const bool correlated = correlated_period_ > 0 && e.count > 0 &&
                          (ts - e.last_access) < correlated_period_;
  e.last_access = ts;
  if (type == AccessType::kScan || correlated) {
    if (e.evictable && e.count < k_) {
      ColdUnlink(frame);
      ColdPushBack(frame);
    }
    return;
  }

  e.history[(e.head + e.count) % k_] = ts;
  if (e.count < k_) {
    ++e.count;
  } else {
    e.head = (e.head + 1) % k_;  // overwrote the oldest; advance
  }

  // Crossing into full history promotes the frame out of the cold list.
  if (e.count >= k_) {
    ColdUnlink(frame);
  } else if (e.evictable) {
    ColdUnlink(frame);      // reposition: the cold list is ordered by
    ColdPushBack(frame);    // last_access, and this frame just moved to newest
  }
}

void LruKReplacer::SetEvictable(frame_id_t frame, bool evictable) {
  SLATE_CHECK(frame < entries_.size(), "frame id out of range");
  Entry& e = entries_[frame];
  e.known = true;
  if (e.evictable == evictable) return;
  e.evictable = evictable;
  size_ += evictable ? 1 : static_cast<size_t>(-1);
  if (evictable && e.count < k_) {
    ColdPushBack(frame);
  } else if (!evictable) {
    ColdUnlink(frame);
  }
}

std::optional<frame_id_t> LruKReplacer::Evict() {
  if (size_ == 0) return std::nullopt;

  frame_id_t victim = kInvalidFrameId;

  if (cold_head_ != kNil) {
    // Fast path, and by far the common one: a frame with fewer than k accesses
    // has infinite backward-k-distance, so it outranks every hot frame. The
    // cold list is ordered by last_access, so its head is exactly the right
    // victim -- O(1), no scan.
    victim = cold_head_;
  } else {
    // Every evictable frame is hot: fall back to picking the largest
    // backward-k-distance. Only reached when the working set genuinely fits.
    uint64_t best_distance = 0;
    uint64_t best_tiebreak = std::numeric_limits<uint64_t>::max();
    for (size_t i = 0; i < entries_.size(); ++i) {
      const Entry& e = entries_[i];
      if (!e.evictable) continue;
      const uint64_t distance = now_ - e.KthMostRecent();
      if (distance > best_distance ||
          (distance == best_distance && e.last_access < best_tiebreak)) {
        best_distance = distance;
        best_tiebreak = e.last_access;
        victim = static_cast<frame_id_t>(i);
      }
    }
  }

  SLATE_CHECK(victim != kInvalidFrameId, "size_ > 0 but no evictable frame found");
  ColdUnlink(victim);
  Entry& e = entries_[victim];
  e.evictable = false;
  e.known = false;
  e.count = 0;
  e.head = 0;
  --size_;
  return victim;
}

void LruKReplacer::Remove(frame_id_t frame) {
  SLATE_CHECK(frame < entries_.size(), "frame id out of range");
  ColdUnlink(frame);
  Entry& e = entries_[frame];
  if (e.evictable) --size_;
  e.evictable = false;
  e.known = false;
  e.count = 0;
  e.head = 0;
}

}  // namespace slate
