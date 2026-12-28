// Assertion tiers and error-propagation macros.
//
// Three tiers, deliberately distinct (docs/design/01 section 7):
//   SLATE_ASSERT           debug-only, cheap invariants
//   SLATE_DEBUG_INVARIANT  expensive structural checks, opt-in via CMake
//   SLATE_CHECK            ALWAYS ON, including release: corruption detection
//
// The third tier is the important one. A database must fail loudly on a bad
// checksum or an impossible slot offset rather than serve wrong data, so those
// checks must survive -DNDEBUG.
#pragma once

#include <slate/status.h>

#include <string_view>
#include <utility>

namespace slate::detail {

[[noreturn]] void FailCheck(const char* condition, const char* file, int line,
                            const char* function, std::string_view message);

}  // namespace slate::detail

#define SLATE_CONCAT_INNER(a, b) a##b
#define SLATE_CONCAT(a, b) SLATE_CONCAT_INNER(a, b)

#define SLATE_LIKELY(x) (__builtin_expect(!!(x), 1))
#define SLATE_UNLIKELY(x) (__builtin_expect(!!(x), 0))

// --- always on ------------------------------------------------------------
#define SLATE_CHECK(cond, msg)                                                            \
  do {                                                                                    \
    if (SLATE_UNLIKELY(!(cond))) {                                                        \
      ::slate::detail::FailCheck(#cond, __FILE__, __LINE__, static_cast<const char*>(__func__), (msg)); \
    }                                                                                     \
  } while (false)

#define SLATE_UNREACHABLE(msg) \
  ::slate::detail::FailCheck("unreachable", __FILE__, __LINE__, static_cast<const char*>(__func__), (msg))

// --- debug only -----------------------------------------------------------
#ifdef NDEBUG
#define SLATE_ASSERT(cond, msg) ((void)0)
#else
#define SLATE_ASSERT(cond, msg) SLATE_CHECK(cond, msg)
#endif

// --- expensive structural checks, opt-in ----------------------------------
#ifdef SLATE_DEBUG_INVARIANTS
#define SLATE_DEBUG_INVARIANT(cond, msg) SLATE_CHECK(cond, msg)
#define SLATE_INVARIANTS_ENABLED 1
#else
#define SLATE_DEBUG_INVARIANT(cond, msg) ((void)0)
#define SLATE_INVARIANTS_ENABLED 0
#endif

// --- error propagation ----------------------------------------------------
#define SLATE_RETURN_IF_ERROR(expr)                          \
  do {                                                       \
    if (::slate::Status _slate_s = (expr); !_slate_s.ok()) {  \
      return _slate_s;                                       \
    }                                                        \
  } while (false)

#define SLATE_ASSIGN_OR_RETURN_IMPL(tmp, lhs, rexpr) \
  auto tmp = (rexpr);                                \
  if (!tmp.ok()) return std::move(tmp).status();     \
  lhs = std::move(tmp).value()

// Usage:  SLATE_ASSIGN_OR_RETURN(auto file, FileHandle::Open(path, flags));
#define SLATE_ASSIGN_OR_RETURN(lhs, rexpr) \
  SLATE_ASSIGN_OR_RETURN_IMPL(SLATE_CONCAT(_slate_res_, __COUNTER__), lhs, rexpr)

#define SLATE_DISALLOW_COPY(Class)   \
  Class(const Class&) = delete;      \
  Class& operator=(const Class&) = delete

#define SLATE_DISALLOW_MOVE(Class) \
  Class(Class&&) = delete;         \
  Class& operator=(Class&&) = delete
