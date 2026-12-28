// On-disk page header and little-endian codec helpers.
//
// Every on-disk structure in slate is encoded field-by-field through these
// helpers rather than by reinterpret_cast'ing a struct over the buffer. That
// costs nothing (the compiler folds a 4-byte memcpy into a single load) and
// buys three things that matter for a storage engine:
//
//   * no alignment assumptions -- a page buffer may start anywhere
//   * no struct-padding surprises -- the layout is what the spec says
//   * no strict-aliasing UB, which sanitizers would otherwise be entitled to
//     flag and which is genuinely undefined before C++23's
//     std::start_lifetime_as
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include <cstdint>
#include <cstring>
#include <span>

namespace slate {

// ---------------------------------------------------------------------------
// Little-endian scalar codec
// ---------------------------------------------------------------------------
inline uint16_t LoadU16(const std::byte* p) noexcept {
  uint16_t v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}
inline uint32_t LoadU32(const std::byte* p) noexcept {
  uint32_t v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}
inline uint64_t LoadU64(const std::byte* p) noexcept {
  uint64_t v;
  std::memcpy(&v, p, sizeof(v));
  return v;
}
inline void StoreU16(std::byte* p, uint16_t v) noexcept { std::memcpy(p, &v, sizeof(v)); }
inline void StoreU32(std::byte* p, uint32_t v) noexcept { std::memcpy(p, &v, sizeof(v)); }
inline void StoreU64(std::byte* p, uint64_t v) noexcept { std::memcpy(p, &v, sizeof(v)); }

// ---------------------------------------------------------------------------
// Page types
// ---------------------------------------------------------------------------
enum class PageType : uint16_t {
  kInvalid       = 0,
  kDatabaseHeader= 1,
  kFree          = 2,   // on the free list
  kHeap          = 3,   // slotted page holding tuples          (phase 3)
  kBTreeInternal = 4,   // (phase 5)
  kBTreeLeaf     = 5,   // (phase 5)
  kOverflow      = 6,   // large value chain                    (phase 3)
  kFreeSpaceMap  = 7,   // (phase 3)
  kCatalog       = 8,   // (phase 4)
};

const char* PageTypeName(PageType type) noexcept;
bool IsValidPageType(uint16_t raw) noexcept;

// ---------------------------------------------------------------------------
// Common page header: the first 24 bytes of every page except the database
// header pages.
//
//   0  4  checksum   CRC32C over bytes [4, page_size)
//   4  4  page_id    self-identification
//   8  8  lsn        last log record that modified this page   (phase 6)
//  16  2  page_type
//  18  2  flags
//  20  4  reserved
//
// page_id is stored *inside* the page on purpose. If a firmware or driver bug
// writes page 500's bytes at page 700's offset, the checksum will not catch it
// -- the data is internally consistent, just in the wrong place. Comparing the
// stored id against the one that was requested does catch it. Four bytes for a
// class of corruption that otherwise silently returns wrong query results.
// ---------------------------------------------------------------------------
struct PageHeader {
  static constexpr size_t kSize = 24;
  static constexpr size_t kChecksumOffset = 0;
  static constexpr size_t kChecksumCoverStart = 4;  // checksum never covers itself

  uint32_t  checksum = 0;
  page_id_t page_id  = kInvalidPageId;
  lsn_t     lsn      = kInvalidLsn;
  PageType  page_type = PageType::kInvalid;
  uint16_t  flags    = 0;
  uint32_t  reserved = 0;

  static PageHeader Decode(std::span<const std::byte> page) noexcept;
  void Encode(std::span<std::byte> page) const noexcept;
};

// ---------------------------------------------------------------------------
// Checksumming
// ---------------------------------------------------------------------------

// Compute the CRC32C a page *should* carry, over [4, size).
uint32_t ComputePageChecksum(std::span<const std::byte> page) noexcept;

// Stamp identity and checksum into a page immediately before writing it.
// Both are stamped here rather than trusted from the caller, so the stored
// page_id is guaranteed to reflect where the page was actually written --
// which is what makes the misdirected-write check meaningful.
void SealPage(std::span<std::byte> page, page_id_t page_id) noexcept;

// Verify a page just read from disk. Checks, in order:
//   1. checksum matches  -> bit rot, torn write
//   2. stored page_id matches the requested one -> misdirected write
//   3. page_type is a value we know -> garbage
Status VerifyPage(std::span<const std::byte> page, page_id_t expected_id) noexcept;

// Zero a buffer and write a valid header. Used when extending the file, so the
// invariant "every page below page_count reads back cleanly" holds from the
// moment the space exists.
void InitializePage(std::span<std::byte> page, page_id_t page_id, PageType type) noexcept;

}  // namespace slate
