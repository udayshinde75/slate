#include "log_manager.h"

#include "../common/crc32c.h"
#include "../common/macros.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

namespace slate {

Result<std::unique_ptr<LogManager>> LogManager::Open(const std::filesystem::path& path,
                                                     const LogManagerOptions& options) {
  auto log = std::unique_ptr<LogManager>(new LogManager());
  log->options_ = options;
  log->path_ = path;
  log->active_.reserve(options.buffer_bytes);
  log->staging_.reserve(options.buffer_bytes);

  std::error_code ec;
  const bool existed = std::filesystem::exists(path, ec);

  OpenFlags flags = OpenFlags::kRead | OpenFlags::kWrite;
  if (!existed) flags = flags | OpenFlags::kCreate;
  SLATE_ASSIGN_OR_RETURN(log->file_, FileHandle::Open(path, flags));
  SLATE_ASSIGN_OR_RETURN(uint64_t size, log->file_.Size());

  if (!existed || size < kWalHeaderSize) {
    SLATE_RETURN_IF_ERROR(log->WriteWalHeader(&log->file_, 0));
    // The WAL's directory entry needs its own fsync, or the file may not exist
    // after a crash even though its contents were flushed.
    SLATE_RETURN_IF_ERROR(FileHandle::SyncDirectory(
        path.parent_path().empty() ? std::filesystem::path{"."} : path.parent_path()));
    log->next_lsn_.store(kWalHeaderSize, std::memory_order_release);
    log->flushed_lsn_.store(kWalHeaderSize, std::memory_order_release);
  } else {
    SLATE_RETURN_IF_ERROR(log->ValidateWalHeader(size));
    // Append at the end -- of the RECORDS, not of the file. ReadFrom stops at the
    // first record that fails to decode, so anything appended after a torn one
    // would be written, synced, reported durable, and never read again.
    if (options.trim_torn_tail) {
      SLATE_ASSIGN_OR_RETURN(size, log->TrimTornTail(size));
    }
    log->next_lsn_.store(log->origin_ + size, std::memory_order_release);
    log->flushed_lsn_.store(log->origin_ + size, std::memory_order_release);
  }
  log->active_base_lsn_ = log->next_lsn_.load(std::memory_order_acquire);

  log->writer_ = std::jthread([raw = log.get()](std::stop_token stop) {
    raw->WriterLoop(std::move(stop));
  });
  return log;
}

LogManager::~LogManager() {
  if (!closed_) (void)Close();
}

Status LogManager::WriteWalHeader(FileHandle* file, lsn_t origin) const {
  std::vector<std::byte> header(kWalHeaderSize, std::byte{0});
  std::memcpy(header.data(), kWalMagic.data(), kWalMagic.size());
  StoreU32(header.data() + 16, 1);                                   // format version
  StoreU32(header.data() + 20, static_cast<uint32_t>(kPageSize));
  StoreU64(header.data() + 24, origin);
  StoreU32(header.data() + kWalHeaderSize - 4,
           Crc32c(0, header.data(), kWalHeaderSize - 4));
  SLATE_RETURN_IF_ERROR(file->WriteAt(0, header));
  return file->Sync(options_.sync_mode);
}

Status LogManager::ValidateWalHeader(uint64_t file_size) {
  std::vector<std::byte> header(kWalHeaderSize);
  SLATE_RETURN_IF_ERROR(file_.ReadAt(0, header));
  if (std::memcmp(header.data(), kWalMagic.data(), kWalMagic.size()) != 0) {
    return Status::Corruption("not a slate WAL: magic mismatch in " + path_.string());
  }
  const uint32_t stored = LoadU32(header.data() + kWalHeaderSize - 4);
  if (stored != Crc32c(0, header.data(), kWalHeaderSize - 4)) {
    return Status::Corruption("WAL header checksum mismatch in " + path_.string());
  }
  if (LoadU32(header.data() + 20) != kPageSize) {
    return Status::Corruption("WAL was written with a different page size");
  }
  (void)file_size;
  origin_ = LoadU64(header.data() + 24);   // 0 in a log that was never reset
  return Status::Ok();
}

Result<uint64_t> LogManager::FindEndOfRecords(uint64_t file_size) const {
  // In windows rather than one read: a long transaction can make the log far
  // larger than anything worth holding in memory.
  constexpr uint64_t kWindow = 2 * uint64_t{LogRecord::kMaxRecordSize};
  std::vector<std::byte> buffer;
  uint64_t end = kWalHeaderSize;
  while (end < file_size) {
    buffer.resize(static_cast<size_t>(std::min(kWindow, file_size - end)));
    SLATE_RETURN_IF_ERROR(file_.ReadAt(end, buffer));
    size_t pos = 0;
    while (pos < buffer.size()) {
      const auto record = LogRecord::Decode(std::span{buffer}.subspan(pos));
      if (!record.ok()) break;
      pos += record.value().EncodedSize();
    }
    // A window holds any single record twice over, so one that begins with an
    // unreadable record really is the end, not a record cut by the window.
    if (pos == 0) break;
    end += pos;
  }
  return end;
}

Result<uint64_t> LogManager::TrimTornTail(uint64_t file_size) {
  SLATE_ASSIGN_OR_RETURN(const uint64_t end, FindEndOfRecords(file_size));
  if (end == file_size) return file_size;

  // Cutting is safe because nothing past the damage was ever acknowledged. One
  // buffer is written at a time, and a commit waits for its own, so all of it
  // belongs to the one write the crash interrupted -- which bounds its size. More
  // than that is some other damage, and destroying the evidence would not help.
  const uint64_t limit = std::max(options_.buffer_bytes, LogManagerOptions{}.buffer_bytes);
  if (file_size - end > limit) {
    return Status::Corruption("the log " + path_.string() + " is unreadable from offset " +
                              std::to_string(end) + " and " + std::to_string(file_size - end) +
                              " bytes follow, more than a crash can leave half-written; "
                              "it has not been changed");
  }
  SLATE_RETURN_IF_ERROR(file_.Truncate(end));
  SLATE_RETURN_IF_ERROR(file_.Sync(options_.sync_mode));
  return end;
}

Result<lsn_t> LogManager::Append(LogRecord& record) {
  const size_t size = record.EncodedSize();
  if (size > options_.buffer_bytes) {
    return Status::OutOfRange("log record of " + std::to_string(size) +
                              " bytes exceeds the log buffer");
  }

  std::unique_lock lock(append_latch_);
  if (!last_flush_status_.ok()) return last_flush_status_;

  // No room: drain first. The record must land contiguously so that its LSN is
  // exactly its byte offset.
  while (active_.size() + size > options_.buffer_bytes) {
    buffer_full_stalls_.fetch_add(1, std::memory_order_relaxed);
    SLATE_RETURN_IF_ERROR(FlushLocked(lock));
  }

  record.lsn = active_base_lsn_ + active_.size();
  const size_t offset = active_.size();
  active_.resize(offset + size);
  SLATE_RETURN_IF_ERROR(record.EncodeInto(std::span{active_}.subspan(offset, size)));

  next_lsn_.store(record.lsn + size, std::memory_order_release);
  ++pending_records_;
  records_appended_.fetch_add(1, std::memory_order_relaxed);
  bytes_appended_.fetch_add(size, std::memory_order_relaxed);

  work_ready_.notify_one();
  return record.lsn;
}

// Precondition: `lock` held on append_latch_. Releases it across the I/O.
Status LogManager::FlushLocked(std::unique_lock<std::mutex>& lock) {
  if (flush_in_progress_) {
    // Someone else is already writing. Wait for them rather than interleaving.
    flush_done_.wait(lock, [this] { return !flush_in_progress_; });
    return Status::Ok();
  }
  if (!last_flush_status_.ok()) return last_flush_status_;   // see the declaration
  if (active_.empty()) return Status::Ok();

  staging_.swap(active_);
  active_.clear();
  const uint64_t write_at = active_base_lsn_;
  const uint64_t records = pending_records_;
  active_base_lsn_ += staging_.size();
  pending_records_ = 0;
  flush_in_progress_ = true;

  lock.unlock();
  Status s = file_.WriteAt(write_at - origin_, staging_);
  if (s.ok()) s = file_.Sync(options_.sync_mode);
  lock.lock();

  flush_in_progress_ = false;
  last_flush_status_ = s;
  if (s.ok()) {
    flushed_lsn_.store(write_at + staging_.size(), std::memory_order_release);
    flushes_.fetch_add(1, std::memory_order_relaxed);
    uint64_t previous = records_per_flush_max_.load(std::memory_order_relaxed);
    while (records > previous &&
           !records_per_flush_max_.compare_exchange_weak(previous, records,
                                                        std::memory_order_relaxed)) {
    }
  }
  staging_.clear();
  flush_done_.notify_all();
  return s;
}

// `flushed_lsn_` counts durable BYTES: it is the offset one past the last one
// written. Every wait is expressed against that single convention here, so no
// caller has to reason about whether its LSN is a start or an end.
Status LogManager::FlushToOffset(lsn_t end_offset) {
  if (end_offset <= flushed_lsn_.load(std::memory_order_acquire)) return Status::Ok();

  std::unique_lock lock(append_latch_);
  flush_waits_.fetch_add(1, std::memory_order_relaxed);

  while (end_offset > flushed_lsn_.load(std::memory_order_acquire)) {
    if (flush_in_progress_) {
      flush_done_.wait(lock);
      continue;
    }
    if (active_.empty() && pending_records_ == 0) {
      // Nothing is buffered, no flush is running, yet our target is not durable.
      // Every appended byte has therefore already been handed to a flush, so the
      // only way to be short is that one of them failed.
      //
      // This branch previously waited on flush_done_ and looped. That is an
      // unconditional hang whenever no writer thread survives to signal it --
      // exactly the case in Close(), which joins the writer and only then calls
      // FlushAll(). Waiting for a flush nobody can perform is not caution, it is
      // a deadlock, so report instead.
      return Status::IoError("log flush did not reach offset " + std::to_string(end_offset) +
                             "; durable to " +
                             std::to_string(flushed_lsn_.load(std::memory_order_acquire)) +
                             " (an earlier flush failed)");
    }
    SLATE_RETURN_IF_ERROR(FlushLocked(lock));
  }
  return Status::Ok();
}

// A record STARTING at `up_to` is durable once at least up_to+1 bytes are.
// Strictly-greater is sufficient, not merely necessary, because a record is
// never split across flushes: Append guarantees it lands contiguously in one
// buffer, so if any byte of it is durable then all of it is.
//
// Getting this boundary wrong is not a cosmetic off-by-one. With `>=` against
// flushed_lsn_, a record beginning exactly at the flush boundary reports itself
// durable while still unwritten -- a transaction returns committed with its
// COMMIT record absent from disk, which is precisely the outcome a write-ahead
// log exists to prevent.
Status LogManager::Flush(lsn_t up_to) { return FlushToOffset(up_to + 1); }

// next_lsn() is already an END offset -- one past the last byte appended -- so
// it goes straight to FlushToOffset. Routing it through Flush() would add the
// +1 that converts a record's START offset into an end, asking for one byte
// more than the log contains and waiting forever for it.
Status LogManager::FlushAll() { return FlushToOffset(next_lsn()); }

void LogManager::WriterLoop(std::stop_token stop) {
  // The latch is taken PER ITERATION, not held across the loop.
  //
  // Holding it for the thread's lifetime -- releasing only inside wait_for --
  // starves Append: with group_commit_us == 0 the writer re-flushes in a tight
  // loop and an appender may never win the mutex. That livelock hung a test
  // that does nothing but append.
  const auto window = std::chrono::microseconds(options_.group_commit_us);

  while (!stop.stop_requested()) {
    std::unique_lock lock(append_latch_);

    // Interruptible wait: returns false only if stop was requested.
    if (!work_ready_.wait(lock, stop, [this] { return !active_.empty(); })) break;

    if (options_.group_commit_us > 0) {
      // Let a batch accumulate behind one sync. Appenders keep filling active_
      // while this waits, which is the entire point of group commit.
      work_ready_.wait_for(lock, stop, window, [] { return false; });
    }
    if (stop.stop_requested()) break;
    (void)FlushLocked(lock);
    // Nothing will ever be written again, and what is buffered would otherwise
    // keep this loop spinning.
    if (!last_flush_status_.ok()) break;
    // lock releases here, giving appenders a turn before the next iteration
  }

  std::unique_lock lock(append_latch_);
  if (!active_.empty()) (void)FlushLocked(lock);
}

Result<std::vector<LogRecord>> LogManager::ReadFrom(lsn_t start) const {
  std::vector<LogRecord> records;
  const lsn_t end = flushed_lsn_.load(std::memory_order_acquire);
  start = std::max<lsn_t>(start, origin_ + kWalHeaderSize);
  if (start >= end) return records;

  std::vector<std::byte> buffer(static_cast<size_t>(end - start));
  SLATE_RETURN_IF_ERROR(file_.ReadAt(start - origin_, buffer));

  size_t pos = 0;
  while (pos + LogRecord::kHeaderSize <= buffer.size()) {
    auto record = LogRecord::Decode(std::span{buffer}.subspan(pos));
    if (!record.ok()) {
      // A crash leaves a partially written record at the end of the log.
      // Stopping here is correct: everything before it is intact, and the
      // torn tail was never acknowledged to any client.
      break;
    }
    const size_t size = record.value().EncodedSize();
    records.push_back(std::move(record).value());
    pos += size;
  }
  return records;
}

Status LogManager::Reset(lsn_t at_least) {
  SLATE_RETURN_IF_ERROR(FlushAll());
  std::unique_lock lock(append_latch_);
  flush_done_.wait(lock, [this] { return !flush_in_progress_; });
  if (!last_flush_status_.ok()) return last_flush_status_;
  if (!active_.empty()) return Status::Internal("the log was reset while still being written");

  // A new file moved over the old one, so that the name always leads to a
  // complete log. The first record will follow the header, as in any log.
  const lsn_t next = std::max(at_least, next_lsn_.load(std::memory_order_acquire));
  const lsn_t origin = next - kWalHeaderSize;
  std::filesystem::path fresh_path = path_;
  fresh_path += ".new";
  SLATE_ASSIGN_OR_RETURN(FileHandle fresh,
                         FileHandle::Open(fresh_path, OpenFlags::kRead | OpenFlags::kWrite |
                                                          OpenFlags::kCreate |
                                                          OpenFlags::kTruncate));
  SLATE_RETURN_IF_ERROR(WriteWalHeader(&fresh, origin));
  std::error_code error;
  std::filesystem::rename(fresh_path, path_, error);
  if (error) return Status::IoError("cannot replace the log: " + error.message());
  // From here the new file is the log, whatever the directory sync says.
  file_ = std::move(fresh);
  origin_ = origin;
  next_lsn_.store(next, std::memory_order_release);
  flushed_lsn_.store(next, std::memory_order_release);
  active_base_lsn_ = next;
  // If this fails, a power cut could bring the old file back, without whatever
  // was committed to the new one. So nothing more may be committed.
  last_flush_status_ = FileHandle::SyncDirectory(
      path_.parent_path().empty() ? std::filesystem::path{"."} : path_.parent_path());
  return last_flush_status_;
}

Status LogManager::Close() {
  if (closed_) return Status::Ok();
  closed_ = true;
  // Drain while the writer is still alive -- FlushToOffset can enlist it, and
  // can itself flush under the latch. Stopping the thread first would leave
  // FlushAll with no way to make progress.
  const Status drained = FlushAll();
  writer_.request_stop();
  work_ready_.notify_all();
  if (writer_.joinable()) writer_.join();
  SLATE_RETURN_IF_ERROR(drained);
  return file_.Close();
}

LogStats LogManager::stats() const {
  LogStats s;
  s.records_appended = records_appended_.load(std::memory_order_relaxed);
  s.bytes_appended = bytes_appended_.load(std::memory_order_relaxed);
  s.flushes = flushes_.load(std::memory_order_relaxed);
  s.flush_waits = flush_waits_.load(std::memory_order_relaxed);
  s.records_per_flush_max = records_per_flush_max_.load(std::memory_order_relaxed);
  s.buffer_full_stalls = buffer_full_stalls_.load(std::memory_order_relaxed);
  return s;
}

}  // namespace slate
