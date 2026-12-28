#include "index/key_codec.h"

#include <gtest/gtest.h>

#include <cmath>
#include <limits>
#include <random>
#include <string>
#include <vector>

namespace slate {
namespace {

std::vector<std::byte> Enc(const KeySchema& schema, const std::vector<Value>& values) {
  auto out = EncodeKey(schema, values);
  EXPECT_TRUE(out.ok()) << out.status().ToString();
  return out.ok() ? std::move(out).value() : std::vector<std::byte>{};
}

int Sign(int x) { return x < 0 ? -1 : (x > 0 ? 1 : 0); }

KeySchema Codec(std::vector<KeyColumn> cols) {
  auto c = KeySchema::Create(std::move(cols));
  EXPECT_TRUE(c.ok()) << c.status().ToString();
  return std::move(c).value();
}

// ===========================================================================
// THE property. Everything else in the index layer rests on it: if byte order
// equals SQL order, the tree can be a memcmp map and needs no type knowledge.
// ===========================================================================
template <typename Gen>
void CheckOrderPreserved(TypeId type, Gen gen, int trials = 20000) {
  for (bool descending : {false, true}) {
    const KeySchema codec = Codec({KeyColumn{0, type, descending ? SortOrder::kDescending : SortOrder::kAscending, NullOrder::kNullsFirst}});
    std::mt19937_64 rng(20260729);
    for (int i = 0; i < trials; ++i) {
      const Value a = gen(rng);
      const Value b = gen(rng);
      const auto ea = Enc(codec, {a});
      const auto eb = Enc(codec, {b});

      const int bytes = Sign(CompareKeys(ea, eb));
      auto sql = a.Compare(b);

      if (!sql.has_value()) {
        // At least one side is NULL (or NaN). SQL says UNKNOWN; the encoding
        // must still be deterministic and total, which memcmp guarantees.
        ASSERT_TRUE(a.IsNull() || b.IsNull() || std::isnan(a.GetDouble().value_or(0.0)) ||
                    std::isnan(b.GetDouble().value_or(0.0)))
            << "unexpected UNKNOWN comparison";
        continue;
      }
      const int expected = descending ? -Sign(sql.value()) : Sign(sql.value());
      ASSERT_EQ(bytes, expected)
          << (descending ? "DESC" : "ASC") << " " << TypeName(type) << ": " << a.ToString()
          << " vs " << b.ToString() << " -> bytes " << bytes << ", sql " << expected;
    }
  }
}

TEST(KeyCodec, PreservesOrderForIntegers) {
  CheckOrderPreserved(TypeId::kInteger, [](std::mt19937_64& rng) {
    // Bias toward the boundaries where sign-flipping goes wrong.
    switch (rng() % 8) {
      case 0: return Value::Integer(0);
      case 1: return Value::Integer(-1);
      case 2: return Value::Integer(1);
      case 3: return Value::Integer(std::numeric_limits<int32_t>::min());
      case 4: return Value::Integer(std::numeric_limits<int32_t>::max());
      default: return Value::Integer(static_cast<int32_t>(rng()));
    }
  });
}

TEST(KeyCodec, PreservesOrderForBigInts) {
  CheckOrderPreserved(TypeId::kBigInt, [](std::mt19937_64& rng) {
    switch (rng() % 8) {
      case 0: return Value::BigInt(0);
      case 1: return Value::BigInt(-1);
      case 2: return Value::BigInt(std::numeric_limits<int64_t>::min());
      case 3: return Value::BigInt(std::numeric_limits<int64_t>::max());
      default: return Value::BigInt(static_cast<int64_t>(rng()));
    }
  });
}

TEST(KeyCodec, PreservesOrderForDoubles) {
  CheckOrderPreserved(TypeId::kDouble, [](std::mt19937_64& rng) {
    switch (rng() % 10) {
      case 0: return Value::Double(0.0);
      case 1: return Value::Double(-0.0);
      case 2: return Value::Double(1.0);
      case 3: return Value::Double(-1.0);
      case 4: return Value::Double(std::numeric_limits<double>::infinity());
      case 5: return Value::Double(-std::numeric_limits<double>::infinity());
      case 6: return Value::Double(std::numeric_limits<double>::denorm_min());
      default: {
        const double d = static_cast<double>(static_cast<int64_t>(rng())) / 1024.0;
        return Value::Double(d);
      }
    }
  });
}

TEST(KeyCodec, PreservesOrderForFloats) {
  CheckOrderPreserved(TypeId::kFloat, [](std::mt19937_64& rng) {
    switch (rng() % 6) {
      case 0: return Value::Float(0.0f);
      case 1: return Value::Float(-0.0f);
      case 2: return Value::Float(-1.5f);
      default: return Value::Float(static_cast<float>(static_cast<int32_t>(rng())) / 128.0f);
    }
  });
}

TEST(KeyCodec, PreservesOrderForStrings) {
  static const std::vector<std::string> pool = {
      "",  "a",  "ab", "abc", "b", "A", "Z", "z",
      std::string("a\0", 2), std::string("a\0b", 3), std::string("\0", 1),
      std::string("\0\0", 2), std::string(1, '\xFF'), "aa", "ba",
      std::string(200, 'x'), std::string(200, 'x') + "y",
  };
  CheckOrderPreserved(TypeId::kVarchar, [](std::mt19937_64& rng) {
    return Value::Varchar(pool[rng() % pool.size()]);
  });
}

// The escaping exists for exactly these cases. A plain 0x00 terminator gets
// them wrong, and the bug only shows up on data containing NUL bytes.
TEST(KeyCodec, EncodingIsPrefixFree) {
  const KeySchema codec = Codec({KeyColumn{0, TypeId::kVarchar, SortOrder::kAscending, NullOrder::kNullsFirst}});
  const std::string a = "a";
  const std::string a_nul = std::string("a\0", 2);
  const std::string ab = "ab";

  const auto ea = Enc(codec, {Value::Varchar(a)});
  const auto ean = Enc(codec, {Value::Varchar(a_nul)});
  const auto eab = Enc(codec, {Value::Varchar(ab)});

  EXPECT_LT(CompareKeys(ea, ean), 0) << R"("a" must sort below "a\0")";
  EXPECT_LT(CompareKeys(ea, eab), 0) << R"("a" must sort below "ab")";
  EXPECT_LT(CompareKeys(ean, eab), 0) << R"("a\0" must sort below "ab")";
}

TEST(KeyCodec, NullsFirstAndLast) {
  const Value null = Value::Null(TypeId::kInteger);
  const Value low = Value::Integer(std::numeric_limits<int32_t>::min());
  const Value high = Value::Integer(std::numeric_limits<int32_t>::max());

  const KeySchema first = Codec({KeyColumn{0, TypeId::kInteger, SortOrder::kAscending, NullOrder::kNullsFirst}});
  EXPECT_LT(CompareKeys(Enc(first, {null}), Enc(first, {low})), 0);
  EXPECT_LT(CompareKeys(Enc(first, {null}), Enc(first, {high})), 0);

  const KeySchema last = Codec({KeyColumn{0, TypeId::kInteger, SortOrder::kAscending, NullOrder::kNullsLast}});
  EXPECT_GT(CompareKeys(Enc(last, {null}), Enc(last, {low})), 0);
  EXPECT_GT(CompareKeys(Enc(last, {null}), Enc(last, {high})), 0);
}

// Composite keys are just concatenation -- which is only correct because each
// field's encoding is prefix-free.
TEST(KeyCodec, CompositeKeysOrderLexicographically) {
  const KeySchema codec = Codec({KeyColumn{0, TypeId::kInteger, SortOrder::kAscending, NullOrder::kNullsFirst},
                                KeyColumn{1, TypeId::kVarchar, SortOrder::kAscending, NullOrder::kNullsFirst}});
  auto key = [&](int32_t a, const std::string& b) {
    return Enc(codec, {Value::Integer(a), Value::Varchar(b)});
  };
  EXPECT_LT(CompareKeys(key(1, "a"), key(1, "b")), 0);
  EXPECT_LT(CompareKeys(key(1, "z"), key(2, "a")), 0) << "the first column must dominate";
  EXPECT_EQ(CompareKeys(key(5, "x"), key(5, "x")), 0);
  EXPECT_LT(CompareKeys(key(-1, "z"), key(0, "a")), 0);
}

// Mixed directions in one index: ORDER BY a ASC, b DESC.
TEST(KeyCodec, MixedAscendingAndDescendingColumns) {
  const KeySchema codec = Codec({KeyColumn{0, TypeId::kInteger, SortOrder::kAscending, NullOrder::kNullsFirst},
                                KeyColumn{1, TypeId::kInteger, SortOrder::kDescending, NullOrder::kNullsFirst}});
  auto key = [&](int32_t a, int32_t b) {
    return Enc(codec, {Value::Integer(a), Value::Integer(b)});
  };
  EXPECT_LT(CompareKeys(key(1, 9), key(1, 8)), 0) << "second column descends";
  EXPECT_LT(CompareKeys(key(1, 0), key(2, 9)), 0) << "first column still ascends";
}

TEST(KeyCodec, RidSuffixMakesDuplicateKeysDistinctAndOrdered) {
  const KeySchema codec = Codec({KeyColumn{0, TypeId::kInteger, SortOrder::kAscending, NullOrder::kNullsFirst}});
  auto with_rid = [&](int32_t v, RID rid) {
    auto out = Enc(codec, {Value::Integer(v)});
    AppendRid(rid, &out);
    return out;
  };
  const auto a = with_rid(7, RID{10, 1});
  const auto b = with_rid(7, RID{10, 2});
  const auto c = with_rid(7, RID{11, 0});
  const auto d = with_rid(8, RID{0, 0});

  EXPECT_LT(CompareKeys(a, b), 0);
  EXPECT_LT(CompareKeys(b, c), 0);
  EXPECT_LT(CompareKeys(c, d), 0) << "the user key must still dominate the RID suffix";
  EXPECT_NE(CompareKeys(a, b), 0) << "duplicates must become distinct";
}

TEST(KeyCodec, RejectsOversizedKeysAndBadDefinitions) {
  const KeySchema codec = Codec({KeyColumn{0, TypeId::kVarchar, SortOrder::kAscending, NullOrder::kNullsFirst}});
  // Encoding an oversized key succeeds: the length limit belongs to the tree's
  // node geometry, and BPlusTree::Insert is what rejects it.
  const std::string huge(kMaxKeySize + 100, 'x');
  auto encoded = EncodeKey(codec, {Value::Varchar(huge)});
  EXPECT_TRUE(encoded.ok()) << encoded.status().ToString();
  EXPECT_GT(encoded.value().size(), kMaxKeySize);

  EXPECT_FALSE(KeySchema::Create({}).ok());
  EXPECT_FALSE(KeySchema::Create({KeyColumn{0, TypeId::kInvalid}}).ok());
}

TEST(CompareKeys, HandlesEmptyAndPrefixInputs) {
  const std::vector<std::byte> empty;
  const std::vector<std::byte> a{std::byte{1}};
  const std::vector<std::byte> ab{std::byte{1}, std::byte{2}};
  EXPECT_EQ(CompareKeys(empty, empty), 0);
  EXPECT_LT(CompareKeys(empty, a), 0);
  EXPECT_GT(CompareKeys(a, empty), 0);
  EXPECT_LT(CompareKeys(a, ab), 0);
  EXPECT_EQ(CompareKeys(ab, ab), 0);
}

}  // namespace
}  // namespace slate
