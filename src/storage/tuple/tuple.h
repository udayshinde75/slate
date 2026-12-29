// Record identity and on-disk tuple encoding.
#pragma once

#include <slate/config.h>
#include <slate/status.h>
#include <slate/value.h>

#include "../../catalog/schema.h"
#include "../page/page_layout.h"

#include <cstdint>
#include <functional>
#include <span>
#include <vector>

namespace slate {

// Record id: where a tuple physically lives. Stable for the lifetime of the
// row -- see the RID stability invariant in slotted_page.h.
struct RID {
  page_id_t page_id = kInvalidPageId;
  slot_id_t slot_id = 0;

  [[nodiscard]] bool IsValid() const noexcept { return page_id != kInvalidPageId; }
  friend bool operator==(const RID& a, const RID& b) noexcept {
    return a.page_id == b.page_id && a.slot_id == b.slot_id;
  }
  friend bool operator<(const RID& a, const RID& b) noexcept {
    return a.page_id != b.page_id ? a.page_id < b.page_id : a.slot_id < b.slot_id;
  }
  [[nodiscard]] std::string ToString() const {
    return "(" + std::to_string(page_id) + "," + std::to_string(slot_id) + ")";
  }
  static constexpr size_t kEncodedSize = 6;
  void Encode(std::byte* p) const noexcept {
    StoreU32(p, page_id);
    StoreU16(p + 4, slot_id);
  }
  static RID Decode(const std::byte* p) noexcept {
    return RID{LoadU32(p), LoadU16(p + 4)};
  }
};

struct RidHash {
  size_t operator()(const RID& r) const noexcept {
    return std::hash<uint64_t>{}((static_cast<uint64_t>(r.page_id) << 16) | r.slot_id);
  }
};

// ---------------------------------------------------------------------------
// Tuple header.
//
// The MVCC fields are reserved NOW even though multi-version concurrency does
// not arrive until phase 12. Adding 24 bytes to the tuple header later would
// mean rewriting every page format, every log record, every test fixture and
// every existing database file. Reserving them costs ~2% space on a 1 KB row
// and saves a month. Until phase 12, writers set xmin to the inserting txn (or
// 0) and nothing reads them.
//
//   0  8  xmin       txn that created this version
//   8  8  xmax       txn that deleted/superseded it (0 = live)
//  16  6  next_ver   RID of the next version in the chain
//  22  2  flags
// ---------------------------------------------------------------------------
// Tuple header flags.
enum TupleFlags : uint16_t {
  // This tuple is the *target* of a forward pointer, not a scan entry point.
  //
  // A forwarded row physically exists twice: a kForwarded slot at its original
  // (stable) RID, and the real payload elsewhere. A sequential scan that
  // visited both would return the row twice. Scans therefore skip tuples
  // carrying this flag and reach them only by following the forward from the
  // original RID -- which is also the RID every index holds.
  kFlagForwardTarget = 1u << 0,
};

struct TupleHeader {
  static constexpr size_t kSize = 24;

  txn_id_t xmin = 0;
  txn_id_t xmax = 0;
  RID next_version{};
  uint16_t flags = 0;

  static TupleHeader Decode(std::span<const std::byte> tuple) noexcept;
  void Encode(std::span<std::byte> tuple) const noexcept;
};

// Non-owning view over encoded tuple bytes.
//
// Values returned by GetValue() for variable-length columns BORROW from these
// bytes. When the view points into a pinned page, the borrow is valid only
// while the pin is held.
class TupleRef {
 public:
  TupleRef() = default;
  explicit TupleRef(std::span<const std::byte> bytes) : bytes_(bytes) {}

  [[nodiscard]] std::span<const std::byte> bytes() const noexcept { return bytes_; }
  [[nodiscard]] size_t size() const noexcept { return bytes_.size(); }
  [[nodiscard]] bool empty() const noexcept { return bytes_.empty(); }

  [[nodiscard]] TupleHeader header() const noexcept { return TupleHeader::Decode(bytes_); }
  [[nodiscard]] bool IsNull(const Schema& schema, column_id_t col) const;
  [[nodiscard]] Result<Value> GetValue(const Schema& schema, column_id_t col) const;

  // Validates that the encoding is internally consistent: null bitmap sized
  // correctly, variable-length offsets monotonic and inside the buffer. Called
  // on every decode of untrusted bytes, which is what makes page fuzzing safe.
  [[nodiscard]] Status Validate(const Schema& schema) const;

  [[nodiscard]] std::string ToString(const Schema& schema) const;

 private:
  std::span<const std::byte> bytes_;
};

// Owning tuple. Convertible to TupleRef.
class Tuple {
 public:
  Tuple() = default;

  static Result<Tuple> Build(const Schema& schema, std::span<const Value> values);
  static Tuple Copy(std::span<const std::byte> bytes);

  [[nodiscard]] TupleRef ref() const noexcept { return TupleRef{bytes_}; }
  operator TupleRef() const noexcept { return ref(); }  // NOLINT(*-explicit-*)

  [[nodiscard]] std::span<const std::byte> bytes() const noexcept { return bytes_; }
  [[nodiscard]] std::span<std::byte> mutable_bytes() noexcept { return bytes_; }
  [[nodiscard]] size_t size() const noexcept { return bytes_.size(); }
  [[nodiscard]] bool empty() const noexcept { return bytes_.empty(); }

  [[nodiscard]] bool IsNull(const Schema& s, column_id_t c) const { return ref().IsNull(s, c); }
  [[nodiscard]] Result<Value> GetValue(const Schema& s, column_id_t c) const {
    return ref().GetValue(s, c);
  }
  [[nodiscard]] TupleHeader header() const noexcept { return ref().header(); }
  void SetHeader(const TupleHeader& h) { h.Encode(bytes_); }

  [[nodiscard]] std::string ToString(const Schema& s) const { return ref().ToString(s); }

 private:
  std::vector<std::byte> bytes_;
};

}  // namespace slate
