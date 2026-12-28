#include "fault_injection.h"

#if defined(SLATE_FAULT_INJECTION)
#include <unistd.h>
#endif

namespace slate::fault {
namespace {
Injector* g_injector = nullptr;
}

Injector* Current() noexcept { return g_injector; }
void Install(Injector* injector) noexcept { g_injector = injector; }

size_t OnWrite(size_t full_length) noexcept {
#if defined(SLATE_FAULT_INJECTION)
  Injector* injector = g_injector;
  if (injector == nullptr || injector->trigger_at == 0) return full_length;

  const uint64_t n = injector->writes_seen.fetch_add(1, std::memory_order_relaxed) + 1;
  if (n != injector->trigger_at) return full_length;

  switch (injector->kind) {
    case FaultKind::kAbortBeforeWrite:
      // _exit, never exit(): no destructors, no atexit handlers, no stdio
      // flush. Anything short of that is not a crash, it is a shutdown.
      ::_exit(97);
    case FaultKind::kTearWrite:
      return full_length / 2;  // caller writes the prefix, then we die below
    case FaultKind::kAbortAfterWrite:
    case FaultKind::kNone:
      return full_length;
  }
#endif
  return full_length;
}

}  // namespace slate::fault
