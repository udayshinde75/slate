// CRC-32C (Castagnoli, polynomial 0x1EDC6F41 / reflected 0x82F63B78).
//
// Every page and every log record carries one of these, so it is verified on
// every read and computed on every write. Both target architectures have a
// hardware instruction for it (SSE4.2 on x86-64, the CRC extension on ARMv8,
// which is baseline on Apple Silicon), making it effectively free relative to
// the I/O it protects.
//
// A scalar slice-by-8 implementation is always compiled and is the reference
// the hardware paths are tested against.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace slate {

// Which implementation the runtime dispatcher selected. Exposed so tests can
// assert the hardware path was actually taken, and so the CLI can report it.
enum class Crc32cImpl { kScalar, kSse42, kArmCrc };

Crc32cImpl Crc32cActiveImpl() noexcept;
const char* Crc32cImplName(Crc32cImpl impl) noexcept;

// Incremental interface: pass the previous result back in as `crc` to continue
// a running checksum over discontiguous buffers. Start with 0.
uint32_t Crc32c(uint32_t crc, const void* data, size_t length) noexcept;

inline uint32_t Crc32c(std::span<const std::byte> data) noexcept {
  return Crc32c(0, data.data(), data.size());
}
inline uint32_t Crc32c(std::string_view s) noexcept {
  return Crc32c(0, s.data(), s.size());
}

// Always-scalar variant, for differential testing against the dispatched one.
uint32_t Crc32cScalar(uint32_t crc, const void* data, size_t length) noexcept;

}  // namespace slate
