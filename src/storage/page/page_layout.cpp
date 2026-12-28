#include "page_layout.h"

#include "../../common/crc32c.h"
#include "../../common/macros.h"

#include <algorithm>
#include <string>

namespace slate {

const char* PageTypeName(PageType type) noexcept {
  switch (type) {
    case PageType::kInvalid:        return "invalid";
    case PageType::kDatabaseHeader: return "db-header";
    case PageType::kFree:           return "free";
    case PageType::kHeap:           return "heap";
    case PageType::kBTreeInternal:  return "btree-internal";
    case PageType::kBTreeLeaf:      return "btree-leaf";
    case PageType::kOverflow:       return "overflow";
    case PageType::kFreeSpaceMap:   return "fsm";
    case PageType::kCatalog:        return "catalog";
  }
  return "unknown";
}

bool IsValidPageType(uint16_t raw) noexcept {
  return raw <= static_cast<uint16_t>(PageType::kCatalog);
}

PageHeader PageHeader::Decode(std::span<const std::byte> page) noexcept {
  SLATE_CHECK(page.size() >= kSize, "page buffer smaller than its header");
  const std::byte* p = page.data();
  PageHeader h;
  h.checksum  = LoadU32(p + 0);
  h.page_id   = LoadU32(p + 4);
  h.lsn       = LoadU64(p + 8);
  h.page_type = static_cast<PageType>(LoadU16(p + 16));
  h.flags     = LoadU16(p + 18);
  h.reserved  = LoadU32(p + 20);
  return h;
}

void PageHeader::Encode(std::span<std::byte> page) const noexcept {
  SLATE_CHECK(page.size() >= kSize, "page buffer smaller than its header");
  std::byte* p = page.data();
  StoreU32(p + 0,  checksum);
  StoreU32(p + 4,  page_id);
  StoreU64(p + 8,  lsn);
  StoreU16(p + 16, static_cast<uint16_t>(page_type));
  StoreU16(p + 18, flags);
  StoreU32(p + 20, reserved);
}

uint32_t ComputePageChecksum(std::span<const std::byte> page) noexcept {
  SLATE_CHECK(page.size() > PageHeader::kChecksumCoverStart, "page too small to checksum");
  return Crc32c(0, page.data() + PageHeader::kChecksumCoverStart,
                page.size() - PageHeader::kChecksumCoverStart);
}

void SealPage(std::span<std::byte> page, page_id_t page_id) noexcept {
  SLATE_CHECK(page.size() >= PageHeader::kSize, "page buffer smaller than its header");
  StoreU32(page.data() + 4, page_id);                       // identity first...
  StoreU32(page.data() + 0, ComputePageChecksum(page));     // ...then checksum over it
}

Status VerifyPage(std::span<const std::byte> page, page_id_t expected_id) noexcept {
  SLATE_CHECK(page.size() >= PageHeader::kSize, "page buffer smaller than its header");

  const uint32_t stored = LoadU32(page.data() + 0);
  const uint32_t actual = ComputePageChecksum(page);
  if (stored != actual) {
    return Status::Corruption("checksum mismatch on page " + std::to_string(expected_id) +
                              ": stored=" + std::to_string(stored) +
                              " computed=" + std::to_string(actual));
  }

  const page_id_t stored_id = LoadU32(page.data() + 4);
  if (stored_id != expected_id) {
    // The checksum passed, so these bytes are a valid page -- just the wrong
    // one. That means the storage layer put it in the wrong place.
    return Status::Corruption("misdirected page: requested " + std::to_string(expected_id) +
                              " but the page on disk identifies as " + std::to_string(stored_id));
  }

  const uint16_t raw_type = LoadU16(page.data() + 16);
  if (!IsValidPageType(raw_type)) {
    return Status::Corruption("page " + std::to_string(expected_id) +
                              " has unknown page_type " + std::to_string(raw_type));
  }
  return Status::Ok();
}

void InitializePage(std::span<std::byte> page, page_id_t page_id, PageType type) noexcept {
  std::fill(page.begin(), page.end(), std::byte{0});
  PageHeader h;
  h.page_id = page_id;
  h.lsn = kInvalidLsn;
  h.page_type = type;
  h.Encode(page);
  SealPage(page, page_id);
}

}  // namespace slate
