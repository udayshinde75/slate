// Where each thread notes the one frame it is reading without a pin or a latch.
//
// Pinning and latching a page are writes to memory that every other reader of it
// writes too, and for the few pages at the top of an index that costs far more
// than reading them. A mark is written by its own thread alone. Whoever wants to
// change or reuse the frame does the work instead: see Frame::readable_as.
#pragma once

#include <atomic>

namespace slate {

struct Frame;

class ReadMarks {
 public:
  using Mark = std::atomic<const Frame*>;

  // This thread's mark, or null if there are more threads than marks. A thread
  // reads one frame at a time, and waits for nothing while it does.
  static Mark* Mine() noexcept;

  // Returns once no mark names `frame`. New ones have to be ruled out first.
  static void WaitUntilUnread(const Frame* frame) noexcept;
};

}  // namespace slate
