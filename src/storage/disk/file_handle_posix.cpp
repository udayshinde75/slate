// FileHandle: the POSIX implementation, with the three calls that genuinely
// differ between Linux and macOS branched below.
//
// DURABILITY IS THE WHOLE REASON THIS FILE IS PLATFORM-AWARE.
//
//   Linux:  fdatasync() flushes contents without the metadata update fsync
//           forces -- the common case for a WAL append into preallocated space.
//
//   macOS:  fsync() RETURNS BEFORE THE DRIVE FLUSHES ITS OWN WRITE CACHE. A WAL
//           built on it loses committed transactions on power loss, silently.
//           fcntl(F_FULLFSYNC) is the only durable primitive, and it is
//           expensive -- 5-10ms is normal, because it really does wait for the
//           platter or the flash. That cost is exactly why group commit exists.
//
// Getting this wrong does not fail loudly. It produces a database that passes
// every test and loses data on power loss, which is why the mapping is stated
// here rather than left to whichever fsync-like call happened to compile.
//
// An fsync failure is FATAL and must never be retried. Linux reports the error
// once and may then mark the page clean, so a retry can "succeed" while the
// data is gone. This is the PostgreSQL fsyncgate behaviour, and the only safe
// response is to poison the database and refuse further writes.
//
// This file is the ONLY place in the engine that knows what a syscall is.
// Porting elsewhere means adding a branch here and changing nothing above it.

#include "file_handle.h"

#include "../../common/macros.h"
#include "fault_injection.h"

#include <fcntl.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <string>
#include <utility>

