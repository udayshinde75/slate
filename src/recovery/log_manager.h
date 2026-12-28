// The write-ahead log.
//
// Two mechanisms carry the weight here:
//
// DOUBLE BUFFERING. Appenders write into one buffer while the writer thread
// pushes the other to disk. Without it every appender blocks behind whoever is
// currently doing I/O.
//
// GROUP COMMIT. A durable sync costs a device round trip -- milliseconds on
// spinning media, still hundreds of microseconds on NVMe. One sync per
// transaction therefore caps throughput at the reciprocal of that latency, no
// matter how fast the CPU is. Group commit amortises a single sync across every transaction whose
// record is already in the buffer: throughput goes from 1/sync_latency to
// batch_size/sync_latency with no loss of durability, because each transaction
// still returns only once ITS record is on stable storage.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../buffer/log_flush_interface.h"
#include "../storage/disk/file_handle.h"
#include "log_record.h"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace slate {

// The WAL file begins with a fixed header so that LSN 0 stays available as
// "invalid" and so a log can be checked against the database it belongs to.
inline constexpr size_t kWalHeaderSize = 64;
inline constexpr std::string_view kWalMagic = "SLATE_WAL_V1";

struct LogManagerOptions {
  size_t buffer_bytes = 1u << 20;   // per buffer; there are two
  uint32_t group_commit_us = 500;   // 0 disables batching (sync per commit)
  SyncMode sync_mode = SyncMode::kFull;

  // Look for a half-written record at the end of an existing log, and cut it off.
  // It means reading the whole log, so the Engine asks for it only after an
  // unclean shutdown. On by default, because skipping it wrongly loses data.
  bool trim_torn_tail = true;
};

struct LogStats {
  uint64_t records_appended = 0;
  uint64_t bytes_appended = 0;
  uint64_t flushes = 0;            // physical write+sync operations
  uint64_t flush_waits = 0;        // callers that had to block
  uint64_t records_per_flush_max = 0;
  uint64_t buffer_full_stalls = 0;

  // The point of group commit: how many records each sync covered.
  [[nodiscard]] double records_per_flush() const {
    return flushes == 0 ? 0.0 : static_cast<double>(records_appended) /
                                    static_cast<double>(flushes);
  }
};

class LogManager final : public LogFlushInterface {
 public:
  static Result<std::unique_ptr<LogManager>> Open(const std::filesystem::path& path,
                                                  const LogManagerOptions& options = {});
  ~LogManager() override;
  LogManager(const LogManager&) = delete;
  LogManager& operator=(const LogManager&) = delete;

  // Assigns the record its LSN and buffers it. An LSN is the record's offset in
  // the log as if nothing had ever been discarded from the front of it. Returns
  // without touching the disk: durability is a separate, explicit step.
  Result<lsn_t> Append(LogRecord& record);

  // Blocks until every record up to and including `up_to` is durable. This is
  // the commit point, and the only place a transaction becomes committed.
  // Blocks until the record STARTING at `up_to` is durable.
  Status Flush(lsn_t up_to);
  Status FlushAll();

  // --- LogFlushInterface: what the buffer pool needs ----------------------
  [[nodiscard]] lsn_t GetFlushedLsn() const override {
    return flushed_lsn_.load(std::memory_order_acquire);
  }
  Status EnsureFlushed(lsn_t lsn) override { return Flush(lsn); }

  [[nodiscard]] lsn_t next_lsn() const {
    return next_lsn_.load(std::memory_order_acquire);
  }

  // Sequential scan from `start` to the end of the log. Stops cleanly at the
  // first record that fails to decode. Open() has cut off whatever a crash left
  // half-written, so nothing appended since lies beyond that point.
  [[nodiscard]] Result<std::vector<LogRecord>> ReadFrom(lsn_t start) const;

  // Discards every record, and carries on from the same LSN: pages remember the
  // LSN that last changed them, so it must never go backwards. Precondition:
  // nothing needs the log any more. No transaction is open and every page is on
  // disk. After a crash at any point there is either the whole old log or the
  // new, empty one. The next record gets an LSN of `at_least` or more.
  Status Reset(lsn_t at_least = 0);

  // What the file holds, and the LSN of its first byte.
  [[nodiscard]] uint64_t size_bytes() const { return next_lsn() - origin_; }
  [[nodiscard]] lsn_t origin() const noexcept { return origin_; }

  Status Close();
  [[nodiscard]] LogStats stats() const;

 private:
  LogManager() = default;
  Status WriteWalHeader(FileHandle* file, lsn_t origin) const;
  Status ValidateWalHeader(uint64_t file_size);
  // The offset just past the last readable record in a log of `file_size` bytes.
  Result<uint64_t> FindEndOfRecords(uint64_t file_size) const;
  // Cuts off what lies beyond it, and returns the new size.
  Result<uint64_t> TrimTornTail(uint64_t file_size);
  void WriterLoop(std::stop_token stop);
  // Precondition: append_latch_ held. Swaps buffers and writes the full one.
  Status FlushLocked(std::unique_lock<std::mutex>& lock);
  // Blocks until `end_offset` bytes of log are durable. The single predicate
  // both public entry points are expressed in, so the boundary convention is
  // stated once instead of being re-derived at each call site.
  Status FlushToOffset(lsn_t end_offset);

  FileHandle file_;
  LogManagerOptions options_;
  std::filesystem::path path_;

  mutable std::mutex append_latch_;
  // condition_variable_any, not condition_variable: the writer waits with a
  // stop_token so Close() interrupts it immediately instead of after a poll
  // interval. A database that takes seconds to shut down is the classic symptom
  // of getting this wrong.
  std::condition_variable_any flush_done_;   // waiters on durability
  std::condition_variable_any work_ready_;   // wakes the writer thread

  std::vector<std::byte> active_;        // appenders write here
  std::vector<std::byte> staging_;       // writer drains this
  uint64_t active_base_lsn_ = 0;         // LSN of active_[0]
  // LSN minus file offset. Changes only in Reset(), when nobody else is here.
  std::atomic<lsn_t> origin_{0};
  bool flush_in_progress_ = false;
  // Once a flush fails, every later one fails with the same error, until the log
  // is reopened. The lost buffer leaves a hole, and recovery stops at a hole: a
  // commit written beyond it would be reported durable and then never recovered.
  Status last_flush_status_;
  uint64_t pending_records_ = 0;

  // Padded: these two are read on every page eviction and written on every
  // flush, from different threads.
  alignas(kCacheLineSize) std::atomic<lsn_t> next_lsn_{0};
  alignas(kCacheLineSize) std::atomic<lsn_t> flushed_lsn_{0};

  std::atomic<uint64_t> records_appended_{0}, bytes_appended_{0};
  std::atomic<uint64_t> flushes_{0}, flush_waits_{0};
  std::atomic<uint64_t> records_per_flush_max_{0}, buffer_full_stalls_{0};

  std::jthread writer_;
  bool closed_ = false;
};

}  // namespace slate
