#include "database_header.h"

#include "../page/page_layout.h"

#include <chrono>
#include <cstring>
#include <random>
#include <string>

namespace slate {
namespace {

// Field offsets within the page, from kBodyOffset.
constexpr size_t kOffMagic       = 24;   // 16 bytes
constexpr size_t kOffVersion     = 40;
constexpr size_t kOffPageSize    = 44;
constexpr size_t kOffUuid        = 48;   // 16 bytes
constexpr size_t kOffCreated     = 64;
constexpr size_t kOffGeneration  = 72;
constexpr size_t kOffChecksumAlgo= 80;
constexpr size_t kOffFlags       = 84;
constexpr size_t kOffCatalogRoot = 88;
constexpr size_t kOffFsmRoot     = 92;
constexpr size_t kOffFirstFree   = 96;
constexpr size_t kOffPageCount   = 100;
constexpr size_t kOffCheckpoint  = 104;
constexpr size_t kOffNextTxn     = 112;
constexpr size_t kHeaderEnd      = 120;  // everything above is reserved, zeroed

static_assert(kHeaderEnd < kPageSize, "database header does not fit in a page");

}  // namespace

std::array<std::byte, 16> DatabaseHeader::GenerateUuid() {
  std::random_device rd;
  std::mt19937_64 rng(
      (static_cast<uint64_t>(rd()) << 32) ^ rd() ^
      static_cast<uint64_t>(
          std::chrono::steady_clock::now().time_since_epoch().count()));
  std::array<std::byte, 16> out{};
  for (size_t i = 0; i < 16; i += 8) {
    const uint64_t v = rng();
    std::memcpy(out.data() + i, &v, 8);
  }
  return out;
}

void DatabaseHeader::EncodeToPage(std::span<std::byte> page) const noexcept {
  const page_id_t slot = SlotFor(generation);
  InitializePage(page, slot, PageType::kDatabaseHeader);

  std::byte* p = page.data();
  std::memcpy(p + kOffMagic, kMagic.data(), kMagic.size());
  StoreU32(p + kOffVersion,      format_version);
  StoreU32(p + kOffPageSize,     page_size);
  std::memcpy(p + kOffUuid, uuid.data(), uuid.size());
  StoreU64(p + kOffCreated,      creation_unix_nanos);
  StoreU64(p + kOffGeneration,   generation);
  StoreU32(p + kOffChecksumAlgo, static_cast<uint32_t>(checksum_algo));
  StoreU32(p + kOffFlags,        flags);
  StoreU32(p + kOffCatalogRoot,  catalog_root_page_id);
  StoreU32(p + kOffFsmRoot,      fsm_root_page_id);
  StoreU32(p + kOffFirstFree,    first_free_page_id);
  StoreU32(p + kOffPageCount,    page_count);
  StoreU64(p + kOffCheckpoint,   last_checkpoint_lsn);
  StoreU64(p + kOffNextTxn,      next_txn_id);

  SealPage(page, slot);  // re-seal: InitializePage sealed an empty body
}

Result<DatabaseHeader> DatabaseHeader::DecodeFromPage(std::span<const std::byte> page) {
  const std::byte* p = page.data();

  if (std::memcmp(p + kOffMagic, kMagic.data(), kMagic.size()) != 0) {
    return Status::Corruption("not a slate database: magic number mismatch");
  }

  DatabaseHeader h;
  h.format_version = LoadU32(p + kOffVersion);
  if (h.format_version < kOldestReadableVersion || h.format_version > kFormatVersion) {
    return Status::Corruption("unsupported format version " +
                              std::to_string(h.format_version) + "; this build reads versions " +
                              std::to_string(kOldestReadableVersion) + " to " +
                              std::to_string(kFormatVersion));
  }

  h.page_size = LoadU32(p + kOffPageSize);
  if (h.page_size != kPageSize) {
    // The file's page size is authoritative, but this build is compiled for a
    // fixed one. Refuse rather than misread every subsequent page.
    return Status::Corruption("database was created with page size " +
                              std::to_string(h.page_size) + " but this build uses " +
                              std::to_string(kPageSize));
  }

  std::memcpy(h.uuid.data(), p + kOffUuid, h.uuid.size());
  h.creation_unix_nanos  = LoadU64(p + kOffCreated);
  h.generation           = LoadU64(p + kOffGeneration);
  h.checksum_algo        = static_cast<ChecksumAlgo>(LoadU32(p + kOffChecksumAlgo));
  h.flags                = LoadU32(p + kOffFlags);
  h.catalog_root_page_id = LoadU32(p + kOffCatalogRoot);
  h.fsm_root_page_id     = LoadU32(p + kOffFsmRoot);
  h.first_free_page_id   = LoadU32(p + kOffFirstFree);
  h.page_count           = LoadU32(p + kOffPageCount);
  h.last_checkpoint_lsn  = LoadU64(p + kOffCheckpoint);
  h.next_txn_id          = LoadU64(p + kOffNextTxn);

  if (h.page_count < 2) {
    return Status::Corruption("page_count " + std::to_string(h.page_count) +
                              " is below the two reserved header pages");
  }
  return h;
}

}  // namespace slate
