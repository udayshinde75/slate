// SQL types and values.
//
// `Value` is deliberately small, trivially copyable, and non-owning for
// variable-length data: it appears in every hot loop of the executor, so it
// cannot afford an allocation or a virtual call.
//
// LIFETIME. A Value holding kVarchar/kText/kBlob *borrows* its bytes. When one
// is produced from a tuple living in a pinned page, the bytes are valid only
// while that page stays pinned. Anything that outlives the current operator
// call -- a hash table key, a sort buffer -- must copy. This is the classic
// use-after-free in a database engine, so the borrowing is stated here rather
// than discovered later.
#pragma once

#include <slate/status.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace slate {

enum class TypeId : uint8_t {
  kInvalid = 0,
  kBoolean,
  kInteger,    // int32
  kBigInt,     // int64
  kFloat,      // ieee754 single
  kDouble,     // ieee754 double
  kDate,       // days since 1970-01-01, int32
  kTimestamp,  // microseconds since epoch UTC, int64
  kVarchar,
  kText,
  kBlob,
  kDecimal,    // up to 38 digits, exact
};

const char* TypeName(TypeId type) noexcept;
// With what was declared in brackets: VARCHAR(20), DECIMAL(10,2). `length` is
// Column::max_length; 0 leaves the brackets out.
std::string TypeText(TypeId type, uint32_t length);

__extension__ typedef __int128 Int128;
__extension__ typedef unsigned __int128 UInt128;

// Bytes this type occupies in a tuple's fixed-length region. 0 => variable.
constexpr uint16_t FixedTypeSize(TypeId type) noexcept {
  switch (type) {
    case TypeId::kBoolean:   return 1;
    case TypeId::kInteger:   return 4;
    case TypeId::kFloat:     return 4;
    case TypeId::kDate:      return 4;
    case TypeId::kBigInt:    return 8;
    case TypeId::kDouble:    return 8;
    case TypeId::kTimestamp: return 8;
    case TypeId::kDecimal:   return 16;
    default:                 return 0;
  }
}
constexpr bool IsVariableLength(TypeId t) noexcept { return FixedTypeSize(t) == 0; }
constexpr bool IsFloating(TypeId t) noexcept {
  return t == TypeId::kFloat || t == TypeId::kDouble;
}
constexpr bool IsNumeric(TypeId t) noexcept {
  return t == TypeId::kInteger || t == TypeId::kBigInt || t == TypeId::kFloat ||
         t == TypeId::kDouble || t == TypeId::kDecimal;
}
// Whole numbers.
constexpr bool IsIntegral(TypeId t) noexcept {
  return t == TypeId::kInteger || t == TypeId::kBigInt;
}

class Value {
 public:
  Value() noexcept : type_(TypeId::kInvalid), is_null_(true), i64_(0) {}

  static Value Null(TypeId type) noexcept {
    Value v;
    v.type_ = type;
    v.is_null_ = true;
    return v;
  }
  static Value Boolean(bool b) noexcept   { Value v; v.type_ = TypeId::kBoolean;  v.is_null_ = false; v.b_ = b; return v; }
  static Value Integer(int32_t i) noexcept{ Value v; v.type_ = TypeId::kInteger;  v.is_null_ = false; v.i32_ = i; return v; }
  static Value BigInt(int64_t i) noexcept { Value v; v.type_ = TypeId::kBigInt;   v.is_null_ = false; v.i64_ = i; return v; }
  static Value Float(float f) noexcept    { Value v; v.type_ = TypeId::kFloat;    v.is_null_ = false; v.f_ = f; return v; }
  static Value Double(double d) noexcept  { Value v; v.type_ = TypeId::kDouble;   v.is_null_ = false; v.d_ = d; return v; }
  static Value Date(int32_t days) noexcept{ Value v; v.type_ = TypeId::kDate;     v.is_null_ = false; v.i32_ = days; return v; }
  static Value Timestamp(int64_t us) noexcept { Value v; v.type_ = TypeId::kTimestamp; v.is_null_ = false; v.i64_ = us; return v; }

  // `unscaled` divided by ten to the power `scale`: Decimal(1999, 2) is 19.99.
  // Below 10^38, with a scale of at most 38.
  static Value Decimal(Int128 unscaled, uint8_t scale) noexcept {
    Value v;
    v.type_ = TypeId::kDecimal;
    v.is_null_ = false;
    v.scale_ = scale;
    const auto bits = static_cast<UInt128>(unscaled);
    v.decimal_ = {static_cast<uint64_t>(bits >> 64), static_cast<uint64_t>(bits)};
    return v;
  }
  // From text such as "19.99".
  static Result<Value> ParseDecimal(std::string_view text);

