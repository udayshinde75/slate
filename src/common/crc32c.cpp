#include "crc32c.h"

#include <array>
#include <cstring>

// aarch64 hardware CRC. Not the primary target, but kept because it costs
// nothing when absent and is exactly what an ARM Linux port would need. Gating
// on the feature macro rather than a target attribute is deliberate: the
// attribute's spelling differs between GCC and Clang on aarch64.
#if defined(__aarch64__) && defined(__ARM_FEATURE_CRC32)
#define SLATE_ARM_CRC 1
#include <arm_acle.h>
#endif

// The primary path: SSE4.2 CRC32, runtime-dispatched.
#if defined(__x86_64__) || defined(_M_X64)
#define SLATE_X86 1
#include <nmmintrin.h>
#endif

namespace slate {
namespace {

constexpr uint32_t kPoly = 0x82F63B78u;  // reflected Castagnoli

// Slice-by-8 tables, built at compile time.
constexpr auto MakeTables() {
  std::array<std::array<uint32_t, 256>, 8> t{};
  for (uint32_t i = 0; i < 256; ++i) {
    uint32_t c = i;
    for (int k = 0; k < 8; ++k) {
      c = (c & 1u) ? ((c >> 1) ^ kPoly) : (c >> 1);
    }
    t[0][i] = c;
  }
  for (uint32_t i = 0; i < 256; ++i) {
    uint32_t c = t[0][i];
    for (int j = 1; j < 8; ++j) {
      c = t[0][c & 0xFFu] ^ (c >> 8);
      t[static_cast<size_t>(j)][i] = c;
    }
  }
  return t;
}

constexpr auto kTables = MakeTables();

#if defined(SLATE_X86)
__attribute__((target("sse4.2"))) uint32_t Crc32cSse42(uint32_t crc, const uint8_t* p,
                                                       size_t len) noexcept {
  uint64_t acc = crc;
  while (len >= 8) {
    uint64_t chunk;
    std::memcpy(&chunk, p, 8);
    acc = _mm_crc32_u64(acc, chunk);
    p += 8;
    len -= 8;
  }
  auto acc32 = static_cast<uint32_t>(acc);
  while (len-- > 0) {
    acc32 = _mm_crc32_u8(acc32, *p++);
  }
  return acc32;
}
#endif

#if defined(SLATE_ARM_CRC)
uint32_t Crc32cArm(uint32_t crc, const uint8_t* p, size_t len) noexcept {
  while (len >= 8) {
    uint64_t chunk;
    std::memcpy(&chunk, p, 8);
    crc = __crc32cd(crc, chunk);
    p += 8;
    len -= 8;
  }
  while (len-- > 0) {
    crc = __crc32cb(crc, *p++);
  }
  return crc;
}
#endif

Crc32cImpl DetectImpl() noexcept {
#if defined(SLATE_ARM_CRC)
  return Crc32cImpl::kArmCrc;
#elif defined(SLATE_X86)
  return __builtin_cpu_supports("sse4.2") ? Crc32cImpl::kSse42 : Crc32cImpl::kScalar;
#else
  return Crc32cImpl::kScalar;
#endif
}

const Crc32cImpl kActiveImpl = DetectImpl();

}  // namespace

uint32_t Crc32cScalar(uint32_t crc, const void* data, size_t length) noexcept {
  const auto* p = static_cast<const uint8_t*>(data);
  crc = ~crc;
  while (length >= 8) {
    uint64_t chunk;
    std::memcpy(&chunk, p, 8);
    chunk ^= crc;
    crc = kTables[7][(chunk >> 0) & 0xFFu] ^ kTables[6][(chunk >> 8) & 0xFFu] ^
          kTables[5][(chunk >> 16) & 0xFFu] ^ kTables[4][(chunk >> 24) & 0xFFu] ^
          kTables[3][(chunk >> 32) & 0xFFu] ^ kTables[2][(chunk >> 40) & 0xFFu] ^
          kTables[1][(chunk >> 48) & 0xFFu] ^ kTables[0][(chunk >> 56) & 0xFFu];
    p += 8;
    length -= 8;
  }
  while (length-- > 0) {
    crc = kTables[0][(crc ^ *p++) & 0xFFu] ^ (crc >> 8);
  }
  return ~crc;
}

uint32_t Crc32c(uint32_t crc, const void* data, size_t length) noexcept {
  const auto* p = static_cast<const uint8_t*>(data);
  switch (kActiveImpl) {
#if defined(SLATE_ARM_CRC)
    case Crc32cImpl::kArmCrc:
      return ~Crc32cArm(~crc, p, length);
#endif
#if defined(SLATE_X86)
    case Crc32cImpl::kSse42:
      return ~Crc32cSse42(~crc, p, length);
#endif
    default:
      return Crc32cScalar(crc, p, length);
  }
}

Crc32cImpl Crc32cActiveImpl() noexcept { return kActiveImpl; }

const char* Crc32cImplName(Crc32cImpl impl) noexcept {
  switch (impl) {
    case Crc32cImpl::kScalar: return "scalar (slice-by-8)";
    case Crc32cImpl::kSse42:  return "x86 SSE4.2";
    case Crc32cImpl::kArmCrc: return "ARMv8 CRC";
  }
  return "unknown";
}

}  // namespace slate
