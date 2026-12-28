#include "common/crc32c.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace slate {
namespace {

// RFC 3720 (iSCSI) appendix B CRC-32C test vectors, plus the standard
// "123456789" check value. These pin the polynomial, the bit reflection and
// the pre/post inversion -- all four of which are easy to get subtly wrong.
TEST(Crc32c, KnownVectors) {
  std::array<uint8_t, 32> zeros{};
  zeros.fill(0x00);
  EXPECT_EQ(Crc32c(0, zeros.data(), zeros.size()), 0x8A9136AAu);

  std::array<uint8_t, 32> ones{};
  ones.fill(0xFF);
  EXPECT_EQ(Crc32c(0, ones.data(), ones.size()), 0x62A8AB43u);

  std::array<uint8_t, 32> ascending{};
  for (size_t i = 0; i < ascending.size(); ++i) ascending[i] = static_cast<uint8_t>(i);
  EXPECT_EQ(Crc32c(0, ascending.data(), ascending.size()), 0x46DD794Eu);

  std::array<uint8_t, 32> descending{};
  for (size_t i = 0; i < descending.size(); ++i) {
    descending[i] = static_cast<uint8_t>(31 - i);
  }
  EXPECT_EQ(Crc32c(0, descending.data(), descending.size()), 0x113FDB5Cu);

  EXPECT_EQ(Crc32c(std::string_view{"123456789"}), 0xE3069283u);
}

TEST(Crc32c, EmptyInputIsZero) {
  EXPECT_EQ(Crc32c(0, nullptr, 0), 0u);
  EXPECT_EQ(Crc32c(std::string_view{""}), 0u);
}

// The property that actually matters day to day: whichever hardware path the
// dispatcher picked must agree with the scalar reference on every input. This
// is what makes the SIMD/hardware paths safe to trust.
TEST(Crc32c, HardwarePathAgreesWithScalarReference) {
  std::mt19937_64 rng(20260729);
  std::vector<uint8_t> buf(4096);
  for (auto& b : buf) b = static_cast<uint8_t>(rng());

  // Every length from 0..300 exercises the tail handling of both paths,
  // then a few large sizes exercise the 8-byte main loop.
  for (size_t len = 0; len <= 300; ++len) {
    EXPECT_EQ(Crc32c(0, buf.data(), len), Crc32cScalar(0, buf.data(), len))
        << "mismatch at length " << len;
  }
  for (size_t len : {1000u, 2048u, 4095u, 4096u}) {
    EXPECT_EQ(Crc32c(0, buf.data(), len), Crc32cScalar(0, buf.data(), len))
        << "mismatch at length " << len;
  }

  // Unaligned starts: hardware paths often assume alignment they should not.
  for (size_t offset = 1; offset < 8; ++offset) {
    EXPECT_EQ(Crc32c(0, buf.data() + offset, 1024),
              Crc32cScalar(0, buf.data() + offset, 1024))
        << "mismatch at offset " << offset;
  }
}

// Chunked computation must equal the one-shot computation, or streaming a page
// through a scatter/gather write would produce a different checksum than
// verifying it on read.
TEST(Crc32c, IncrementalEqualsOneShot) {
  std::mt19937_64 rng(7);
  std::vector<uint8_t> buf(1777);
  for (auto& b : buf) b = static_cast<uint8_t>(rng());

  const uint32_t one_shot = Crc32c(0, buf.data(), buf.size());

  for (size_t chunk : {1u, 3u, 7u, 8u, 64u, 512u}) {
    uint32_t crc = 0;
    for (size_t i = 0; i < buf.size(); i += chunk) {
      crc = Crc32c(crc, buf.data() + i, std::min(chunk, buf.size() - i));
    }
    EXPECT_EQ(crc, one_shot) << "chunk size " << chunk;
  }
}

// The reason the checksum exists: a single flipped bit anywhere must change it.
TEST(Crc32c, DetectsEverySingleBitFlipInAPage) {
  std::vector<uint8_t> page(8192);
  std::mt19937_64 rng(99);
  for (auto& b : page) b = static_cast<uint8_t>(rng());
  const uint32_t original = Crc32c(0, page.data(), page.size());

  // Sampling every 37th byte keeps the test fast while covering the buffer.
  for (size_t byte = 0; byte < page.size(); byte += 37) {
    for (int bit = 0; bit < 8; ++bit) {
      page[byte] ^= static_cast<uint8_t>(1u << bit);
      EXPECT_NE(Crc32c(0, page.data(), page.size()), original)
          << "undetected flip at byte " << byte << " bit " << bit;
      page[byte] ^= static_cast<uint8_t>(1u << bit);
    }
  }
}

TEST(Crc32c, ReportsWhichImplementationIsActive) {
  const auto impl = Crc32cActiveImpl();
  const char* name = Crc32cImplName(impl);
  ASSERT_NE(name, nullptr);
  EXPECT_STRNE(name, "unknown");
  std::printf("[ crc32c ] active implementation: %s\n", name);
}

}  // namespace
}  // namespace slate
