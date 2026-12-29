#include "schema.h"

#include "../common/decimal.h"
#include "../common/macros.h"

#include <algorithm>
#include <cctype>

namespace slate {
namespace {

bool IEquals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

}  // namespace

Result<Schema> Schema::Create(std::vector<Column> columns) {
  if (columns.empty()) return Status::InvalidArgument("a table needs at least one column");
  if (columns.size() > 0xFFFF) return Status::InvalidArgument("too many columns");

  for (size_t i = 0; i < columns.size(); ++i) {
    if (columns[i].type == TypeId::kInvalid) {
      return Status::InvalidArgument("column '" + columns[i].name + "' has no type");
    }
    const uint32_t length = columns[i].max_length;
    if (columns[i].type == TypeId::kDecimal &&
        (DecimalPrecision(length) < 1 || DecimalPrecision(length) > kMaxDecimalDigits ||
         DecimalScale(length) > DecimalPrecision(length))) {
      return Status::InvalidArgument("column '" + columns[i].name +
                                     "' has no valid DECIMAL precision and scale");
    }
    if (columns[i].name.empty()) {
      return Status::InvalidArgument("column " + std::to_string(i) + " has no name");
    }
    for (size_t j = 0; j < i; ++j) {
      if (IEquals(columns[i].name, columns[j].name)) {
        return Status::InvalidArgument("duplicate column name '" + columns[i].name + "'");
      }
    }
  }

  Schema s;
  s.columns_ = std::move(columns);
  const size_t n = s.columns_.size();
  s.fixed_offsets_.assign(n, 0);
  s.var_indices_.assign(n, 0);
  s.null_bitmap_bytes_ = static_cast<uint16_t>((n + 7) / 8);

  // Fixed-width columns first, in declaration order, then the variable ones.
  // Declaration order is preserved within each group so the layout is stable
  // and predictable when reading a hex dump.
  uint16_t offset = 0;
  for (column_id_t i = 0; i < static_cast<column_id_t>(n); ++i) {
    if (!IsVariableLength(s.columns_[i].type)) {
      s.fixed_offsets_[i] = offset;
      offset += FixedTypeSize(s.columns_[i].type);
    }
  }
  s.fixed_region_size_ = offset;

  uint16_t var_slot = 0;
  for (column_id_t i = 0; i < static_cast<column_id_t>(n); ++i) {
    if (IsVariableLength(s.columns_[i].type)) {
      s.var_indices_[i] = var_slot++;
    }
  }
  s.var_column_count_ = var_slot;
  return s;
}

Result<column_id_t> Schema::ColumnIndex(std::string_view name) const {
  for (size_t i = 0; i < columns_.size(); ++i) {
    if (IEquals(columns_[i].name, name)) return static_cast<column_id_t>(i);
  }
  return Status::NotFound("no such column: " + std::string{name});
}

std::string Schema::ToString() const {
  std::string out = "(";
  for (size_t i = 0; i < columns_.size(); ++i) {
    if (i > 0) out += ", ";
    out += columns_[i].name;
    out += ' ';
    out += TypeText(columns_[i].type, columns_[i].max_length);
    if (!columns_[i].nullable) out += " NOT NULL";
  }
  out += ")";
  return out;
}

}  // namespace slate
