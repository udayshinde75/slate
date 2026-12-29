#include "disk_manager.h"

#include "../../common/macros.h"
#include "../page/page_layout.h"

#include <chrono>
#include <cstring>
#include <string>
#include <utility>

namespace slate {
namespace {

// A page on the free list stores the next link immediately after its header.
constexpr size_t kFreeNextOffset = PageHeader::kSize;

uint64_t NowUnixNanos() {
  return static_cast<uint64_t>(
      std::chrono::duration_cast<std::chrono::nanoseconds>(
          std::chrono::system_clock::now().time_since_epoch())
          .count());
}

}  // namespace

DiskManager::~DiskManager() {
  // Best effort: a destructor cannot report failure, and a Close() that was
  // going to fail will fail again for the caller who cares.
  if (!closed_ && file_.IsOpen()) {
    (void)Close();
  }
}

Result<std::unique_ptr<DiskManager>> DiskManager::Open(const std::filesystem::path& path,
                                                       const DiskManagerOptions& options) {
  auto dm = std::unique_ptr<DiskManager>(new DiskManager());
  dm->options_ = options;
  dm->path_ = path;

  std::error_code ec;
  const bool exists = std::filesystem::exists(path, ec);

  if (exists && options.error_if_exists) {
    return Status::AlreadyExists("database already exists: " + path.string());
  }
  if (!exists && !options.create_if_missing) {
    return Status::NotFound("database does not exist: " + path.string());
  }

  OpenFlags flags = OpenFlags::kRead | OpenFlags::kWrite;
  // Exclusive: if someone else creates it first, theirs must not be overwritten.
  if (!exists) flags = flags | OpenFlags::kCreate | OpenFlags::kExclusive;
  if (options.no_cache) flags = flags | OpenFlags::kNoCache;

  SLATE_ASSIGN_OR_RETURN(dm->file_, FileHandle::Open(path, flags));

  // Two engines on one file would each write pages the other knows nothing about.
  // This comes before anything is read, and so before the log is touched.
  SLATE_ASSIGN_OR_RETURN(const bool locked, dm->file_.TryLock());
  if (!locked) {
    return Status::InvalidArgument("the database is already open, here or in another program: " +
                                   path.string());
  }

  if (exists) {
    SLATE_RETURN_IF_ERROR(dm->LoadExisting());
  } else {
    SLATE_RETURN_IF_ERROR(dm->CreateNew(path));
  }
  return dm;
}

// ---------------------------------------------------------------------------
// Creation
// ---------------------------------------------------------------------------
Status DiskManager::CreateNew(const std::filesystem::path& path) {
  header_ = DatabaseHeader{};
  header_.uuid = DatabaseHeader::GenerateUuid();
  header_.creation_unix_nanos = NowUnixNanos();
  header_.page_count = 2;  // the two header slots
  header_.generation = 0;
  header_.first_free_page_id = kInvalidPageId;

  std::lock_guard lock(alloc_latch_);
  SLATE_RETURN_IF_ERROR(ExtendFileLocked(options_.extend_chunk_pages));

  // Write both slots so that a crash immediately after creation still leaves a
  // readable database. WriteHeaderLocked bumps the generation each time, so
  // the two calls land in different slots.
  SLATE_RETURN_IF_ERROR(WriteHeaderLocked());
  SLATE_RETURN_IF_ERROR(WriteHeaderLocked());

  // The file's directory entry needs its own fsync, or the file itself may not
  // exist after a crash even though its contents were flushed.
  SLATE_RETURN_IF_ERROR(FileHandle::SyncDirectory(path.parent_path().empty()
                                                      ? std::filesystem::path{"."}
                                                      : path.parent_path()));
  opened_cleanly_ = true;
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// Opening an existing file: pick the newest valid header slot
// ---------------------------------------------------------------------------
Status DiskManager::LoadExisting() {
  SLATE_ASSIGN_OR_RETURN(const uint64_t file_size, file_.Size());
  if (file_size < 2ull * kPageSize) {
    return Status::Corruption("file is too small to contain the header pages: " + path_.string());
  }
  capacity_pages_ = static_cast<uint32_t>(file_size / kPageSize);

  std::vector<std::byte> buf(kPageSize);
  Result<DatabaseHeader> best = Status::Corruption("no valid database header found");
  bool have_best = false;
  uint64_t best_generation = 0;
  std::string first_failure;

  for (const page_id_t slot : {kHeaderPageId, kHeaderMirrorPageId}) {
    if (Status s = ReadPageUnchecked(slot, buf); !s.ok()) {
      if (first_failure.empty()) first_failure = s.ToString();
      continue;
    }
    if (Status s = VerifyPage(buf, slot); !s.ok()) {
      if (first_failure.empty()) first_failure = s.ToString();
      continue;
    }
    auto parsed = DatabaseHeader::DecodeFromPage(buf);
    if (!parsed.ok()) {
      if (first_failure.empty()) first_failure = parsed.status().ToString();
      continue;
    }
    if (!have_best || parsed.value().generation > best_generation) {
      best_generation = parsed.value().generation;
      best = std::move(parsed);
      have_best = true;
    }
  }

  if (!have_best) {
    return Status::Corruption("both header pages of " + path_.string() +
                              " are unreadable (" + first_failure + ")");
  }

  header_ = std::move(best).value();
  opened_cleanly_ = header_.clean_shutdown();


  if (header_.page_count > capacity_pages_) {
    return Status::Corruption("header claims " + std::to_string(header_.page_count) +
                              " pages but the file holds only " +
                              std::to_string(capacity_pages_));
  }

  if (options_.before_use) {
    const Status ready = options_.before_use(header_);
    if (!ready.ok()) {
      closed_ = true;   // the destructor must not write a header either
      return ready;
    }
  }

  // Reopening always means "not cleanly closed" until Close() runs again, so a
  // crash from here on is detected.
  header_.set_clean_shutdown(false);
  std::lock_guard lock(alloc_latch_);
  return WriteHeaderLocked();
}

// ---------------------------------------------------------------------------
// Page I/O
// ---------------------------------------------------------------------------
Status DiskManager::ReadPageUnchecked(page_id_t page_id, std::span<std::byte> dst) const {
  if (dst.size() != kPageSize) {
    return Status::InvalidArgument("ReadPage buffer must be exactly one page");
  }
  SLATE_RETURN_IF_ERROR(file_.ReadAt(static_cast<uint64_t>(page_id) * kPageSize, dst));
  reads_.fetch_add(1, std::memory_order_relaxed);
  bytes_read_.fetch_add(kPageSize, std::memory_order_relaxed);
  return Status::Ok();
}

Status DiskManager::ReadPage(page_id_t page_id, std::span<std::byte> dst) const {
  if (page_id == kInvalidPageId) {
    return Status::InvalidArgument("ReadPage called with an invalid page id");
  }
  {
    std::lock_guard lock(alloc_latch_);
    if (page_id >= header_.page_count) {
      return Status::OutOfRange("page " + std::to_string(page_id) +
                                " is beyond the high-water mark of " +
                                std::to_string(header_.page_count));
    }
  }
  SLATE_RETURN_IF_ERROR(ReadPageUnchecked(page_id, dst));
  return VerifyPage(dst, page_id);
}

Status DiskManager::WritePage(page_id_t page_id, std::span<std::byte> src) {
  if (src.size() != kPageSize) {
    return Status::InvalidArgument("WritePage buffer must be exactly one page");
  }
  if (page_id == kInvalidPageId) {
    return Status::InvalidArgument("WritePage called with an invalid page id");
  }
  SealPage(src, page_id);
  SLATE_RETURN_IF_ERROR(file_.WriteAt(static_cast<uint64_t>(page_id) * kPageSize, src));
  writes_.fetch_add(1, std::memory_order_relaxed);
  bytes_written_.fetch_add(kPageSize, std::memory_order_relaxed);
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// File extension
// ---------------------------------------------------------------------------
Status DiskManager::ExtendFileLocked(uint32_t additional_pages) {
  SLATE_CHECK(additional_pages > 0, "extension must add at least one page");

  const uint64_t new_capacity = static_cast<uint64_t>(capacity_pages_) + additional_pages;
  if (new_capacity > kInvalidPageId) {
    return Status{StatusCode::kDiskFull, "database has reached the 32 TiB page-id limit"};
  }

  SLATE_RETURN_IF_ERROR(file_.Preallocate(new_capacity * kPageSize));

  // Initialize the whole chunk in one write rather than one syscall per page.
  // This keeps the invariant that every page below capacity reads back with a
  // valid checksum, which is what lets slate-dump and the tests walk the file
  // without special-casing "not yet written" pages.
  std::vector<std::byte> chunk(static_cast<size_t>(additional_pages) * kPageSize);
  for (uint32_t i = 0; i < additional_pages; ++i) {
    const page_id_t pid = capacity_pages_ + i;
    InitializePage(std::span{chunk}.subspan(static_cast<size_t>(i) * kPageSize, kPageSize),
                   pid, PageType::kInvalid);
  }
  SLATE_RETURN_IF_ERROR(
      file_.WriteAt(static_cast<uint64_t>(capacity_pages_) * kPageSize, chunk));

  writes_.fetch_add(1, std::memory_order_relaxed);
  bytes_written_.fetch_add(chunk.size(), std::memory_order_relaxed);
  extensions_.fetch_add(1, std::memory_order_relaxed);
  capacity_pages_ = static_cast<uint32_t>(new_capacity);
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// Allocation
//
// Crash behaviour without a WAL (phases 1-5): the operations below are ordered
// so that an ill-timed crash can only LEAK a page, never corrupt the free list
// or hand the same page out twice.
//
//   Deallocate: write the freed page's next-link and sync FIRST, then publish
//               the new head in the header. A crash in between leaves a
//               well-formed page that nothing points at -- a leak.
//   Allocate:   read the head's next-link, then publish it as the new head. A
//               crash in between leaves the page still on the free list.
//
// Phase 6 makes both atomic by logging them. Leaked pages are reclaimable by
// the phase 16 VACUUM.
// ---------------------------------------------------------------------------
Result<page_id_t> DiskManager::AllocatePage(PageType type) {
  std::lock_guard lock(alloc_latch_);
  std::vector<std::byte> buf(kPageSize);

  if (header_.first_free_page_id != kInvalidPageId) {
    const page_id_t reused = header_.first_free_page_id;
    SLATE_RETURN_IF_ERROR(ReadPageUnchecked(reused, buf));
    SLATE_RETURN_IF_ERROR(VerifyPage(buf, reused));

    const PageHeader ph = PageHeader::Decode(buf);
    if (ph.page_type != PageType::kFree) {
      return Status::Corruption("free list head page " + std::to_string(reused) +
                                " is of type " + PageTypeName(ph.page_type));
    }
    const page_id_t next = LoadU32(buf.data() + kFreeNextOffset);

    InitializePage(buf, reused, type);
    SLATE_RETURN_IF_ERROR(WritePage(reused, buf));

    header_.first_free_page_id = next;
    allocations_.fetch_add(1, std::memory_order_relaxed);
    free_list_reuses_.fetch_add(1, std::memory_order_relaxed);
    return reused;
  }

  if (header_.page_count >= capacity_pages_) {
    SLATE_RETURN_IF_ERROR(ExtendFileLocked(options_.extend_chunk_pages));
  }

  const page_id_t fresh = header_.page_count;
  InitializePage(buf, fresh, type);
  SLATE_RETURN_IF_ERROR(WritePage(fresh, buf));

  header_.page_count = fresh + 1;
  allocations_.fetch_add(1, std::memory_order_relaxed);
  return fresh;
}

Status DiskManager::EnsurePageCount(page_id_t page_id) {
  if (page_id == kInvalidPageId) return Status::InvalidArgument("invalid page id");
  std::lock_guard lock(alloc_latch_);
  if (page_id < header_.page_count) return Status::Ok();

  while (page_id >= capacity_pages_) {
    SLATE_RETURN_IF_ERROR(ExtendFileLocked(options_.extend_chunk_pages));
  }
  header_.page_count = page_id + 1;
  return Status::Ok();
}

Status DiskManager::DeallocatePage(page_id_t page_id) {
  std::lock_guard lock(alloc_latch_);

  if (page_id == kHeaderPageId || page_id == kHeaderMirrorPageId) {
    return Status::InvalidArgument("refusing to free a database header page");
  }
  if (page_id >= header_.page_count) {
    return Status::OutOfRange("cannot free page " + std::to_string(page_id) +
                              ": beyond the high-water mark");
  }

  std::vector<std::byte> buf(kPageSize);
  SLATE_RETURN_IF_ERROR(ReadPageUnchecked(page_id, buf));
  SLATE_RETURN_IF_ERROR(VerifyPage(buf, page_id));

  if (PageHeader::Decode(buf).page_type == PageType::kFree) {
    // A double free would splice the list into a cycle, which is unbounded
    // corruption. Catch it here where the cause is still obvious.
    return Status::InvalidArgument("page " + std::to_string(page_id) + " is already free");
  }

  InitializePage(buf, page_id, PageType::kFree);
  StoreU32(buf.data() + kFreeNextOffset, header_.first_free_page_id);
  SLATE_RETURN_IF_ERROR(WritePage(page_id, buf));
  SLATE_RETURN_IF_ERROR(file_.Sync(options_.sync_mode));  // link durable before publishing
  syncs_.fetch_add(1, std::memory_order_relaxed);

  header_.first_free_page_id = page_id;
  deallocations_.fetch_add(1, std::memory_order_relaxed);
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// Durability
// ---------------------------------------------------------------------------
Status DiskManager::WriteHeaderLocked() {
  header_.generation += 1;
  const page_id_t slot = DatabaseHeader::SlotFor(header_.generation);

  std::vector<std::byte> buf(kPageSize);
  header_.EncodeToPage(buf);

  SLATE_RETURN_IF_ERROR(file_.WriteAt(static_cast<uint64_t>(slot) * kPageSize, buf));
  writes_.fetch_add(1, std::memory_order_relaxed);
  bytes_written_.fetch_add(kPageSize, std::memory_order_relaxed);
  header_writes_.fetch_add(1, std::memory_order_relaxed);

  SLATE_RETURN_IF_ERROR(file_.Sync(options_.sync_mode));
  syncs_.fetch_add(1, std::memory_order_relaxed);
  return Status::Ok();
}

Status DiskManager::Checkpoint() {
  std::lock_guard lock(alloc_latch_);
  return WriteHeaderLocked();
}

Status DiskManager::Sync() {
  SLATE_RETURN_IF_ERROR(file_.Sync(options_.sync_mode));
  syncs_.fetch_add(1, std::memory_order_relaxed);
  return Status::Ok();
}

Status DiskManager::Close() {
  if (closed_) return Status::Ok();
  {
    std::lock_guard lock(alloc_latch_);
    header_.set_clean_shutdown(clean_on_close_);
    SLATE_RETURN_IF_ERROR(WriteHeaderLocked());
  }
  closed_ = true;
  return file_.Close();
}

// ---------------------------------------------------------------------------
// Accessors
// ---------------------------------------------------------------------------
page_id_t DiskManager::page_count() const {
  std::lock_guard lock(alloc_latch_);
  return header_.page_count;
}

DiskStats DiskManager::stats() const {
  DiskStats s;
  s.reads            = reads_.load(std::memory_order_relaxed);
  s.writes           = writes_.load(std::memory_order_relaxed);
  s.bytes_read       = bytes_read_.load(std::memory_order_relaxed);
  s.bytes_written    = bytes_written_.load(std::memory_order_relaxed);
  s.allocations      = allocations_.load(std::memory_order_relaxed);
  s.deallocations    = deallocations_.load(std::memory_order_relaxed);
  s.extensions       = extensions_.load(std::memory_order_relaxed);
  s.header_writes    = header_writes_.load(std::memory_order_relaxed);
  s.syncs            = syncs_.load(std::memory_order_relaxed);
  s.free_list_reuses = free_list_reuses_.load(std::memory_order_relaxed);
  return s;
}

Result<uint64_t> DiskManager::CountFreeList() const {
  std::lock_guard lock(alloc_latch_);
  std::vector<std::byte> buf(kPageSize);
  uint64_t count = 0;
  page_id_t cursor = header_.first_free_page_id;

  while (cursor != kInvalidPageId) {
    if (cursor >= header_.page_count) {
      return Status::Corruption("free list points at out-of-range page " +
                                std::to_string(cursor));
    }
    SLATE_RETURN_IF_ERROR(ReadPageUnchecked(cursor, buf));
    SLATE_RETURN_IF_ERROR(VerifyPage(buf, cursor));
    if (PageHeader::Decode(buf).page_type != PageType::kFree) {
      return Status::Corruption("free list contains non-free page " + std::to_string(cursor));
    }
    cursor = LoadU32(buf.data() + kFreeNextOffset);
    if (++count > header_.page_count) {
      return Status::Corruption("free list contains a cycle");
    }
  }
  return count;
}

}  // namespace slate
