#include <slate/status.h>

#include "macros.h"

#include <cstdio>
#include <cstdlib>
#include <string>

namespace slate {

const char* StatusCodeToString(StatusCode code) noexcept {
  switch (code) {
    case StatusCode::kOk:                   return "OK";
    case StatusCode::kSyntaxError:          return "SyntaxError";
    case StatusCode::kBindError:            return "BindError";
    case StatusCode::kTypeMismatch:         return "TypeMismatch";
    case StatusCode::kConstraintViolation:  return "ConstraintViolation";
    case StatusCode::kNotFound:             return "NotFound";
    case StatusCode::kAlreadyExists:        return "AlreadyExists";
    case StatusCode::kOutOfRange:           return "OutOfRange";
    case StatusCode::kDivideByZero:         return "DivideByZero";
    case StatusCode::kInvalidArgument:      return "InvalidArgument";
    case StatusCode::kTxnAborted:           return "TxnAborted";
    case StatusCode::kDeadlock:             return "Deadlock";
    case StatusCode::kSerializationFailure: return "SerializationFailure";
    case StatusCode::kLockTimeout:          return "LockTimeout";
    case StatusCode::kBufferPoolFull:       return "BufferPoolFull";
    case StatusCode::kOutOfMemory:          return "OutOfMemory";
    case StatusCode::kDiskFull:             return "DiskFull";
    case StatusCode::kTooManyConnections:   return "TooManyConnections";
    case StatusCode::kCorruption:           return "Corruption";
    case StatusCode::kIoError:              return "IoError";
    case StatusCode::kNotImplemented:       return "NotImplemented";
    case StatusCode::kInternalError:        return "InternalError";
  }
  return "Unknown";
}

Status::Status(StatusCode code, std::string_view message)
    : state_(code == StatusCode::kOk ? nullptr
                                     : new State{code, std::string{message}}) {}

Status::Status(const Status& other)
    : state_(other.state_ ? new State{other.state_->code, other.state_->message} : nullptr) {}

Status& Status::operator=(const Status& other) {
  if (this != &other) {
    state_.reset(other.state_ ? new State{other.state_->code, other.state_->message} : nullptr);
  }
  return *this;
}

std::string Status::ToString() const {
  if (ok()) return "OK";
  std::string out{StatusCodeToString(state_->code)};
  if (!state_->message.empty()) {
    out += ": ";
    out += state_->message;
  }
  return out;
}

Status Status::WithContext(std::string_view context) const {
  if (ok()) return Ok();
  std::string combined{context};
  combined += ": ";
  combined += state_->message;
  return Status{state_->code, combined};
}

void FailUnwrap(const Status& status) {
  std::fprintf(stderr,
               "\n*** slate: Result value read from a failed Result ***\n"
               "  status: %s\n\n",
               status.ToString().c_str());
  std::fflush(stderr);
  std::abort();
}

namespace detail {

void FailCheck(const char* condition, const char* file, int line, const char* function,
               std::string_view message) {
  std::fprintf(stderr,
               "\n*** slate fatal check failed ***\n"
               "  condition : %s\n"
               "  message   : %.*s\n"
               "  at        : %s:%d in %s\n\n",
               condition, static_cast<int>(message.size()), message.data(), file, line, function);
  std::fflush(stderr);
  std::abort();
}

}  // namespace detail
}  // namespace slate
