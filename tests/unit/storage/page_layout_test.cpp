#include "storage/page/page_layout.h"

#include <gtest/gtest.h>

#include <random>
#include <vector>

namespace slate {
namespace {

std::vector<std::byte> MakePage() { return std::vector<std::byte>(kPageSize); }

TEST(PageHeader, RoundTripsEveryField) {
  auto page = MakePage();
  PageHeader in;
  in.checksum = 0xDEADBEEF;
  in.page_id = 12345;
  in.lsn = 0x0123456789ABCDEFull;
  in.page_type = PageType::kBTreeLeaf;
  in.flags = 0xBEEF;
  in.reserved = 0x11223344;
  in.Encode(page);

  const PageHeader out = PageHeader::Decode(page);
  EXPECT_EQ(out.checksum, in.checksum);
  EXPECT_EQ(out.page_id, in.page_id);
  EXPECT_EQ(out.lsn, in.lsn);
  EXPECT_EQ(out.page_type, in.page_type);
  EXPECT_EQ(out.flags, in.flags);
  EXPECT_EQ(out.reserved, in.reserved);
}

// The header must occupy exactly the bytes the format spec claims, or every
// page in every existing database file becomes unreadable on the next release.
TEST(PageHeader, OccupiesExactlyTwentyFourBytes) {
  auto page = MakePage();
  PageHeader h;
  h.checksum = 0xFFFFFFFF; h.page_id = 0xFFFFFFFF; h.lsn = ~0ull;
  h.page_type = static_cast<PageType>(0xFFFF); h.flags = 0xFFFF; h.reserved = 0xFFFFFFFF;
  h.Encode(page);
  for (size_t i = PageHeader::kSize; i < page.size(); ++i) {
    ASSERT_EQ(page[i], std::byte{0}) << "header wrote past byte 24 at offset " << i;
  }
}

TEST(PageLayout, InitializeProducesAVerifiablePage) {
  auto page = MakePage();
  InitializePage(page, 42, PageType::kHeap);
  EXPECT_TRUE(VerifyPage(page, 42).ok());

  const PageHeader h = PageHeader::Decode(page);
  EXPECT_EQ(h.page_id, 42u);
  EXPECT_EQ(h.page_type, PageType::kHeap);
  EXPECT_EQ(h.lsn, kInvalidLsn);
}

TEST(PageLayout, SealMakesAnArbitraryBufferVerifiable) {
  auto page = MakePage();
  std::mt19937_64 rng(4);
  for (auto& b : page) b = static_cast<std::byte>(rng());
  // Force a known-good page type so only the checksum path is under test.
  StoreU16(page.data() + 16, static_cast<uint16_t>(PageType::kHeap));
  SealPage(page, 7);
  EXPECT_TRUE(VerifyPage(page, 7).ok());
}

TEST(PageLayout, ChecksumDoesNotCoverItself) {
  auto page = MakePage();
  InitializePage(page, 3, PageType::kHeap);
  const uint32_t first = ComputePageChecksum(page);
  StoreU32(page.data() + 0, 0);          // scribble on the checksum field
  EXPECT_EQ(ComputePageChecksum(page), first);
}

// --- the three corruption classes VerifyPage exists to catch ---------------

TEST(VerifyPage, DetectsBitRotAnywhereInThePage) {
  auto page = MakePage();
  InitializePage(page, 9, PageType::kHeap);
  ASSERT_TRUE(VerifyPage(page, 9).ok());

  for (size_t offset : {4u, 100u, 4096u, kPageSize - 1}) {
    page[offset] ^= std::byte{0x01};
    const Status s = VerifyPage(page, 9);
    EXPECT_FALSE(s.ok()) << "undetected flip at offset " << offset;
    EXPECT_EQ(s.code(), StatusCode::kCorruption);
    page[offset] ^= std::byte{0x01};
  }
  EXPECT_TRUE(VerifyPage(page, 9).ok());
}

// A page written to the wrong offset is internally consistent -- its checksum
// passes. Only the stored page id catches it.
TEST(VerifyPage, DetectsMisdirectedWrite) {
  auto page = MakePage();
  InitializePage(page, 500, PageType::kHeap);
  ASSERT_TRUE(VerifyPage(page, 500).ok());

  const Status s = VerifyPage(page, 700);
  ASSERT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kCorruption);
  EXPECT_NE(s.message().find("misdirected"), std::string_view::npos);
}

TEST(VerifyPage, DetectsUnknownPageType) {
  auto page = MakePage();
  InitializePage(page, 1, PageType::kHeap);
  StoreU16(page.data() + 16, 9999);
  SealPage(page, 1);  // re-seal so the checksum is valid and only type is wrong
  const Status s = VerifyPage(page, 1);
  ASSERT_FALSE(s.ok());
  EXPECT_NE(s.message().find("page_type"), std::string_view::npos);
}

TEST(VerifyPage, DetectsAWhollyZeroedPage) {
  auto page = MakePage();  // all zeros: checksum field says 0, real CRC is not 0
  EXPECT_FALSE(VerifyPage(page, 0).ok());
}

TEST(PageTypeNames, EveryTypeHasAName) {
  for (uint16_t i = 0; i <= static_cast<uint16_t>(PageType::kCatalog); ++i) {
    EXPECT_STRNE(PageTypeName(static_cast<PageType>(i)), "unknown") << "type " << i;
    EXPECT_TRUE(IsValidPageType(i));
  }
  EXPECT_FALSE(IsValidPageType(static_cast<uint16_t>(PageType::kCatalog) + 1));
}

TEST(EndianCodec, RoundTripsAtUnalignedOffsets) {
  std::vector<std::byte> buf(64);
  for (size_t off = 0; off < 8; ++off) {
    StoreU16(buf.data() + off, 0xABCD);
    EXPECT_EQ(LoadU16(buf.data() + off), 0xABCDu);
    StoreU32(buf.data() + off, 0x12345678);
    EXPECT_EQ(LoadU32(buf.data() + off), 0x12345678u);
    StoreU64(buf.data() + off, 0x0123456789ABCDEFull);
    EXPECT_EQ(LoadU64(buf.data() + off), 0x0123456789ABCDEFull);
  }
}

}  // namespace
}  // namespace slate
