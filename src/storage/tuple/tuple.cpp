#include "tuple.h"

#include "../../common/decimal.h"
#include "../../common/utf8.h"
#include "../../common/macros.h"

#include <cstring>

namespace slate {
namespace {

// Layout:
//   [TupleHeader 24][null bitmap][fixed region][var offsets u16 * (nvar+1)][var data]
//
// The offset array carries nvar+1 entries so every length is
// off[i+1] - off[i] with no special case for the last column. Offsets are
// relative to the start of the tuple.
constexpr size_t NullBitmapOffset() { return TupleHeader::kSize; }

size_t FixedRegionOffset(const Schema& s) {
  return NullBitmapOffset() + s.null_bitmap_bytes();
}
size_t VarOffsetArrayOffset(const Schema& s) {
  return FixedRegionOffset(s) + s.fixed_region_size();
}
size_t VarDataOffset(const Schema& s) {
  return VarOffsetArrayOffset(s) +
         static_cast<size_t>(s.var_column_count() + 1) * sizeof(uint16_t);
}

bool TestBit(const std::byte* bitmap, size_t index) {
  return (static_cast<unsigned>(bitmap[index / 8]) & (1u << (index % 8))) != 0;
}
void SetBit(std::byte* bitmap, size_t index) {
  bitmap[index / 8] |= static_cast<std::byte>(1u << (index % 8));
}

}  // namespace

TupleHeader TupleHeader::Decode(std::span<const std::byte> t) noexcept {
  SLATE_CHECK(t.size() >= kSize, "tuple shorter than its header");
  TupleHeader h;
  h.xmin = LoadU64(t.data() + 0);
  h.xmax = LoadU64(t.data() + 8);
  h.next_version = RID::Decode(t.data() + 16);
  h.flags = LoadU16(t.data() + 22);
  return h;
}

void TupleHeader::Encode(std::span<std::byte> t) const noexcept {
  SLATE_CHECK(t.size() >= kSize, "tuple shorter than its header");
  StoreU64(t.data() + 0, xmin);
  StoreU64(t.data() + 8, xmax);
  next_version.Encode(t.data() + 16);
  StoreU16(t.data() + 22, flags);
}

Result<Tuple> Tuple::Build(const Schema& schema, std::span<const Value> values) {
  if (values.size() != schema.column_count()) {
    return Status::InvalidArgument("expected " + std::to_string(schema.column_count()) +
                                  " values, got " + std::to_string(values.size()));
  }

  size_t var_bytes = 0;
  const auto column_count = static_cast<column_id_t>(schema.column_count());
  for (column_id_t i = 0; i < column_count; ++i) {
    const Column& col = schema.column(i);
    const Value& v = values[i];

    if (v.IsNull()) {
      if (!col.nullable) {
        return Status{StatusCode::kConstraintViolation,
                      "column '" + col.name + "' is declared NOT NULL"};
      }
      continue;
    }
    if (IsVariableLength(col.type)) {
      auto s = v.GetString();
      if (!s.ok()) return std::move(s).status();
      if (col.max_length > 0 && Utf8Count(s.value()) > col.max_length) {
        return Status{StatusCode::kConstraintViolation,
                      "value of length " + std::to_string(s.value().size()) +
                          " exceeds " + col.name + " VARCHAR(" +
                          std::to_string(col.max_length) + ")"};
      }
      var_bytes += s.value().size();
    }
  }

  const size_t total = VarDataOffset(schema) + var_bytes;
  Tuple t;
  t.bytes_.assign(total, std::byte{0});
  std::byte* base = t.bytes_.data();
  std::byte* bitmap = base + NullBitmapOffset();
  std::byte* fixed = base + FixedRegionOffset(schema);
  std::byte* var_offsets = base + VarOffsetArrayOffset(schema);

  uint16_t cursor = static_cast<uint16_t>(VarDataOffset(schema));
  StoreU16(var_offsets, cursor);  // first var column starts here

  for (column_id_t i = 0; i < column_count; ++i) {
    const Column& col = schema.column(i);
    const Value& v = values[i];

    if (v.IsNull()) {
      SetBit(bitmap, i);
      if (IsVariableLength(col.type)) {
        // A NULL variable-length column still needs its offset recorded, or
        // every subsequent column's length would be wrong.
        StoreU16(var_offsets + (schema.var_index(i) + 1) * sizeof(uint16_t), cursor);
      }
      continue;
    }

    if (IsVariableLength(col.type)) {
      const std::string_view s = v.AsString();
      std::memcpy(base + cursor, s.data(), s.size());
      cursor = static_cast<uint16_t>(cursor + s.size());
      StoreU16(var_offsets + (schema.var_index(i) + 1) * sizeof(uint16_t), cursor);
      continue;
    }

    std::byte* dst = fixed + schema.fixed_offset(i);
    switch (col.type) {
      case TypeId::kBoolean: dst[0] = static_cast<std::byte>(v.AsBoolean() ? 1 : 0); break;
      case TypeId::kInteger:
      case TypeId::kDate:    StoreU32(dst, static_cast<uint32_t>(v.AsInteger())); break;
      case TypeId::kBigInt:
      case TypeId::kTimestamp: StoreU64(dst, static_cast<uint64_t>(v.AsBigInt())); break;
      case TypeId::kFloat: {
        const float f = v.AsFloat();
        uint32_t bits;
        std::memcpy(&bits, &f, 4);
        StoreU32(dst, bits);
        break;
      }
      case TypeId::kDouble: {
        const double d = v.AsDouble();
        uint64_t bits;
        std::memcpy(&bits, &d, 8);
        StoreU64(dst, bits);
        break;
      }
      case TypeId::kDecimal: {
        SLATE_ASSIGN_OR_RETURN(const Value scaled, DecimalFit(v, col.max_length));
        const auto bits = static_cast<UInt128>(scaled.AsDecimal());
        StoreU64(dst, static_cast<uint64_t>(bits));
        StoreU64(dst + 8, static_cast<uint64_t>(bits >> 64));
        break;
      }
      default:
        return Status::Internal("unhandled fixed-width type in Tuple::Build");
    }
  }
  return t;
}

Tuple Tuple::Copy(std::span<const std::byte> bytes) {
  Tuple t;
  t.bytes_.assign(bytes.begin(), bytes.end());
  return t;
}

bool TupleRef::IsNull(const Schema& schema, column_id_t col) const {
  SLATE_CHECK(col < schema.column_count(), "column index out of range");
  return TestBit(bytes_.data() + NullBitmapOffset(), col);
}

Result<Value> TupleRef::GetValue(const Schema& schema, column_id_t col) const {
  if (col >= schema.column_count()) return Status::OutOfRange("column index out of range");
  const Column& c = schema.column(col);
  if (IsNull(schema, col)) return Value::Null(c.type);

  const std::byte* base = bytes_.data();

  if (IsVariableLength(c.type)) {
    const std::byte* offs = base + VarOffsetArrayOffset(schema);
    const uint16_t vi = schema.var_index(col);
    const uint16_t start = LoadU16(offs + vi * sizeof(uint16_t));
    const uint16_t end = LoadU16(offs + (vi + 1) * sizeof(uint16_t));
    if (end < start || end > bytes_.size()) {
      return Status::Corruption("tuple variable-length offsets are inconsistent");
    }
    const std::string_view s{reinterpret_cast<const char*>(base + start),
                             static_cast<size_t>(end - start)};
    switch (c.type) {
      case TypeId::kVarchar: return Value::Varchar(s);
      case TypeId::kText:    return Value::Text(s);
      default:               return Value::Blob(s);
    }
  }

  const std::byte* src = base + FixedRegionOffset(schema) + schema.fixed_offset(col);
  switch (c.type) {
    case TypeId::kBoolean: return Value::Boolean(src[0] != std::byte{0});
    case TypeId::kInteger: return Value::Integer(static_cast<int32_t>(LoadU32(src)));
    case TypeId::kDate:    return Value::Date(static_cast<int32_t>(LoadU32(src)));
    case TypeId::kBigInt:  return Value::BigInt(static_cast<int64_t>(LoadU64(src)));
    case TypeId::kTimestamp: return Value::Timestamp(static_cast<int64_t>(LoadU64(src)));
    case TypeId::kFloat: {
      const uint32_t bits = LoadU32(src);
      float f;
      std::memcpy(&f, &bits, 4);
      return Value::Float(f);
    }
    case TypeId::kDouble: {
      const uint64_t bits = LoadU64(src);
      double d;
      std::memcpy(&d, &bits, 8);
      return Value::Double(d);
    }
    case TypeId::kDecimal:
      return Value::Decimal(
          static_cast<Int128>((static_cast<UInt128>(LoadU64(src + 8)) << 64) | LoadU64(src)),
          static_cast<uint8_t>(DecimalScale(c.max_length)));
    default:
      return Status::Internal("unhandled fixed-width type in TupleRef::GetValue");
  }
}

Status TupleRef::Validate(const Schema& schema) const {
  // Called on bytes that may have come from a corrupt page or a fuzzer, so
  // every bound is checked before any of it is trusted.
  const size_t minimum = VarDataOffset(schema);
  if (bytes_.size() < minimum) {
    return Status::Corruption("tuple is " + std::to_string(bytes_.size()) +
                              " bytes, shorter than the " + std::to_string(minimum) +
                              " byte minimum for this schema");
  }
  const std::byte* offs = bytes_.data() + VarOffsetArrayOffset(schema);
  uint16_t previous = static_cast<uint16_t>(minimum);
  if (LoadU16(offs) != previous) {
    return Status::Corruption("tuple variable-length region starts at the wrong offset");
  }
  for (uint16_t i = 1; i <= schema.var_column_count(); ++i) {
    const uint16_t here = LoadU16(offs + i * sizeof(uint16_t));
    if (here < previous) {
      return Status::Corruption("tuple variable-length offsets are not monotonic");
    }
    if (here > bytes_.size()) {
      return Status::Corruption("tuple variable-length offset " + std::to_string(here) +
                                " exceeds the tuple size " + std::to_string(bytes_.size()));
    }
    previous = here;
  }
  return Status::Ok();
}

std::string TupleRef::ToString(const Schema& schema) const {
  std::string out = "(";
  const auto n = static_cast<column_id_t>(schema.column_count());
  for (column_id_t i = 0; i < n; ++i) {
    if (i > 0) out += ", ";
    auto v = GetValue(schema, i);
    out += v.ok() ? v.value().ToString() : "<error>";
  }
  return out + ")";
}

}  // namespace slate
