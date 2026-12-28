// RAII wrapper over a file, with positional I/O and a durability contract.
//
// One implementation, file_handle_linux.cpp, and it is the one every test runs
// against. A port to another platform adds a translation unit here and changes
// nothing above: this is the only file in the engine that knows what a syscall
// is. See docs/adr/0005-linux-only.md.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include <cstdint>
#include <filesystem>
#include <span>

namespace slate {

enum class OpenFlags : uint32_t {
  kRead     = 1u << 0,
  kWrite    = 1u << 1,
  kCreate   = 1u << 2,  // create if missing
  kTruncate = 1u << 3,  // truncate to zero on open
  kExclusive= 1u << 4,  // fail if it already exists (with kCreate)
  kNoCache  = 1u << 5,  // bypass the page cache (O_DIRECT)
  kRandomAccess = 1u << 6,  // disable kernel read-ahead (POSIX_FADV_RANDOM)
};

constexpr OpenFlags operator|(OpenFlags a, OpenFlags b) {
  return static_cast<OpenFlags>(static_cast<uint32_t>(a) | static_cast<uint32_t>(b));
}
constexpr bool HasFlag(OpenFlags set, OpenFlags f) {
  return (static_cast<uint32_t>(set) & static_cast<uint32_t>(f)) != 0;
}

// How hard to push the bytes toward stable storage.
//
// kFull is the only mode that survives power loss. On Linux it is fdatasync,
// which flushes contents without the metadata update that fsync forces -- the
// common case for a WAL append into preallocated space.
//
// A sync failure is FATAL and must never be retried: Linux reports the error
// once and may then mark the page clean, so a retry can "succeed" while the
// data is gone.
enum class SyncMode {
  kNone,     // no flush. TESTS AND BENCHMARKS ONLY -- not durable.
  kBarrier,  // ordering only. Correct for checkpoint ordering; NOT for commit.
  kFull,     // genuinely durable. Costs a device round trip, which is exactly
             // why group commit exists.
};

const char* SyncModeName(SyncMode mode) noexcept;

class FileHandle {
 public:
  FileHandle() = default;
  ~FileHandle();

  FileHandle(const FileHandle&) = delete;
  FileHandle& operator=(const FileHandle&) = delete;
  FileHandle(FileHandle&& other) noexcept;
  FileHandle& operator=(FileHandle&& other) noexcept;

  static Result<FileHandle> Open(const std::filesystem::path& path, OpenFlags flags);

  [[nodiscard]] bool IsOpen() const noexcept;

  // Both loop internally: a short read or write is retried rather than being
  // silently accepted, which is a classic source of "impossible" corruption.
  Status ReadAt(uint64_t offset, std::span<std::byte> dst) const;
  Status WriteAt(uint64_t offset, std::span<const std::byte> src);

  Status Sync(SyncMode mode);

  // Claims the file for this handle until it is closed, however the process ends.
  // False if another handle has it, here or in another process.
  Result<bool> TryLock();

  // Reserve space without writing it. Reduces filesystem fragmentation and
  // makes ENOSPC surface at allocation time rather than mid-write.
  Status Preallocate(uint64_t size);

  Status Truncate(uint64_t size);

  // Kernel read-ahead. Off for random access (index descents), on for
  // sequential scans. Advisory: a failure costs throughput, not correctness.
  Status SetReadAhead(bool enabled);

  [[nodiscard]] Result<uint64_t> Size() const;

  Status Close();

  // fsync() the *directory* containing a file, so that the file's directory
  // entry survives a crash. Creating a WAL and syncing only its contents is
  // not enough -- easy to miss, and only reproduces under real power loss.
  static Status SyncDirectory(const std::filesystem::path& dir);

  [[nodiscard]] const std::filesystem::path& path() const noexcept { return path_; }

 private:
#if defined(_WIN32)
  void* handle_ = nullptr;  // HANDLE
#else
  int fd_ = -1;
#endif
  std::filesystem::path path_;
};

}  // namespace slate
