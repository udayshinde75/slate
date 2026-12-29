// Table schema: column definitions plus the physical layout derived from them.
//
// Offsets are computed once at construction rather than on every access.
// Reading column i of an all-fixed-width tuple then costs one add and one load,
// which is the fast path most OLTP schemas actually take.
#pragma once

#include <slate/config.h>
#include <slate/status.h>
#include <slate/value.h>

#include <cstdint>
#include <span>
#include <optional>
#include <string>
#include <vector>

namespace slate {

struct Column {
  std::string name;
  TypeId type = TypeId::kInvalid;
  uint32_t max_length = 0;   // declared VARCHAR(n) limit, 0 = unbounded; see
                             // DecimalLength for DECIMAL(p, s)
  bool nullable = true;
  // DEFAULT, as text (see ParseValue). Unset means NULL.
  std::optional<std::string> default_text = std::nullopt;

  static Column Fixed(std::string name, TypeId type, bool nullable = true) {
    return Column{std::move(name), type, 0, nullable, std::nullopt};
  }
  static Column Varchar(std::string name, uint32_t n, bool nullable = true) {
    return Column{std::move(name), TypeId::kVarchar, n, nullable};
  }
};

class Schema {
 public:
  // An empty placeholder. The only legitimate use is a slot waiting to be
  // filled -- the catalog's two-pass load fills system-table schemas before it
  // has read user columns. `column_count() == 0` is the detectable signal that
  // a schema was never populated, and the catalog treats it as corruption.
  // Every real schema must come from Create(), which validates.
  Schema() = default;

  static Result<Schema> Create(std::vector<Column> columns);

  // The columns of a query's result, which nothing stores: names may repeat, and
  // a type may be unknown (SELECT NULL).
  static Schema ForQuery(std::vector<Column> columns) {
    Schema schema;
    schema.columns_ = std::move(columns);
    return schema;
  }

  [[nodiscard]] size_t column_count() const noexcept { return columns_.size(); }
  [[nodiscard]] const Column& column(column_id_t i) const { return columns_[i]; }
  [[nodiscard]] std::span<const Column> columns() const noexcept { return columns_; }

  // kNotFound if absent. Case-insensitive, matching SQL identifier rules.
  [[nodiscard]] Result<column_id_t> ColumnIndex(std::string_view name) const;

  [[nodiscard]] uint16_t null_bitmap_bytes() const noexcept { return null_bitmap_bytes_; }
  [[nodiscard]] uint16_t fixed_region_size() const noexcept { return fixed_region_size_; }
  [[nodiscard]] uint16_t var_column_count() const noexcept { return var_column_count_; }

  // Byte offset of a fixed-width column inside the fixed region.
  [[nodiscard]] uint16_t fixed_offset(column_id_t i) const { return fixed_offsets_[i]; }
  // Position of a variable-width column in the offset array.
  [[nodiscard]] uint16_t var_index(column_id_t i) const { return var_indices_[i]; }

  // True when no column is variable-width: enables the branch-free read path.
  [[nodiscard]] bool all_fixed() const noexcept { return var_column_count_ == 0; }

  [[nodiscard]] std::string ToString() const;

 private:
  std::vector<Column> columns_;
  std::vector<uint16_t> fixed_offsets_;
  std::vector<uint16_t> var_indices_;
  uint16_t null_bitmap_bytes_ = 0;
  uint16_t fixed_region_size_ = 0;
  uint16_t var_column_count_ = 0;
};

}  // namespace slate
