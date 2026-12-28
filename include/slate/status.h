// Error model: Status and Result<T>.
//
// Design notes (docs/design/01 section 8):
//   * Anything the *user* can cause is a Status, not an exception. A syntax
//     error is a normal Tuesday.
//   * An OK Status holds a null pointer, so the happy path allocates nothing
//     and costs one predictable branch.
//   * Result<T> mirrors the shape of std::expected so that moving to C++23
//     later is a typedef rather than a refactor.
#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

namespace slate {

enum class StatusCode : uint16_t {
  kOk = 0,

  // --- user errors: expected, never exceptional -------------------------
  kSyntaxError,
  kBindError,
  kTypeMismatch,
  kConstraintViolation,
  kNotFound,
  kAlreadyExists,
  kOutOfRange,
  kDivideByZero,
  kInvalidArgument,

  // --- transactional: expected -------------------------------------------
  kTxnAborted,
  kDeadlock,
  kSerializationFailure,
  kLockTimeout,

  // --- resource: expected -------------------------------------------------
  kBufferPoolFull,
  kOutOfMemory,
  kDiskFull,
  kTooManyConnections,

  // --- fatal: the database is no longer trustworthy ----------------------
  kCorruption,
  kIoError,
  kNotImplemented,
  kInternalError,
};

const char* StatusCodeToString(StatusCode code) noexcept;

// True for codes after which the database must refuse further work rather than
// half-function. A half-working database corrupts data; a dead one does not.
constexpr bool IsFatalCode(StatusCode code) noexcept {
  return code == StatusCode::kCorruption || code == StatusCode::kIoError ||
         code == StatusCode::kInternalError;
}

class [[nodiscard]] Status {
 public:
  Status() noexcept = default;  // OK

  Status(StatusCode code, std::string_view message);

  Status(const Status& other);
  Status& operator=(const Status& other);
  Status(Status&&) noexcept = default;
  Status& operator=(Status&&) noexcept = default;
  ~Status() = default;

  static Status Ok() noexcept { return Status{}; }

  // Named constructors. These read better at call sites than passing an enum,
  // and they are what the SLATE_* macros expand into.
  static Status Corruption(std::string_view m)     { return {StatusCode::kCorruption, m}; }
  static Status IoError(std::string_view m)        { return {StatusCode::kIoError, m}; }
  static Status NotFound(std::string_view m)       { return {StatusCode::kNotFound, m}; }
  static Status AlreadyExists(std::string_view m)  { return {StatusCode::kAlreadyExists, m}; }
  static Status InvalidArgument(std::string_view m){ return {StatusCode::kInvalidArgument, m}; }
  static Status TypeMismatch(std::string_view m)   { return {StatusCode::kTypeMismatch, m}; }
  static Status OutOfRange(std::string_view m)     { return {StatusCode::kOutOfRange, m}; }
  static Status NotImplemented(std::string_view m) { return {StatusCode::kNotImplemented, m}; }
  static Status Internal(std::string_view m)       { return {StatusCode::kInternalError, m}; }
  static Status OutOfMemory(std::string_view m)    { return {StatusCode::kOutOfMemory, m}; }

  [[nodiscard]] bool ok() const noexcept { return state_ == nullptr; }
  explicit operator bool() const noexcept { return ok(); }

  [[nodiscard]] StatusCode code() const noexcept {
    return state_ ? state_->code : StatusCode::kOk;
  }
  [[nodiscard]] std::string_view message() const noexcept {
    return state_ ? std::string_view{state_->message} : std::string_view{};
  }
  [[nodiscard]] bool IsFatal() const noexcept { return state_ && IsFatalCode(state_->code); }
  [[nodiscard]] bool Is(StatusCode c) const noexcept { return code() == c; }

  // "kCorruption: bad checksum on page 42" — safe to call on OK ("OK").
  [[nodiscard]] std::string ToString() const;

  // Attach context while propagating upward, cheapest at the point that knows
  // the most:  return s.WithContext("while opening " + path);
  [[nodiscard]] Status WithContext(std::string_view context) const;

  friend bool operator==(const Status& a, const Status& b) noexcept {
    return a.code() == b.code();
  }

 private:
  struct State {
    StatusCode code;
    std::string message;
  };
  std::unique_ptr<State> state_;  // nullptr == OK
};

// ---------------------------------------------------------------------------
// Result<T>: a T or a non-OK Status.
// ---------------------------------------------------------------------------
// Reports an attempt to read the value out of a failed Result, then aborts.
[[noreturn]] void FailUnwrap(const Status& status);

template <typename T>
class [[nodiscard]] Result {
 public:
  using value_type = T;

  Result(T value) : value_(std::move(value)) {}                       // NOLINT(*explicit*)
  Result(Status status) : status_(std::move(status)) {                // NOLINT(*explicit*)
    // A Result constructed from an OK Status carries no value, which would be
    // a silent bug at every call site. Fail loudly instead.
    if (status_.ok()) {
      status_ = Status::Internal("Result<T> constructed from an OK Status");
    }
  }

  Result(const Result&) = delete;
  Result& operator=(const Result&) = delete;
  Result(Result&&) noexcept = default;
  Result& operator=(Result&&) noexcept = default;

  [[nodiscard]] bool ok() const noexcept { return value_.has_value(); }
  explicit operator bool() const noexcept { return ok(); }

  [[nodiscard]] const Status& status() const& noexcept { return status_; }
  [[nodiscard]] Status status() && noexcept { return std::move(status_); }

  // Dereferencing a failed Result is a programming error, and one that is
  // otherwise invisible: std::optional would hand back garbage and the caller
  // would proceed on it. A real test did exactly that and passed. So the check
  // is always on, in release too -- silently continuing on a value that was
  // never produced is precisely the failure mode a database cannot afford.
  T& value() & { Require(); return *value_; }
  const T& value() const& { Require(); return *value_; }
  T&& value() && { Require(); return std::move(*value_); }

  T* operator->() { Require(); return &*value_; }
  const T* operator->() const { Require(); return &*value_; }
  T& operator*() & { Require(); return *value_; }
  const T& operator*() const& { Require(); return *value_; }
  T&& operator*() && { Require(); return std::move(*value_); }

  template <typename U>
  T value_or(U&& fallback) const& {
    return ok() ? *value_ : static_cast<T>(std::forward<U>(fallback));
  }

 private:
  void Require() const {
    if (!value_.has_value()) FailUnwrap(status_);
  }

  Status status_;
  std::optional<T> value_;
};

}  // namespace slate
