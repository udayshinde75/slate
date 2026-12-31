# `src/catalog/schema.cpp`

**Why it exists.** Checks a table's definition and computes its layout.

### `Schema::Create`

<!--facts-->**Where** [schema.cpp:25–77](../../../../../src/catalog/schema.cpp#L25) · **Called by** `Binder::BindAlterTable`, `Binder::BindCreateTable`, `BuildOrDie`, `Catalog::Load`, `CopyTable`, `Fixture::Fixture`, `RunDml` · **Calls** `DecimalPrecision`, `DecimalScale`, `FixedTypeSize`, `IEquals`, `IsVariableLength`, `Status::InvalidArgument` · **Runs in the tests** 2,809<!--/facts-->

1. Each column has a name and a valid type; a decimal has valid digits.
2. No name twice, regardless of upper and lower case: each is compared with all before it, O(n²). For 4,096 columns that is eight million comparisons.
3. Offsets are added up, in `uint16_t` (**R-3**).

**Improvement.** Add up in `size_t` and refuse what does not fit in a page; a row that wide could never be stored anyway.

| Function | Defined | What it does |
|---|---|---|
| `IEquals` | [schema.cpp:12–21](../../../../../src/catalog/schema.cpp#L12) | Equal without regard to case, ASCII only. |
| `Schema::ColumnIndex` | [schema.cpp:79–84](../../../../../src/catalog/schema.cpp#L79) | Finds a column by name, linearly. |
| `Schema::ToString` | [schema.cpp:86–97](../../../../../src/catalog/schema.cpp#L86) | For messages and tests. |
