#include "stack_guard.h"

#include <pthread.h>

#include <cstdint>

namespace slate {
namespace {

struct Bounds {
  uintptr_t bottom = 0;   // the stack grows down towards this
  size_t size = 0;
};

Bounds Find() noexcept {
  Bounds bounds;
#if defined(__APPLE__)
  const pthread_t self = ::pthread_self();
  bounds.size = ::pthread_get_stacksize_np(self);
  bounds.bottom = reinterpret_cast<uintptr_t>(::pthread_get_stackaddr_np(self)) - bounds.size;
#else
  pthread_attr_t attributes;
  if (::pthread_getattr_np(::pthread_self(), &attributes) == 0) {
    void* bottom = nullptr;
    if (::pthread_attr_getstack(&attributes, &bottom, &bounds.size) == 0) {
      bounds.bottom = reinterpret_cast<uintptr_t>(bottom);
    }
    ::pthread_attr_destroy(&attributes);
  }
#endif
  return bounds;
}

const Bounds& Current() noexcept {
  thread_local const Bounds bounds = Find();
  return bounds;
}

size_t Remaining(const Bounds& bounds) noexcept {
  // Not the address of a local, which a sanitizer may have moved elsewhere.
  const auto here = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
  return here > bounds.bottom ? here - bounds.bottom : 0;
}

}  // namespace

size_t StackRemaining() noexcept { return Remaining(Current()); }

bool StackIsLow() noexcept {
  const Bounds& bounds = Current();
  return Remaining(bounds) < bounds.size / 4;
}

}  // namespace slate
