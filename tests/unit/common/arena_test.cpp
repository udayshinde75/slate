#include "common/arena.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <random>
#include <set>
#include <string>
#include <vector>

namespace slate {
namespace {

TEST(Arena, AllocatesAndAdvances) {
  Arena arena;
  void* a = arena.Allocate(16);
  void* b = arena.Allocate(16);
  ASSERT_NE(a, nullptr);
  ASSERT_NE(b, nullptr);
  EXPECT_NE(a, b);
  EXPECT_GE(arena.BytesUsed(), 32u);
}

TEST(Arena, RespectsAlignment) {
  Arena arena;
  for (size_t align : {1u, 2u, 4u, 8u, 16u, 32u, 64u, 128u}) {
    // Interleave an odd-sized allocation so the cursor is not already aligned.
    arena.Allocate(3, 1);
    void* p = arena.Allocate(24, align);
    EXPECT_EQ(reinterpret_cast<uintptr_t>(p) % align, 0u) << "alignment " << align;
  }
}

TEST(Arena, ZeroSizedAllocationStillReturnsUniquePointer) {
  Arena arena;
  void* a = arena.Allocate(0);
  void* b = arena.Allocate(0);
  EXPECT_NE(a, nullptr);
  EXPECT_NE(a, b);
}

struct Node {
  int value;
  Node* next;
};

TEST(Arena, MakeConstructsInPlace) {
  Arena arena;
  Node* tail = arena.Make<Node>(3, nullptr);
  Node* mid = arena.Make<Node>(2, tail);
  Node* head = arena.Make<Node>(1, mid);
  EXPECT_EQ(head->value, 1);
  EXPECT_EQ(head->next->value, 2);
  EXPECT_EQ(head->next->next->value, 3);
  EXPECT_EQ(head->next->next->next, nullptr);
}

TEST(Arena, MakeArrayValueInitialises) {
  Arena arena;
  auto span = arena.MakeArray<int>(64);
  ASSERT_EQ(span.size(), 64u);
  for (int v : span) EXPECT_EQ(v, 0);
  span[10] = 7;
  EXPECT_EQ(span[10], 7);
  EXPECT_TRUE(arena.MakeArray<int>(0).empty());
}

TEST(Arena, CopyStringIsIndependentOfSource) {
  Arena arena;
  std::string_view copied;
  {
    std::string temp = "identifier_from_the_lexer";
    copied = arena.CopyString(temp);
    EXPECT_EQ(copied, temp);
  }  // temp destroyed
  EXPECT_EQ(copied, "identifier_from_the_lexer");
  EXPECT_TRUE(arena.CopyString("").empty());
}

TEST(Arena, GrowsAcrossBlocks) {
  Arena arena(/*first_block_size=*/128);
  std::vector<void*> pointers;
  for (int i = 0; i < 200; ++i) pointers.push_back(arena.Allocate(64));
  EXPECT_GT(arena.BlockCount(), 1u);
  // No two allocations may overlap.
  std::set<void*> unique(pointers.begin(), pointers.end());
  EXPECT_EQ(unique.size(), pointers.size());
}

TEST(Arena, HandlesAllocationLargerThanBlockSize) {
  Arena arena(/*first_block_size=*/64);
  auto* big = static_cast<std::byte*>(arena.Allocate(1 << 16, 64));
  ASSERT_NE(big, nullptr);
  EXPECT_EQ(reinterpret_cast<uintptr_t>(big) % 64u, 0u);
  // Writable across its whole extent (ASan would catch an overrun here).
  for (size_t i = 0; i < (1u << 16); ++i) big[i] = static_cast<std::byte>(i & 0xFF);
  EXPECT_EQ(big[(1u << 16) - 1], static_cast<std::byte>(0xFF));
}

TEST(Arena, ResetRetainsFirstBlock) {
  Arena arena(/*first_block_size=*/256);
  for (int i = 0; i < 100; ++i) arena.Allocate(64);
  EXPECT_GT(arena.BlockCount(), 1u);

  arena.Reset();
  EXPECT_EQ(arena.BlockCount(), 1u);
  EXPECT_EQ(arena.BytesUsed(), 0u);

  void* p = arena.Allocate(32);
  EXPECT_NE(p, nullptr);
}

TEST(Arena, ResetOnEmptyArenaIsSafe) {
  Arena arena;
  arena.Reset();
  EXPECT_EQ(arena.BytesUsed(), 0u);
  EXPECT_NE(arena.Allocate(8), nullptr);
}

TEST(Arena, IsMovable) {
  Arena a(256);
  auto text = a.CopyString("survives the move");
  Arena b = std::move(a);
  EXPECT_EQ(text, "survives the move");
  EXPECT_NE(b.Allocate(16), nullptr);
}

// Randomised: allocations must never overlap and must always be aligned.
TEST(Arena, RandomisedNoOverlapNoMisalignment) {
  std::mt19937_64 rng(20260729);
  Arena arena(512);
  struct Region { uintptr_t begin, end; };
  std::vector<Region> regions;

  for (int i = 0; i < 5000; ++i) {
    const size_t align = size_t{1} << (rng() % 7);       // 1..64
    const size_t size = 1 + (rng() % 300);
    auto* p = static_cast<std::byte*>(arena.Allocate(size, align));
    const auto addr = reinterpret_cast<uintptr_t>(p);
    ASSERT_EQ(addr % align, 0u) << "misaligned at iteration " << i;
    std::memset(p, 0xAB, size);                           // ASan guards the bounds
    regions.push_back({addr, addr + size});
  }

  std::sort(regions.begin(), regions.end(),
            [](const Region& a, const Region& b) { return a.begin < b.begin; });
  for (size_t i = 1; i < regions.size(); ++i) {
    ASSERT_GE(regions[i].begin, regions[i - 1].end)
        << "regions " << i - 1 << " and " << i << " overlap";
  }
}

}  // namespace
}  // namespace slate