  // Borrowing. See the lifetime note at the top of this file.
  static Value Varchar(std::string_view s) noexcept { return MakeStr(TypeId::kVarchar, s); }
  static Value Text(std::string_view s) noexcept    { return MakeStr(TypeId::kText, s); }
  static Value Blob(std::string_view s) noexcept    { return MakeStr(TypeId::kBlob, s); }

  // Constructing from a temporary std::string is always a bug: the Value would
  // outlive the bytes it points at. These deletions turn what would be a
  // use-after-free -- one that ASan found in real code, and that passes without
  // ASan by luck -- into a compile error.
  //
  //   BAD:   Value::Varchar("id-" + std::to_string(i))
  //   GOOD:  const std::string key = "id-" + std::to_string(i);
  //          Value::Varchar(key)
  static Value Varchar(std::string&&) = delete;
  static Value Text(std::string&&) = delete;
  static Value Blob(std::string&&) = delete;

  // String literals must keep working. Without these, a literal has two
  // equally-ranked user-defined conversions available (to string_view and to
  // string) and the call is ambiguous. Array-to-pointer decay is a standard
  // conversion, so these win outright.
  static Value Varchar(const char* s) noexcept { return MakeStr(TypeId::kVarchar, s); }
  static Value Text(const char* s) noexcept    { return MakeStr(TypeId::kText, s); }
  static Value Blob(const char* s) noexcept    { return MakeStr(TypeId::kBlob, s); }

  [[nodiscard]] TypeId type() const noexcept { return type_; }
  [[nodiscard]] bool IsNull() const noexcept { return is_null_; }

  // Unchecked accessors: precondition is !IsNull() and a matching type. The
  // Get* family below is the checked form.
  [[nodiscard]] bool AsBoolean() const noexcept { return b_; }
  [[nodiscard]] int32_t AsInteger() const noexcept { return i32_; }
  [[nodiscard]] int64_t AsBigInt() const noexcept { return i64_; }
  [[nodiscard]] float AsFloat() const noexcept { return f_; }
  [[nodiscard]] double AsDouble() const noexcept { return d_; }
  [[nodiscard]] std::string_view AsString() const noexcept { return {str_.data, str_.size}; }
  [[nodiscard]] Int128 AsDecimal() const noexcept {
    return static_cast<Int128>((static_cast<UInt128>(decimal_.high) << 64) | decimal_.low);
  }
  [[nodiscard]] int scale() const noexcept { return scale_; }   // of a DECIMAL

  [[nodiscard]] Result<int64_t> GetBigInt() const;
  [[nodiscard]] Result<double> GetDouble() const;
  [[nodiscard]] Result<std::string_view> GetString() const;

  // Three-valued comparison. nullopt means UNKNOWN, which is what SQL requires
  // whenever either side is NULL -- and is why `WHERE x = NULL` matches nothing
  // even when x is NULL. Returns <0, 0, >0 otherwise.
  [[nodiscard]] std::optional<int> Compare(const Value& other) const;

  [[nodiscard]] std::string ToString() const;

  // Exact byte-level equality including nulls and types. For tests and for
  // structures that need a total order over values, NOT for SQL semantics.
  [[nodiscard]] bool Identical(const Value& other) const;

 private:
  static Value MakeStr(TypeId t, std::string_view s) noexcept {
    Value v;
    v.type_ = t;
    v.is_null_ = false;
    v.str_.data = s.data();
    v.str_.size = static_cast<uint32_t>(s.size());
    return v;
  }

  TypeId type_;
  bool is_null_;
  uint8_t scale_ = 0;
  // Two halves: an __int128 wants 16-byte alignment, which would make every
  // Value 32 bytes.
  struct DecimalBits {
    uint64_t high;
    uint64_t low;
  };
  // Named, not anonymous. An anonymous struct inside an anonymous union is a
  // compiler extension, which clang rejects under -Wpedantic -- and the `ci`
  // preset turns that into an error. Naming the type costs nothing.
  struct StringRef {
    const char* data;
    uint32_t size;
  };

  union {
    bool b_;
    int32_t i32_;
    int64_t i64_;
    float f_;
    double d_;
    StringRef str_;
    DecimalBits decimal_;
  };
};

static_assert(sizeof(Value) <= 24, "Value must stay small: it is copied per tuple per operator");
static_assert(std::is_trivially_copyable_v<Value>);

}  // namespace slate
