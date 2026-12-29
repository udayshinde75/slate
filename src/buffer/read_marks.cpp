#include "read_marks.h"

#include <array>
#include <cstddef>
#include <thread>

namespace slate {
namespace {

struct alignas(128) OwnedMark {
  ReadMarks::Mark frame{nullptr};
  std::atomic<bool> taken{false};
};

constinit std::array<OwnedMark, 256> marks{};
// No mark at or past this index was ever taken, so nobody has to look there.
constinit std::atomic<size_t> marks_used{0};

// Plain pointers, so that they can still be read while the thread is ending, when
// the Owner below may already be gone.
thread_local constinit ReadMarks::Mark* my_mark = nullptr;
thread_local constinit bool asked = false;

struct Owner {
  OwnedMark* mark = nullptr;

  Owner() {
    for (size_t i = 0; i < marks.size(); ++i) {
      if (marks[i].taken.load(std::memory_order_relaxed) ||
          marks[i].taken.exchange(true, std::memory_order_acq_rel)) {
        continue;
      }
      size_t used = marks_used.load(std::memory_order_seq_cst);
      while (used < i + 1 &&
             !marks_used.compare_exchange_weak(used, i + 1, std::memory_order_seq_cst)) {
      }
      mark = &marks[i];
      my_mark = &mark->frame;
      return;
    }
  }
  ~Owner() {
    my_mark = nullptr;
    if (mark != nullptr) mark->taken.store(false, std::memory_order_release);
  }
};

}  // namespace

ReadMarks::Mark* ReadMarks::Mine() noexcept {
  if (!asked) {
    asked = true;
    thread_local Owner owner;
  }
  return my_mark;
}

void ReadMarks::WaitUntilUnread(const Frame* frame) noexcept {
  const size_t used = marks_used.load(std::memory_order_seq_cst);
  for (size_t i = 0; i < used; ++i) {
    while (marks[i].frame.load(std::memory_order_seq_cst) == frame) std::this_thread::yield();
  }
}

}  // namespace slate
