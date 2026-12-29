// Order-preserving key encoding.
//
// ===========================================================================
// THE IDEA
//
// Encode a tuple of SQL values into a byte string such that
//
//     sign(memcmp(Encode(a), Encode(b))) == sign(SqlCompare(a, b))
//
// Once that holds, the entire B+ tree is a map from byte strings to RIDs
// compared with memcmp. Composite keys, mixed types, DESC columns and
// NULLS FIRST/LAST all fall out for free -- the tree never learns what a
// TypeId is, and there is exactly one comparison routine in the whole index
// layer instead of one per type combination.
//
// This is what MySQL, CockroachDB and FoundationDB do, and it is the single
// most leveraged piece of design in the index code.
//
// PER-TYPE ENCODING
//
//   null flag    one leading byte per column: 0x00 null, 0x01 not-null, so
//                NULLs sort first. Inverted for NULLS LAST.
//   bool         one byte, 0 or 1
//   signed int   big-endian, SIGN BIT FLIPPED, so -1 (0xFF..) encodes below
//                0 (0x80..) under unsigned byte comparison
//   float/double IEEE bits big-endian; if negative flip ALL bits, else flip
//                only the sign bit. Handles -0.0 < +0.0 and puts negatives
//                below positives, which raw IEEE bits do not.
//   decimal      the digits as a 16-byte signed int. Every value in a column has
//                the column's scale, so the digits alone order them.
//   string/blob  escape 0x00 as 0x00 0xFF, terminate with 0x00 0x00. The
//                escape is what keeps the encoding prefix-free: without it
//                "a\0b" and "a" would be indistinguishable, and with a plain
//                0x00 terminator "a" would not sort below "a\0".
//   DESC         bitwise-invert the whole encoded field, null flag included
//
// Decoding is deliberately absent. It is only needed for index-only scans
// (phase 11); until then a key is an opaque sort token and the RID is the way
// back to the row.
// ===========================================================================
#pragma once

#include <slate/config.h>
#include <slate/status.h>
#include <slate/value.h>

#include "../storage/tuple/tuple.h"

#include <cstdint>
#include <initializer_list>
#include <span>
#include <string>
#include <vector>

namespace slate {

// Longest key the tree will accept. A node must hold at least four maximum
// sized keys or splits could fail to make progress.
inline constexpr size_t kMaxKeySize = 1000;

// An encoded key. Owning, because a separator pushed up during a split must
// outlive the page it came from.
using EncodedKey = std::vector<std::byte>;

enum class SortOrder { kAscending, kDescending };
enum class NullOrder { kNullsFirst, kNullsLast };

struct KeyColumn {
  column_id_t column = 0;      // ordinal in the table's schema
  TypeId type = TypeId::kInvalid;
  SortOrder order = SortOrder::kAscending;
  NullOrder nulls = NullOrder::kNullsFirst;
  uint32_t length = 0;         // Column::max_length; a DECIMAL's scale is in it
};

// The key definition: which columns, in what direction, with NULLs where.
class KeySchema {
 public:
  // Empty placeholder, for a slot waiting to be filled. `column_count() == 0`
  // is the detectable signal that one was never populated; every real key
  // definition comes from Create(), which validates.
  KeySchema() = default;

  static Result<KeySchema> Create(std::vector<KeyColumn> columns);
  [[nodiscard]] std::span<const KeyColumn> columns() const noexcept { return columns_; }
  [[nodiscard]] size_t column_count() const noexcept { return columns_.size(); }

 private:
  explicit KeySchema(std::vector<KeyColumn> columns) : columns_(std::move(columns)) {}
  std::vector<KeyColumn> columns_;
};

Result<EncodedKey> EncodeKey(const KeySchema& schema, std::span<const Value> values);
Result<EncodedKey> EncodeKey(const KeySchema& schema, std::initializer_list<Value> values);

// Pull the key columns straight out of a tuple.
Result<EncodedKey> EncodeKeyFromTuple(const KeySchema& schema, const Schema& table_schema,
                                     TupleRef tuple);

// Recover the values from an encoded key. Variable-length columns are unescaped
// into `arena`, and the returned Values borrow from it -- so `arena` must
// outlive them. Needed only for index-only scans (phase 11) and for tests.
Result<std::vector<Value>> DecodeKey(const KeySchema& schema, std::span<const std::byte> encoded,
                                    std::vector<std::string>* arena);

// Non-unique indexes append the RID so every stored key is distinct. That
// removes duplicate handling from the tree entirely: deleting one row becomes a
// point delete instead of a scan over equal keys, and a lookup on the user key
// becomes a prefix scan.
void AppendRid(RID rid, EncodedKey* out);

// The one comparison the index layer needs.
[[nodiscard]] int CompareKeys(std::span<const std::byte> a, std::span<const std::byte> b) noexcept;

}  // namespace slate
