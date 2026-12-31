# `src/storage/tuple/tuple.cpp`

**Why it exists.** Turns values into a row's bytes and back.

```
| header 24 | null bits | fixed-width columns | var offsets (n+1) × 2 | variable data |
```

All fixed-width columns come first, whatever their order in the table. So a column's position is a constant, worked out once by the [`Schema`](../../catalog/schema.cpp.md), and reading a column costs O(1) even behind ten strings.

The offset array has one entry more than there are variable columns. Then *every* length is `offset[i+1] − offset[i]`, without a special case for the last one.

**Worked example.** `(id INTEGER, name VARCHAR, age INTEGER, city VARCHAR)` with `(7, 'Ada', NULL, 'Rom')`:

| Bytes | Content |
|---|---|
| 0–23 | header |
| 24 | null bits `00000100`: column 2 |
| 25–28 | `id` = 7 |
| 29–32 | `age`: zeros |
| 33–38 | offsets 39, 42, 45 |
| 39–41 | `Ada` |
| 42–44 | `Rom` |

45 bytes, 24 of them header.

### `Tuple::Build`

<!--facts-->**Where** [tuple.cpp:58–156](../../../../../../src/storage/tuple/tuple.cpp#L58) · **Called by** `Catalog::CreateView`, `Catalog::SetConstraints`, `Catalog::WriteColumnRows`, `Catalog::WriteIndexRow`, `Catalog::WriteTableRow`, `InsertRow`, `RowWriter::Update`, `Run` · **Calls** `DecimalFit`, `FixedRegionOffset`, `IsVariableLength`, `NullBitmapOffset`, `Schema::column`, `Schema::column_count`, `Schema::fixed_offset`, `Schema::var_index`, `SetBit` and 17 more · **Runs in the tests** 259,241<!--/facts-->

1. As many values as columns?
2. First pass: check `NOT NULL` and `VARCHAR(n)` (in characters, not bytes) and add up the lengths.
3. One allocation of exactly this size, zeroed.
4. Second pass: write. A NULL string also records its offset, or all later lengths would be wrong.

**Requires** values of exactly the columns' types; `CoerceRow` sees to that. A wrong type hits a `SLATE_ASSERT` in `Value`, i.e. only in debug builds.

**The message "value of length …"** states bytes, while the limit counts characters. For `'ééé'` in a `VARCHAR(2)` it says 6, not 3.

**Confirmed bug (R-3): too many columns.** Offsets are 16 bits, also in the `Schema`. A table with 4,096 `DECIMAL(5,2)` columns has a fixed region of 65,536 bytes, which becomes 0. `Build` allocates far too little and writes beyond the end. The address sanitizer reports a heap overflow at line 147. An upper limit for the row's size in `Schema::Create` would close the hole.

### `TupleRef::GetValue`

<!--facts-->**Where** [tuple.cpp:169–219](../../../../../../src/storage/tuple/tuple.cpp#L169) · **Called by** `Catalog::DeleteRows`, `Catalog::Load`, `Catalog::LoadConstraints`, `Catalog::LoadIndexes`, `Catalog::LoadViews`, `EncodeKeyFromTuple`, `Run`, `SeqScanExecutor::Next`, `SeqScanExecutor::NextWithRid` and 2 more · **Calls** `DecimalScale`, `FixedRegionOffset`, `IsVariableLength`, `LoadU16`, `LoadU32`, `LoadU64`, `Schema::column`, `Schema::column_count`, `Schema::fixed_offset` and 18 more · **Runs in the tests** 5,958,610<!--/facts-->

Null bit, then by type. Variable-length: the two offsets are checked against each other and the row's length. Fixed-width: *not* checked. A truncated row would be read beyond its end; `Validate` exists for that, but is **never called by the engine**, only by tests. The comment "Called on every decode of untrusted bytes" is not true. The page's checksum makes the case unlikely.

| Function | Defined | What it does |
|---|---|---|
| `NullBitmapOffset`, `FixedRegionOffset`, `VarOffsetArrayOffset`, `VarDataOffset` | [tuple.cpp:18](../../../../../../src/storage/tuple/tuple.cpp#L18), [tuple.cpp:20–22](../../../../../../src/storage/tuple/tuple.cpp#L20), [tuple.cpp:23–25](../../../../../../src/storage/tuple/tuple.cpp#L23), [tuple.cpp:26–29](../../../../../../src/storage/tuple/tuple.cpp#L26) | Where each part begins. |
| `TestBit`, `SetBit` | [tuple.cpp:31–33](../../../../../../src/storage/tuple/tuple.cpp#L31), [tuple.cpp:34–36](../../../../../../src/storage/tuple/tuple.cpp#L34) | One bit in the null bits. |
| `TupleHeader::Decode` | [tuple.cpp:40–48](../../../../../../src/storage/tuple/tuple.cpp#L40) | Reads the header. |
| `TupleHeader::Encode` | [tuple.cpp:50–56](../../../../../../src/storage/tuple/tuple.cpp#L50) | Writes it. |
| `Tuple::Copy` | [tuple.cpp:158–162](../../../../../../src/storage/tuple/tuple.cpp#L158) | A row from bytes. |
| `TupleRef::IsNull` | [tuple.cpp:164–167](../../../../../../src/storage/tuple/tuple.cpp#L164) | One bit. |
| `TupleRef::Validate` | [tuple.cpp:221–247](../../../../../../src/storage/tuple/tuple.cpp#L221) | Long enough, offsets rising and inside the row. |
| `TupleRef::ToString` | [tuple.cpp:249–258](../../../../../../src/storage/tuple/tuple.cpp#L249) | All values, for diagnosis. |
