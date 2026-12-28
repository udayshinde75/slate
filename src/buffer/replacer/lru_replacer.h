// Textbook LRU: evict the least recently used evictable frame.
//
// Intrusive doubly-linked list over a flat array indexed by frame id, so every
// operation is O(1) with no allocation after construction. This is the
// baseline the other two policies are measured against.
//
// Its well-known failure is sequential flooding: one full-table scan touches
// every page exactly once and, because each touch moves a page to the front,
// evicts the entire working set on the way through. LruKReplacer exists
// specifically to fix that.
#pragma once

#include "replacer.h"

#include <vector>

namespace slate {

class LruReplacer final : public Replacer {
 public:
  explicit LruReplacer(size_t num_frames);

  void RecordAccess(frame_id_t frame, AccessType type = AccessType::kUnknown) override;
  void SetEvictable(frame_id_t frame, bool evictable) override;
  std::optional<frame_id_t> Evict() override;
  void Remove(frame_id_t frame) override;
  [[nodiscard]] size_t Size() const override { return size_; }
  [[nodiscard]] const char* Name() const override { return "LRU"; }

 private:
  static constexpr frame_id_t kNil = kInvalidFrameId;

  struct Node {
    frame_id_t prev = kNil;
    frame_id_t next = kNil;
    bool linked = false;     // present in the evictable list
    bool known = false;      // seen at least once
  };

  void Unlink(frame_id_t frame);
  void PushFront(frame_id_t frame);

  std::vector<Node> nodes_;
  frame_id_t head_ = kNil;  // most recently used
  frame_id_t tail_ = kNil;  // least recently used: the eviction victim
  size_t size_ = 0;
};

}  // namespace slate