namespace slate {
namespace {

Status ErrnoStatus(std::string_view what, int err) {
  std::string msg{what};
  msg += ": ";
  msg += std::strerror(err);
  return (err == ENOSPC) ? Status{StatusCode::kDiskFull, msg} : Status::IoError(msg);
}

}  // namespace

const char* SyncModeName(SyncMode mode) noexcept {
  switch (mode) {
    case SyncMode::kNone:    return "none (NOT durable)";
    case SyncMode::kBarrier: return "barrier (fdatasync)";
    case SyncMode::kFull:    return "full (fdatasync)";
  }
  return "unknown";
}

FileHandle::~FileHandle() {
  if (fd_ >= 0) ::close(fd_);
}

FileHandle::FileHandle(FileHandle&& other) noexcept
    : fd_(std::exchange(other.fd_, -1)), path_(std::move(other.path_)) {}

FileHandle& FileHandle::operator=(FileHandle&& other) noexcept {
  if (this != &other) {
    if (fd_ >= 0) ::close(fd_);
    fd_ = std::exchange(other.fd_, -1);
    path_ = std::move(other.path_);
  }
  return *this;
}

bool FileHandle::IsOpen() const noexcept { return fd_ >= 0; }

Result<FileHandle> FileHandle::Open(const std::filesystem::path& path, OpenFlags flags) {
  int oflags = O_CLOEXEC;   // a program this one starts must not hold on to it
  const bool r = HasFlag(flags, OpenFlags::kRead);
  const bool w = HasFlag(flags, OpenFlags::kWrite);
  if (r && w)  oflags |= O_RDWR;
  else if (w)  oflags |= O_WRONLY;
  else         oflags |= O_RDONLY;
  if (HasFlag(flags, OpenFlags::kCreate))    oflags |= O_CREAT;
  if (HasFlag(flags, OpenFlags::kTruncate))  oflags |= O_TRUNC;
  if (HasFlag(flags, OpenFlags::kExclusive)) oflags |= O_EXCL;

  const int fd = ::open(path.c_str(), oflags, 0644);
  if (fd < 0) {
    const int err = errno;
    if (err == ENOENT) return Status::NotFound("open " + path.string() + ": no such file");
    if (err == EEXIST) return Status::AlreadyExists("open " + path.string() + ": exists");
    return ErrnoStatus("open " + path.string(), err);
  }
  FileHandle h;
  h.fd_ = fd;
  h.path_ = path;
  return h;
}

Result<bool> FileHandle::TryLock() {
  SLATE_CHECK(fd_ >= 0, "TryLock on a closed file");
  while (::flock(fd_, LOCK_EX | LOCK_NB) != 0) {
    if (errno == EWOULDBLOCK) return false;
    if (errno != EINTR) return ErrnoStatus("flock " + path_.string(), errno);
  }
  return true;
}

Status FileHandle::ReadAt(uint64_t offset, std::span<std::byte> dst) const {
  SLATE_CHECK(fd_ >= 0, "ReadAt on a closed file");
  size_t done = 0;
  while (done < dst.size()) {
    const ssize_t n = ::pread(fd_, dst.data() + done, dst.size() - done,
                              static_cast<off_t>(offset + done));
    if (n < 0) {
      if (errno == EINTR) continue;
      return ErrnoStatus("pread " + path_.string(), errno);
    }
    if (n == 0) {
      return Status::Corruption("unexpected end of file in " + path_.string() +
                                " at offset " + std::to_string(offset + done));
    }
    done += static_cast<size_t>(n);
  }
  return Status::Ok();
}

Status FileHandle::WriteAt(uint64_t offset, std::span<const std::byte> src) {
  SLATE_CHECK(fd_ >= 0, "WriteAt on a closed file");

  // Fault injection seam. Compiles away entirely without
  // SLATE_FAULT_INJECTION; see fault_injection.h for why it lives here rather
  // than behind a mock.
  const size_t limit = fault::OnWrite(src.size());
  const bool torn = limit < src.size();
  if (torn) src = src.subspan(0, limit);

  size_t done = 0;
  while (done < src.size()) {
    const ssize_t n = ::pwrite(fd_, src.data() + done, src.size() - done,
                               static_cast<off_t>(offset + done));
    if (n < 0) {
      if (errno == EINTR) continue;
      return ErrnoStatus("pwrite " + path_.string(), errno);
    }
    done += static_cast<size_t>(n);
  }
  if (torn) {
    // The prefix reached the device; now die, leaving a half-written page.
    ::fsync(fd_);
    ::_exit(98);
  }
  return Status::Ok();
}

Status FileHandle::Sync(SyncMode mode) {
  SLATE_CHECK(fd_ >= 0, "Sync on a closed file");
  if (mode == SyncMode::kNone) return Status::Ok();

#if defined(__APPLE__)
  // kBarrier orders writes without waiting for the drive cache; kFull waits.
  // F_BARRIERFSYNC is not available on every filesystem, so a failure falls
  // through to the stronger call rather than silently doing nothing.
  if (mode == SyncMode::kBarrier && ::fcntl(fd_, F_BARRIERFSYNC) == 0) {
    return Status::Ok();
  }
  if (::fcntl(fd_, F_FULLFSYNC) != 0) {
    // Some filesystems (notably network mounts) reject F_FULLFSYNC. fsync is
    // weaker -- it does not flush the drive cache -- so this is a documented
    // degradation rather than an equivalent.
    if (errno == ENOTSUP || errno == EINVAL) {
      if (::fsync(fd_) != 0) return ErrnoStatus("fsync " + path_.string(), errno);
      return Status::Ok();
    }
    return ErrnoStatus("fcntl(F_FULLFSYNC) " + path_.string(), errno);
  }
  return Status::Ok();
#else
  if (::fdatasync(fd_) != 0) {
    // Fatal, never retried: see the note at the top of this file.
    return ErrnoStatus("fdatasync " + path_.string(), errno);
  }
  return Status::Ok();
#endif
}

Status FileHandle::Preallocate(uint64_t size) {
  SLATE_CHECK(fd_ >= 0, "Preallocate on a closed file");

#if defined(__APPLE__)
  // macOS has no posix_fallocate. F_PREALLOCATE reserves space but does NOT
  // move the end-of-file marker, so ftruncate still has to follow -- and the
  // preallocation is what stops that truncate from creating a sparse file.
  fstore_t store{};
  store.fst_flags = F_ALLOCATECONTIG;   // one extent if possible
  store.fst_posmode = F_PEOFPOSMODE;    // measured from the end of the file
  store.fst_offset = 0;
  store.fst_length = static_cast<off_t>(size);
  if (::fcntl(fd_, F_PREALLOCATE, &store) != 0) {
    // Contiguous allocation failed; ask for it fragmented rather than give up.
    store.fst_flags = F_ALLOCATEALL;
    (void)::fcntl(fd_, F_PREALLOCATE, &store);
  }
  if (::ftruncate(fd_, static_cast<off_t>(size)) != 0) {
    return ErrnoStatus("ftruncate " + path_.string(), errno);
  }
  return Status::Ok();
#else
  const int rc = ::posix_fallocate(fd_, 0, static_cast<off_t>(size));
  if (rc != 0) return ErrnoStatus("posix_fallocate " + path_.string(), rc);
  return Status::Ok();
#endif
}

Status FileHandle::SetReadAhead(bool enabled) {
  // Advisory on both platforms: a failure costs throughput, never correctness,
  // so neither branch reports an error.
#if defined(__APPLE__)
  (void)::fcntl(fd_, F_RDAHEAD, enabled ? 1 : 0);
#else
  (void)::posix_fadvise(fd_, 0, 0,
                        enabled ? POSIX_FADV_SEQUENTIAL : POSIX_FADV_RANDOM);
#endif
  return Status::Ok();
}

Status FileHandle::Truncate(uint64_t size) {
  SLATE_CHECK(fd_ >= 0, "Truncate on a closed file");
  if (::ftruncate(fd_, static_cast<off_t>(size)) != 0) {
    return ErrnoStatus("ftruncate " + path_.string(), errno);
  }
  return Status::Ok();
}

Result<uint64_t> FileHandle::Size() const {
  SLATE_CHECK(fd_ >= 0, "Size on a closed file");
  struct stat st {};
  if (::fstat(fd_, &st) != 0) return ErrnoStatus("fstat " + path_.string(), errno);
  return static_cast<uint64_t>(st.st_size);
}

Status FileHandle::Close() {
  if (fd_ < 0) return Status::Ok();
  const int fd = std::exchange(fd_, -1);
  if (::close(fd) != 0) return ErrnoStatus("close " + path_.string(), errno);
  return Status::Ok();
}

Status FileHandle::SyncDirectory(const std::filesystem::path& dir) {
  const int fd = ::open(dir.c_str(), O_RDONLY);
  if (fd < 0) return ErrnoStatus("open dir " + dir.string(), errno);
  const int rc = ::fsync(fd);
  const int err = errno;
  ::close(fd);
  if (rc != 0) return ErrnoStatus("fsync dir " + dir.string(), err);
  return Status::Ok();
}

}  // namespace slate

