// The database header, stored twice: page 0 and page 1.
//
// A torn write to the header is an unopenable database, so the header is
// mirrored across two pages, each carrying a monotonically increasing
// `generation`. Writes alternate slots (slot = generation & 1), so the slot
// being overwritten is always the older one. On open, the valid header with
// the highest generation wins. At most one slot can be mid-write at any
// instant, so a valid header always survives.
//
// The header pages carry the ordinary 24-byte PageHeader, so checksum
// verification, misdirected-write detection and slate-dump all work on them
// with no special cases. Database fields begin at offset 24.
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include <array>
#include <cstdint>
#include <span>
#include <string_view>

namespace slate {

inline constexpr std::string_view kMagic = "SLATE_DB_FMT";
// 3 adds DECIMAL, constraints and views. Engine::Open turns a version 2 file into
// a version 3 one; older builds then refuse it, since they would not enforce what
// it declares.
inline constexpr uint32_t kFormatVersion = 3;
inline constexpr uint32_t kOldestReadableVersion = 2;

enum class ChecksumAlgo : uint32_t { kNone = 0, kCrc32c = 1 };

enum DatabaseFlags : uint32_t {
  kFlagCleanShutdown = 1u << 0,  // clear => recovery must run on open
};

struct DatabaseHeader {
  // Offsets are from the start of the page; the first 24 bytes are PageHeader.
  static constexpr size_t kBodyOffset = 24;

  std::array<std::byte, 16> uuid{};
  uint64_t  generation           = 0;
  uint64_t  creation_unix_nanos  = 0;
  uint32_t  format_version       = kFormatVersion;
  uint32_t  page_size            = kPageSize;
  ChecksumAlgo checksum_algo     = ChecksumAlgo::kCrc32c;
  uint32_t  flags                = 0;
  page_id_t catalog_root_page_id = kInvalidPageId;  // phase 4
  page_id_t fsm_root_page_id     = kInvalidPageId;  // phase 3
  page_id_t first_free_page_id   = kInvalidPageId;  // head of the free list
  page_id_t page_count           = 0;               // high-water mark
  lsn_t     last_checkpoint_lsn  = kInvalidLsn;     // where the log stood; see Engine::Open
  txn_id_t  next_txn_id          = 1;               // phase 8

  [[nodiscard]] bool clean_shutdown() const noexcept {
    return (flags & kFlagCleanShutdown) != 0;
  }
  void set_clean_shutdown(bool v) noexcept {
    flags = v ? (flags | kFlagCleanShutdown) : (flags & ~kFlagCleanShutdown);
  }

  // Which of the two header pages a given generation is written to.
  [[nodiscard]] static page_id_t SlotFor(uint64_t generation) noexcept {
    return (generation & 1u) ? kHeaderMirrorPageId : kHeaderPageId;
  }

  // Serialize into a full, zeroed page buffer, including PageHeader and seal.
  void EncodeToPage(std::span<std::byte> page) const noexcept;

  // Parse a header page whose checksum and page id have already been verified.
  // Returns kCorruption for a bad magic, an unsupported version, or a page
  // size that disagrees with this build.
  static Result<DatabaseHeader> DecodeFromPage(std::span<const std::byte> page);

  static std::array<std::byte, 16> GenerateUuid();
};

}  // namespace slate
