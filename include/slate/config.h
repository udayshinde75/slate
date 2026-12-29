// Compile-time configuration, platform contract, and fundamental type aliases.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>

namespace slate {

// The one place the version is written: CMakeLists.txt reads it from here.
inline constexpr int kVersionMajor = 1;
inline constexpr int kVersionMinor = 1;
inline constexpr int kVersionPatch = 0;

// ---------------------------------------------------------------------------
// Page geometry
//
// 8 KiB, matching PostgreSQL: good B-tree fanout, and two database pages tile
// a 4 KiB filesystem block cleanly. The size is a single CMake variable.
// ---------------------------------------------------------------------------
#ifndef SLATE_PAGE_SIZE
#define SLATE_PAGE_SIZE 8192
#endif

inline constexpr uint32_t kPageSize = SLATE_PAGE_SIZE;
static_assert(std::has_single_bit(kPageSize), "page size must be a power of two");
static_assert(kPageSize >= 512 && kPageSize <= 65536, "page size out of supported range");

// The host VM page. Buffer pool slabs are aligned to this so a database page
// never straddles two VM pages and O_DIRECT alignment rules are met.
inline constexpr size_t kVmPageSize = 4096;
static_assert(kVmPageSize >= kPageSize || kPageSize % kVmPageSize == 0,
              "database pages must tile the VM page cleanly");

// ---------------------------------------------------------------------------
// Cache line, for padding against false sharing.
// ---------------------------------------------------------------------------
inline constexpr size_t kCacheLineSize = 64;

static_assert(std::endian::native == std::endian::little,
              "slate's on-disk format is little-endian");

// ---------------------------------------------------------------------------
// Identifier types: plain integers, trivially copyable, exactly the width the
// on-disk format specifies.
// ---------------------------------------------------------------------------
using page_id_t   = uint32_t;
using slot_id_t   = uint16_t;
using frame_id_t  = uint32_t;
using txn_id_t    = uint64_t;
using lsn_t       = uint64_t;
using table_oid_t = uint32_t;
using index_oid_t = uint32_t;
using column_id_t = uint16_t;

inline constexpr page_id_t   kInvalidPageId   = 0xFFFFFFFFu;
inline constexpr frame_id_t  kInvalidFrameId  = 0xFFFFFFFFu;
inline constexpr txn_id_t    kInvalidTxnId    = 0;
inline constexpr lsn_t       kInvalidLsn      = 0;
inline constexpr table_oid_t kInvalidTableOid = 0xFFFFFFFFu;

inline constexpr page_id_t kHeaderPageId       = 0;
inline constexpr page_id_t kHeaderMirrorPageId = 1;

// 32-bit page ids at 8 KiB gives a 32 TiB maximum database. A documented limit,
// not an accident.
inline constexpr uint64_t kMaxDatabaseBytes =
    static_cast<uint64_t>(kInvalidPageId) * kPageSize;

// Grow the data file in chunks rather than a page at a time: fewer syscalls,
// far less filesystem fragmentation, genuinely sequential scans.
inline constexpr uint32_t kFileExtendChunkPages = 64;

}  // namespace slate
