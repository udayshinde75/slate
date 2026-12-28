#include "lru_replacer.h"

#include "../../common/macros.h"

namespace slate {

LruReplacer::LruReplacer(size_t num_frames) : nodes_(num_frames) {}

void LruReplacer::Unlink(frame_id_t frame) {
  Node& n = nodes_[frame];
  if (!n.linked) return;
  if (n.prev != kNil) nodes_[n.prev].next = n.next; else head_ = n.next;
  if (n.next != kNil) nodes_[n.next].prev = n.prev; else tail_ = n.prev;
  n.prev = n.next = kNil;
  n.linked = false;
  --size_;
}

void LruReplacer::PushFront(frame_id_t frame) {
  Node& n = nodes_[frame];
  if (n.linked) return;
  n.prev = kNil;
  n.next = head_;
  if (head_ != kNil) nodes_[head_].prev = frame;
  head_ = frame;
  if (tail_ == kNil) tail_ = frame;
  n.linked = true;
  ++size_;
}

void LruReplacer::RecordAccess(frame_id_t frame, AccessType) {
  SLATE_CHECK(frame < nodes_.size(), "frame id out of range");
  nodes_[frame].known = true;
  // Only reposition if it is currently a candidate. A pinned frame's recency
  // is established when it is unpinned, which is when it becomes evictable.
  if (nodes_[frame].linked) {
    Unlink(frame);
    PushFront(frame);
  }
}

void LruReplacer::SetEvictable(frame_id_t frame, bool evictable) {
  SLATE_CHECK(frame < nodes_.size(), "frame id out of range");
  nodes_[frame].known = true;
  if (evictable) {
    PushFront(frame);
  } else {
    Unlink(frame);
  }
}

std::optional<frame_id_t> LruReplacer::Evict() {
  if (tail_ == kNil) return std::nullopt;
  const frame_id_t victim = tail_;
  Unlink(victim);
  nodes_[victim].known = false;
  return victim;
}

void LruReplacer::Remove(frame_id_t frame) {
  SLATE_CHECK(frame < nodes_.size(), "frame id out of range");
  Unlink(frame);
  nodes_[frame].known = false;
}

}  // namespace slate
