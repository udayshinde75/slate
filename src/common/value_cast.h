// Converting a Value from one SQL type to another, checked.
//
// The Value accessors reinterpret a union, so reading a BIGINT as an INTEGER
// keeps its low 32 bits and reading it as a DOUBLE yields garbage. Everything
// that puts a value where a different type is expected -- a column, an index
// key -- must come through here, where a value that does not fit is an error.
#pragma once

#include <slate/status.h>
#include <slate/value.h>

#include <optional>
#include <string>
#include <string_view>

namespace slate {

// Converts `value` to `target`. A fraction going into an integer type is
// rounded, as standard SQL assigns it. The result borrows from `value` when it
// is a string.
//
// `length` is what was declared with the type (Column::max_length). It matters
// for DECIMAL(p, s), which rounds to s digits and refuses what p cannot hold;
// without it a DECIMAL keeps every digit it came with.
Result<Value> CastValue(const Value& value, TypeId target, uint32_t length = 0);

// May a value of type `from` be stored in a column of type `to`? Strings are
// accepted for DATE and TIMESTAMP, since that is how both are written.
bool IsAssignable(TypeId from, TypeId to) noexcept;

// The value `text` spells out in type `target`, and the text that spells out
// `value`: how the catalog keeps a column's DEFAULT. For strings both are the
// string itself, which ParseValue's result borrows.
Result<Value> ParseValue(std::string_view text, TypeId target, uint32_t length = 0);
std::string ValueText(const Value& value);

// 'YYYY-MM-DD' to days since 1970-01-01, and 'YYYY-MM-DD[ HH:MM[:SS[.ffffff]]]'
// to microseconds. nullopt when the text is not a real date.
std::optional<int32_t> ParseDate(std::string_view text);
std::optional<int64_t> ParseTimestamp(std::string_view text);
std::string FormatDate(int32_t days);
std::string FormatTimestamp(int64_t micros);

// Appends a form of `value` that is equal exactly when SQL calls the values
// equal, across numeric types, for hashing and grouping. ToString is for people:
// it says nothing about a BLOB but its length.
void AppendHashKey(const Value& value, std::string* out);

// What an index bound on a column of type `target` becomes when the value it was
// written with is not exactly representable there: `id < 1.5` on an INTEGER
// column is `id <= 1`.
struct IndexBound {
  enum class Kind : uint8_t { kValue, kUnbounded, kNothing };
  Kind kind = Kind::kValue;
  Value value;
  bool inclusive = false;
};
Result<IndexBound> LowerIndexBound(const Value& value, bool inclusive, TypeId target,
                                   uint32_t length = 0);
Result<IndexBound> UpperIndexBound(const Value& value, bool inclusive, TypeId target,
                                   uint32_t length = 0);
// The value to look up, or nullopt when no stored value can equal it.
Result<std::optional<Value>> EqualityIndexKey(const Value& value, TypeId target,
                                              uint32_t length = 0);

}  // namespace slate
