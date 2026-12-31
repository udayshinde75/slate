# `src/catalog/schema.h`

**Why it exists.** The description of a row: which columns, of which types, and where each lies in the bytes. **Used by** nearly everything above the pages.

### `Column`

<!--facts-->**Where** [schema.h:20–35](../../../../../src/catalog/schema.h#L20)<!--/facts-->

Name, type, `max_length` (for a decimal: digits and scale), whether `NULL` is allowed, and the default as text.

### `Schema`

<!--facts-->**Where** [schema.h:37–84](../../../../../src/catalog/schema.h#L37)<!--/facts-->

| Member | Purpose |
|---|---|
| `columns_` | In the order declared |
| `fixed_offsets_` | For each column of fixed width: its offset in the row |
| `var_indexes_` | For each of variable width: which of them it is |
| `fixed_region_size_`, `var_count_` | |

**Invariant.** The layout is computed once. All fixed columns come first, in one block, so a column's position does not depend on the values before it.

**R-3.** Offsets are 16-bit numbers and nothing checks that the sum fits. With 4,096 `DECIMAL` columns it overflows, and building a row writes past its buffer.

**Ownership.** An ordinary value: copied and moved freely. Copying a wide schema copies all names.

| Function | Defined | What it does |
|---|---|---|
| `Column::Fixed`, `Column::Varchar` | [schema.h:29–31](../../../../../src/catalog/schema.h#L29), [schema.h:32–34](../../../../../src/catalog/schema.h#L32) | Short ways of making a column. |
| `Schema::Schema` | [schema.h:44](../../../../../src/catalog/schema.h#L44) | Empty; private from columns. |
| `Schema::ForQuery` | [schema.h:50–54](../../../../../src/catalog/schema.h#L50) | For results of queries, where names may repeat. Checks nothing. |
| `Schema::column_count`, `Schema::column`, `Schema::columns` | [schema.h:56](../../../../../src/catalog/schema.h#L56), [schema.h:57](../../../../../src/catalog/schema.h#L57), [schema.h:58](../../../../../src/catalog/schema.h#L58) | Queries. |
| `Schema::null_bitmap_bytes` | [schema.h:63](../../../../../src/catalog/schema.h#L63) | One bit per column, rounded up. |
| `Schema::fixed_region_size`, `Schema::var_column_count`, `Schema::fixed_offset`, `Schema::var_index`, `Schema::all_fixed` | [schema.h:64](../../../../../src/catalog/schema.h#L64), [schema.h:65](../../../../../src/catalog/schema.h#L65), [schema.h:68](../../../../../src/catalog/schema.h#L68), [schema.h:70](../../../../../src/catalog/schema.h#L70), [schema.h:73](../../../../../src/catalog/schema.h#L73) | The layout. |

## Tests

`tests/unit/catalog/`.
