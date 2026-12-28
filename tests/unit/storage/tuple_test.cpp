#include "storage/tuple/tuple.h"

#include <gtest/gtest.h>

#include "catalog/schema.h"

#include <cmath>
#include <limits>
#include <random>
#include <string>
#include <vector>

namespace slate {
namespace {

Schema MakeSchema(std::vector<Column> cols) {
  auto s = Schema::Create(std::move(cols));
  if (!s.ok()) throw std::runtime_error(s.status().ToString());
  return std::move(s).value();
}

TEST(RID, EncodesAndCompares) {
  const RID a{7, 3};
  std::byte buf[RID::kEncodedSize];
  a.Encode(buf);
  EXPECT_EQ(RID::Decode(buf), a);

  EXPECT_TRUE((RID{1, 0} < RID{1, 1}));
  EXPECT_TRUE((RID{1, 99} < RID{2, 0}));
  EXPECT_FALSE((RID{}.IsValid()));
  EXPECT_TRUE(a.IsValid());
}

// The MVCC fields are reserved in phase 3 and used in phase 12. They must
// round-trip now so that reserving them is actually load-bearing.
TEST(TupleHeader, ReservedMvccFieldsRoundTrip) {
  std::vector<std::byte> bytes(TupleHeader::kSize + 8, std::byte{0});
  TupleHeader h;
  h.xmin = 0x1122334455667788ull;
  h.xmax = 0x99AABBCCDDEEFF00ull;
  h.next_version = RID{4242, 17};
  h.flags = kFlagForwardTarget;
  h.Encode(bytes);

  const TupleHeader out = TupleHeader::Decode(bytes);
  EXPECT_EQ(out.xmin, h.xmin);
  EXPECT_EQ(out.xmax, h.xmax);
  EXPECT_EQ(out.next_version, h.next_version);
  EXPECT_EQ(out.flags, h.flags);
}

TEST(Tuple, RoundTripsEveryFixedType) {
  const Schema schema = MakeSchema({
      Column::Fixed("b", TypeId::kBoolean),
      Column::Fixed("i", TypeId::kInteger),
      Column::Fixed("l", TypeId::kBigInt),
      Column::Fixed("f", TypeId::kFloat),
      Column::Fixed("d", TypeId::kDouble),
      Column::Fixed("dt", TypeId::kDate),
      Column::Fixed("ts", TypeId::kTimestamp),
  });
  const std::vector<Value> values = {
      Value::Boolean(true),
      Value::Integer(std::numeric_limits<int32_t>::min()),
      Value::BigInt(std::numeric_limits<int64_t>::max()),
      Value::Float(-3.5f),
      Value::Double(2.718281828459045),
      Value::Date(-1),
      Value::Timestamp(1'700'000'000'000'000LL),
  };
  auto t = Tuple::Build(schema, values);
  ASSERT_TRUE(t.ok()) << t.status().ToString();
  ASSERT_TRUE(t.value().ref().Validate(schema).ok());

  for (column_id_t i = 0; i < schema.column_count(); ++i) {
    auto got = t.value().GetValue(schema, i);
    ASSERT_TRUE(got.ok()) << "column " << i;
    EXPECT_TRUE(got.value().Identical(values[i]))
        << "column " << i << ": expected " << values[i].ToString() << " got "
        << got.value().ToString();
  }
}

TEST(Tuple, RoundTripsVariableLengthIncludingEmptyAndEmbeddedNuls) {
  const Schema schema = MakeSchema({
      Column::Varchar("a", 0),
      Column::Fixed("n", TypeId::kInteger),
      Column::Varchar("b", 0),
      Column::Fixed("blob", TypeId::kBlob),
  });
  const std::string with_nul("ab\0cd", 5);
  const std::vector<Value> values = {
      Value::Varchar(""),        // empty string is not NULL
      Value::Integer(99),
      Value::Varchar("hello, world"),
      Value::Blob(with_nul),     // embedded NUL must survive
  };
  auto t = Tuple::Build(schema, values);
  ASSERT_TRUE(t.ok()) << t.status().ToString();
  ASSERT_TRUE(t.value().ref().Validate(schema).ok());

  EXPECT_EQ(t.value().GetValue(schema, 0).value().AsString(), "");
  EXPECT_EQ(t.value().GetValue(schema, 1).value().AsInteger(), 99);
  EXPECT_EQ(t.value().GetValue(schema, 2).value().AsString(), "hello, world");
  EXPECT_EQ(t.value().GetValue(schema, 3).value().AsString(), with_nul);
  EXPECT_FALSE(t.value().IsNull(schema, 0));
}

// A NULL variable-length column still occupies an offset-array entry. Getting
// this wrong silently corrupts every column after it.
TEST(Tuple, NullVariableLengthColumnDoesNotShiftLaterColumns) {
  const Schema schema = MakeSchema({
      Column::Varchar("a", 0),
      Column::Varchar("b", 0),
      Column::Varchar("c", 0),
  });
  const std::vector<Value> values = {
      Value::Varchar("first"),
      Value::Null(TypeId::kVarchar),
      Value::Varchar("third"),
  };
  auto t = Tuple::Build(schema, values);
  ASSERT_TRUE(t.ok());
  ASSERT_TRUE(t.value().ref().Validate(schema).ok());

  EXPECT_EQ(t.value().GetValue(schema, 0).value().AsString(), "first");
  EXPECT_TRUE(t.value().IsNull(schema, 1));
  EXPECT_TRUE(t.value().GetValue(schema, 1).value().IsNull());
  EXPECT_EQ(t.value().GetValue(schema, 2).value().AsString(), "third")
      << "a NULL varlen column shifted the columns after it";
}

TEST(Tuple, NullsRoundTripForEveryType) {
  const Schema schema = MakeSchema({
      Column::Fixed("i", TypeId::kInteger),
      Column::Fixed("d", TypeId::kDouble),
      Column::Varchar("s", 0),
      Column::Fixed("b", TypeId::kBoolean),
  });
  const std::vector<Value> values = {
      Value::Null(TypeId::kInteger), Value::Null(TypeId::kDouble),
      Value::Null(TypeId::kVarchar), Value::Null(TypeId::kBoolean),
  };
  auto t = Tuple::Build(schema, values);
  ASSERT_TRUE(t.ok());
  for (column_id_t i = 0; i < schema.column_count(); ++i) {
    EXPECT_TRUE(t.value().IsNull(schema, i)) << "column " << i;
    EXPECT_TRUE(t.value().GetValue(schema, i).value().IsNull());
  }
}

TEST(Tuple, EnforcesNotNullAndVarcharLength) {
  const Schema schema = MakeSchema({
      Column{"required", TypeId::kInteger, 0, /*nullable=*/false},
      Column::Varchar("short", 4),
  });
  {
    const std::vector<Value> v = {Value::Null(TypeId::kInteger), Value::Varchar("ok")};
    auto t = Tuple::Build(schema, v);
    ASSERT_FALSE(t.ok());
    EXPECT_EQ(t.status().code(), StatusCode::kConstraintViolation);
  }
  {
    const std::vector<Value> v = {Value::Integer(1), Value::Varchar("far too long")};
    auto t = Tuple::Build(schema, v);
    ASSERT_FALSE(t.ok());
    EXPECT_EQ(t.status().code(), StatusCode::kConstraintViolation);
  }
  {
    const std::vector<Value> v = {Value::Integer(1)};  // wrong arity
    EXPECT_FALSE(Tuple::Build(schema, v).ok());
  }
}

// Validate() is the gate that makes decoding untrusted page bytes safe.
TEST(TupleValidate, RejectsTruncatedAndInconsistentEncodings) {
  const Schema schema = MakeSchema({Column::Varchar("a", 0), Column::Varchar("b", 0)});
  auto good = Tuple::Build(schema, {{Value::Varchar("xx"), Value::Varchar("yyy")}});
  ASSERT_TRUE(good.ok());
  ASSERT_TRUE(good.value().ref().Validate(schema).ok());

  // Truncated
  auto bytes = good.value().bytes();
  EXPECT_FALSE(TupleRef{bytes.subspan(0, 8)}.Validate(schema).ok());

  // Non-monotonic offsets
  Tuple broken = Tuple::Copy(bytes);
  const size_t offs = TupleHeader::kSize + schema.null_bitmap_bytes() +
                      schema.fixed_region_size();
  StoreU16(broken.mutable_bytes().data() + offs + 2 * sizeof(uint16_t), 0);
  const Status s = broken.ref().Validate(schema);
  EXPECT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kCorruption);
}

// Every byte string must either be rejected or decoded without crashing. This
// is the property that fuzzing the page decoder relies on.
TEST(TupleValidate, SurvivesRandomBytes) {
  const Schema schema = MakeSchema({
      Column::Fixed("i", TypeId::kInteger),
      Column::Varchar("s", 0),
      Column::Varchar("t", 0),
  });
  std::mt19937_64 rng(20260729);
  for (int trial = 0; trial < 5000; ++trial) {
    std::vector<std::byte> junk(1 + rng() % 200);
    for (auto& b : junk) b = static_cast<std::byte>(rng());

    TupleRef ref{junk};
    if (!ref.Validate(schema).ok()) continue;
    // Validated: every accessor must now be safe (ASan/UBSan enforce this).
    for (column_id_t c = 0; c < schema.column_count(); ++c) {
      (void)ref.IsNull(schema, c);
      auto v = ref.GetValue(schema, c);
      if (v.ok()) (void)v.value().ToString();
    }
  }
}

TEST(Schema, ComputesLayoutAndRejectsBadDefinitions) {
  const Schema s = MakeSchema({
      Column::Fixed("a", TypeId::kInteger),   // 4 bytes at offset 0
      Column::Varchar("v", 0),
      Column::Fixed("b", TypeId::kBigInt),    // 8 bytes at offset 4
  });
  EXPECT_EQ(s.column_count(), 3u);
  EXPECT_EQ(s.fixed_region_size(), 12u);
  EXPECT_EQ(s.fixed_offset(0), 0u);
  EXPECT_EQ(s.fixed_offset(2), 4u);
  EXPECT_EQ(s.var_column_count(), 1u);
  EXPECT_FALSE(s.all_fixed());
  EXPECT_EQ(s.null_bitmap_bytes(), 1u);

  EXPECT_EQ(s.ColumnIndex("A").value(), 0u) << "identifiers are case-insensitive";
  EXPECT_FALSE(s.ColumnIndex("nope").ok());

  EXPECT_FALSE(Schema::Create({}).ok());
  EXPECT_FALSE(Schema::Create({Column::Fixed("x", TypeId::kInteger),
                               Column::Fixed("X", TypeId::kBigInt)}).ok())
      << "duplicate column names must be rejected";
}

TEST(Value, ThreeValuedComparison) {
  const Value one = Value::Integer(1);
  const Value two = Value::Integer(2);
  const Value null = Value::Null(TypeId::kInteger);

  EXPECT_EQ(one.Compare(two).value(), -1);
  EXPECT_EQ(two.Compare(one).value(), 1);
  EXPECT_EQ(one.Compare(one).value(), 0);

  // Any comparison touching NULL is UNKNOWN, not false. This is why
  // `WHERE x = NULL` matches nothing, even for rows where x IS NULL.
  EXPECT_FALSE(one.Compare(null).has_value());
  EXPECT_FALSE(null.Compare(one).has_value());
  EXPECT_FALSE(null.Compare(null).has_value());

  // NaN is unordered with everything, including itself.
  const Value nan = Value::Double(std::nan(""));
  EXPECT_FALSE(nan.Compare(Value::Double(1.0)).has_value());
  EXPECT_FALSE(nan.Compare(nan).has_value());

  // Cross-type numeric comparison promotes rather than failing.
  EXPECT_EQ(Value::Integer(2).Compare(Value::Double(2.5)).value(), -1);
  EXPECT_EQ(Value::BigInt(3).Compare(Value::Integer(3)).value(), 0);
}

}  // namespace
}  // namespace slate
