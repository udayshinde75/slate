#include "key_codec.h"

#include "../common/decimal.h"
#include "../common/macros.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

namespace slate {
namespace {

void AppendBigEndian(uint64_t value, size_t bytes, std::vector<std::byte>& out) {
  for (size_t i = 0; i < bytes; ++i) {
    const size_t shift = (bytes - 1 - i) * 8;
    out.push_back(static_cast<std::byte>((value >> shift) & 0xFF));
  }
}

// Signed integers: flipping the sign bit maps the signed range onto the
// unsigned range monotonically, so -2 < -1 < 0 < 1 holds under memcmp.
void AppendSigned(int64_t value, size_t bytes, std::vector<std::byte>& out) {
  auto bits = static_cast<uint64_t>(value);
  bits ^= (1ull << (bytes * 8 - 1));
  AppendBigEndian(bits, bytes, out);
}

// IEEE-754 bits are monotonic within each sign, but negatives run backwards and
// sit above positives when read as unsigned. Flipping every bit of a negative
// (and just the sign bit of a positive) fixes both problems at once.
void AppendDouble(double value, std::vector<std::byte>& out) {
  // Normalise negative zero. IEEE says -0.0 == +0.0 and so does SQL, but their
  // bit patterns differ -- so without this an index would hold them as two
  // distinct keys that compare equal, and a lookup for one would miss the
  // other. Found by the order-preservation property test.
  if (value == 0.0) value = 0.0;
  // Canonicalise NaN for the same reason: many bit patterns, one value.
  if (std::isnan(value)) value = std::numeric_limits<double>::quiet_NaN();
  uint64_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  bits = (bits & (1ull << 63)) ? ~bits : (bits | (1ull << 63));
  AppendBigEndian(bits, 8, out);
}

void AppendFloat(float value, std::vector<std::byte>& out) {
  if (value == 0.0f) value = 0.0f;
  if (std::isnan(value)) value = std::numeric_limits<float>::quiet_NaN();
  uint32_t bits;
  std::memcpy(&bits, &value, sizeof(bits));
  bits = (bits & (1u << 31)) ? ~bits : (bits | (1u << 31));
  AppendBigEndian(bits, 4, out);
}

// Escape 0x00 as 0x00 0xFF and terminate with 0x00 0x00. This keeps the
// encoding prefix-free, which is what makes "a" sort below both "ab" and "a\0".
void AppendBytes(std::string_view s, std::vector<std::byte>& out) {
  for (const char c : s) {
    out.push_back(static_cast<std::byte>(c));
    if (c == '\0') out.push_back(static_cast<std::byte>(0xFF));
  }
  out.push_back(std::byte{0x00});
  out.push_back(std::byte{0x00});
}

}  // namespace

Result<KeySchema> KeySchema::Create(std::vector<KeyColumn> columns) {
  if (columns.empty()) return Status::InvalidArgument("an index needs at least one key column");
  if (columns.size() > 32) return Status::InvalidArgument("at most 32 key columns");
  for (const KeyColumn& col : columns) {
    if (col.type == TypeId::kInvalid) {
      return Status::InvalidArgument("key column has no type");
    }
  }
  return KeySchema{std::move(columns)};
}

Result<EncodedKey> EncodeKey(const KeySchema& schema, std::span<const Value> values) {
  EncodedKey out;
  for (const KeyColumn& col : schema.columns()) {
    if (col.column >= values.size()) {
      return Status::OutOfRange("key column " + std::to_string(col.column) +
                                " is beyond the supplied values");
    }
    const Value& v = values[col.column];
    const size_t field_start = out.size();
    const bool nulls_low = col.nulls == NullOrder::kNullsFirst;

    // Null flag first, so a NULL sorts consistently regardless of what payload
    // bytes would otherwise have followed.
    out.push_back(static_cast<std::byte>(v.IsNull() ? (nulls_low ? 0x00 : 0xFF) : 0x01));

    if (!v.IsNull()) {
      switch (col.type) {
        case TypeId::kBoolean:
          out.push_back(static_cast<std::byte>(v.AsBoolean() ? 1 : 0));
          break;
        case TypeId::kInteger:
        case TypeId::kDate:
          AppendSigned(v.AsInteger(), 4, out);
          break;
        case TypeId::kBigInt:
        case TypeId::kTimestamp:
          AppendSigned(v.AsBigInt(), 8, out);
          break;
        case TypeId::kFloat:
          AppendFloat(v.AsFloat(), out);
          break;
        case TypeId::kDouble:
          AppendDouble(v.AsDouble(), out);
          break;
        case TypeId::kDecimal: {
          SLATE_ASSIGN_OR_RETURN(const Value scaled, DecimalFit(v, col.length));
          const auto bits = static_cast<UInt128>(scaled.AsDecimal());
          AppendBigEndian(static_cast<uint64_t>(bits >> 64) ^ (1ull << 63), 8, out);
          AppendBigEndian(static_cast<uint64_t>(bits), 8, out);
          break;
        }
        case TypeId::kVarchar:
        case TypeId::kText:
        case TypeId::kBlob:
          AppendBytes(v.AsString(), out);
          break;
        default:
          return Status::Internal("unhandled key type in EncodeKey");
      }
    }

    if (col.order == SortOrder::kDescending) {
      // Inverting the whole field -- flag byte included -- reverses the order of
      // everything it encodes, NULL placement along with it.
      for (size_t i = field_start; i < out.size(); ++i) out[i] = ~out[i];
    }
  }

  // Deliberately NOT enforcing kMaxKeySize here: the limit comes from the
  // tree's node geometry, which the codec knows nothing about. BPlusTree::Insert
  // rejects an oversized key, so encoding stays a pure function of the values.
  return out;
}

Result<EncodedKey> EncodeKey(const KeySchema& schema, std::initializer_list<Value> values) {
  return EncodeKey(schema, std::span<const Value>{values.begin(), values.size()});
}

Result<EncodedKey> EncodeKeyFromTuple(const KeySchema& schema, const Schema& table_schema,
                                      TupleRef tuple) {
  std::vector<Value> values;
  values.reserve(table_schema.column_count());
  const auto n = static_cast<column_id_t>(table_schema.column_count());
  for (column_id_t i = 0; i < n; ++i) {
    SLATE_ASSIGN_OR_RETURN(Value v, tuple.GetValue(table_schema, i));
    values.push_back(v);
  }
  return EncodeKey(schema, values);
}

namespace {

uint64_t ReadBigEndian(const std::byte* p, size_t bytes) {
  uint64_t v = 0;
  for (size_t i = 0; i < bytes; ++i) v = (v << 8) | static_cast<uint64_t>(p[i]);
  return v;
}

}  // namespace

Result<std::vector<Value>> DecodeKey(const KeySchema& schema, std::span<const std::byte> encoded,
                                     std::vector<std::string>* arena) {
  SLATE_CHECK(arena != nullptr, "DecodeKey needs an arena to unescape strings into");
  // Reserve up front: the returned Values borrow from the arena, so it must not
  // reallocate while they are alive.
  arena->reserve(arena->size() + schema.column_count());

  std::vector<Value> values(schema.column_count());
  size_t pos = 0;

  for (size_t ci = 0; ci < schema.columns().size(); ++ci) {
    const KeyColumn& col = schema.columns()[ci];
    const bool desc = col.order == SortOrder::kDescending;
    const bool nulls_low = col.nulls == NullOrder::kNullsFirst;

    auto at = [&](size_t i) -> std::byte {
      return desc ? ~encoded[i] : encoded[i];
    };
    if (pos >= encoded.size()) return Status::Corruption("encoded key ended mid-column");

    const std::byte flag = at(pos++);
    const bool is_null = flag == static_cast<std::byte>(nulls_low ? 0x00 : 0xFF);
    if (is_null) {
      values[col.column] = Value::Null(col.type);
      continue;
    }
    if (flag != std::byte{0x01}) return Status::Corruption("bad null flag in encoded key");

    const size_t fixed = FixedTypeSize(col.type);
    if (fixed > 0 || col.type == TypeId::kBoolean) {
      const size_t width = col.type == TypeId::kBoolean ? 1 : fixed;
      if (pos + width > encoded.size()) return Status::Corruption("encoded key truncated");
      std::byte buf[16];
      for (size_t i = 0; i < width; ++i) buf[i] = at(pos + i);
      pos += width;

      switch (col.type) {
        case TypeId::kBoolean:
          values[col.column] = Value::Boolean(buf[0] != std::byte{0});
          break;
        case TypeId::kInteger:
        case TypeId::kDate: {
          auto bits = static_cast<uint32_t>(ReadBigEndian(buf, 4));
          bits ^= (1u << 31);
          const auto v = static_cast<int32_t>(bits);
          values[col.column] = col.type == TypeId::kDate ? Value::Date(v) : Value::Integer(v);
          break;
        }
        case TypeId::kBigInt:
        case TypeId::kTimestamp: {
          uint64_t bits = ReadBigEndian(buf, 8);
          bits ^= (1ull << 63);
          const auto v = static_cast<int64_t>(bits);
          values[col.column] =
              col.type == TypeId::kTimestamp ? Value::Timestamp(v) : Value::BigInt(v);
          break;
        }
        case TypeId::kFloat: {
          auto bits = static_cast<uint32_t>(ReadBigEndian(buf, 4));
          bits = (bits & (1u << 31)) ? (bits & ~(1u << 31)) : ~bits;
          float f;
          std::memcpy(&f, &bits, 4);
          values[col.column] = Value::Float(f);
          break;
        }
        case TypeId::kDouble: {
          uint64_t bits = ReadBigEndian(buf, 8);
          bits = (bits & (1ull << 63)) ? (bits & ~(1ull << 63)) : ~bits;
          double d;
          std::memcpy(&d, &bits, 8);
          values[col.column] = Value::Double(d);
          break;
        }
        case TypeId::kDecimal: {
          const UInt128 high = ReadBigEndian(buf, 8) ^ (1ull << 63);
          values[col.column] =
              Value::Decimal(static_cast<Int128>((high << 64) | ReadBigEndian(buf + 8, 8)),
                             static_cast<uint8_t>(DecimalScale(col.length)));
          break;
        }
        default:
          return Status::Internal("unhandled fixed key type in DecodeKey");
      }
      continue;
    }

    // Variable length: unescape 0x00 0xFF back to 0x00, stop at 0x00 0x00.
    std::string text;
    for (;;) {
      if (pos >= encoded.size()) return Status::Corruption("unterminated string in encoded key");
      const std::byte b = at(pos++);
      if (b != std::byte{0x00}) {
        text.push_back(static_cast<char>(b));
        continue;
      }
      if (pos >= encoded.size()) return Status::Corruption("truncated string escape");
      const std::byte next = at(pos++);
      if (next == std::byte{0xFF}) {
        text.push_back('\0');
        continue;
      }
      if (next == std::byte{0x00}) break;  // terminator
      return Status::Corruption("invalid string escape in encoded key");
    }
    arena->push_back(std::move(text));
    const std::string& stored = arena->back();
    switch (col.type) {
      case TypeId::kVarchar: values[col.column] = Value::Varchar(stored); break;
      case TypeId::kText:    values[col.column] = Value::Text(stored); break;
      default:               values[col.column] = Value::Blob(stored); break;
    }
  }
  return values;
}

void AppendRid(RID rid, EncodedKey* out) {
  SLATE_CHECK(out != nullptr, "AppendRid needs an output key");
  // Big-endian so the suffix orders the way memcmp does, keeping equal user keys
  // grouped and internally ordered by physical location.
  AppendBigEndian(rid.page_id, 4, *out);
  AppendBigEndian(rid.slot_id, 2, *out);
}

int CompareKeys(std::span<const std::byte> a, std::span<const std::byte> b) noexcept {
  const size_t common = std::min(a.size(), b.size());
  if (common > 0) {
    const int c = std::memcmp(a.data(), b.data(), common);
    if (c != 0) return c < 0 ? -1 : 1;
  }
  if (a.size() == b.size()) return 0;
  return a.size() < b.size() ? -1 : 1;
}

}  // namespace slate
