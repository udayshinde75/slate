// The entire surface the buffer pool needs from the (phase 6) log manager.
//
// Interface segregation with teeth: the buffer pool must never write a dirty
// page whose changes are not yet on stable storage in the log -- that is the
// write-ahead rule, and it is the one line connecting caching to durability.
// It needs exactly two methods to honour it, so it depends on exactly two.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

namespace slate {

class LogFlushInterface {
 public:
  virtual ~LogFlushInterface() = default;

  // Highest LSN known to be durable.
  [[nodiscard]] virtual lsn_t GetFlushedLsn() const = 0;

  // Block until `lsn` is durable. Called immediately before a dirty page is
  // written back.
  virtual Status EnsureFlushed(lsn_t lsn) = 0;
};

}  // namespace slate
