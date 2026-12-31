# `include/slate/value.h`

**Why it exists.** It defines what a SQL value is in memory. Every expression, row, index key and query result is made of `Value`s. The conversions between types are in [`value_cast`](../../src/common/value_cast.cpp.md), decimal arithmetic in [`decimal`](../../src/common/decimal.cpp.md), and the out-of-line members in [`value.cpp`](../../src/common/value.cpp.md).

## Types

### `TypeId`

<!--facts-->**Where** [value.h:23–36](../../../../../include/slate/value.h#L23)<!--/facts-->

Eleven SQL types and `kInvalid`. The numbers are written to disk, in the catalog and in log records, so new types go at the end. That is why `kDecimal`, added in 1.1.0, comes after the strings and not beside the other numbers. `kInvalid` doubles as the type of a bare `NULL` whose type is not known yet.

### `Value`

<!--facts-->**Where** [value.h:73–197](../../../../../include/slate/value.h#L73)<!--/facts-->

**Purpose.** One SQL value of any type, small enough to copy without thinking.

**Data members and layout** (24 bytes, alignment 8):

| Offset | Member | Purpose |
|--:|---|---|
| 0 | `TypeId type_` | Which union member is meaningful |
| 1 | `bool is_null_` | NULL is a flag, not a type: a NULL still knows it is an `INTEGER` |
| 2 | `uint8_t scale_` | Digits after the point of a DECIMAL; 0 otherwise |
| 8 | union, 16 bytes | The value itself |

**Invariants.** The union member matching `type_` is the active one. For a DECIMAL the magnitude is below 10³⁸ and the scale at most 38; the class trusts its callers for that. Two `static_assert`s hold it to 24 bytes and to being trivially copyable, so copying is a 24-byte move and destruction is nothing.

**Ownership.** A string value *borrows* its bytes: it holds a pointer and a length, and does not keep the bytes alive. This is the most important fact about the class. A value read from a page is valid while the page is pinned; one read from a row while the row lives. Anything that outlives its source must copy the bytes. The deleted `Varchar(std::string&&)` overloads turn the commonest mistake, building a value from a temporary string, into a compile error.

**Alternatives.** A `std::variant` with an owning `std::string` would be safe by construction, but larger, not trivially copyable, and would allocate for every long string in every operator. A columnar engine would not have a value type in its hot loops at all: it would keep typed arrays and process a column at a time.

**Threads.** Immutable in practice, so it can be read from any thread, provided the borrowed bytes are not being changed.

### `Value::DecimalBits`

<!--facts-->**Where** [value.h:176–179](../../../../../include/slate/value.h#L176)<!--/facts-->

A 128-bit integer as two 64-bit halves. An `__int128` member would need 16-byte alignment and make every `Value` 32 bytes, including the integers.

### `Value::StringRef`

<!--facts-->**Where** [value.h:183–186](../../../../../include/slate/value.h#L183)<!--/facts-->

A pointer and a 32-bit length. Named and not anonymous, because an anonymous struct inside an anonymous union is a compiler extension that `-Wpedantic` rejects.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `FixedTypeSize` | [value.h:47–59](../../../../../include/slate/value.h#L47) | Bytes the type takes in the fixed part of a row; 0 for strings and `kInvalid`. |
| `IsVariableLength` | [value.h:60](../../../../../include/slate/value.h#L60) | `FixedTypeSize(t) == 0`. True for `kInvalid` too, which callers must not rely on. |
| `IsFloating` | [value.h:61–63](../../../../../include/slate/value.h#L61) | FLOAT or DOUBLE. |
| `IsNumeric` | [value.h:64–67](../../../../../include/slate/value.h#L64) | Any number: whole, floating or DECIMAL. |
| `IsIntegral` | [value.h:69–71](../../../../../include/slate/value.h#L69) | INTEGER or BIGINT. |
| `Value::Value` | [value.h:75](../../../../../include/slate/value.h#L75) | An untyped NULL. |
| `Value::Null` | [value.h:77–82](../../../../../include/slate/value.h#L77) | A NULL of a given type. |
| `Value::Boolean` | [value.h:83](../../../../../include/slate/value.h#L83) | Builds a BOOLEAN. |
| `Value::Integer` | [value.h:84](../../../../../include/slate/value.h#L84) | Builds an INTEGER (32 bits). |
| `Value::BigInt` | [value.h:85](../../../../../include/slate/value.h#L85) | Builds a BIGINT (64 bits). |
| `Value::Float` | [value.h:86](../../../../../include/slate/value.h#L86) | Builds a FLOAT. |
| `Value::Double` | [value.h:87](../../../../../include/slate/value.h#L87) | Builds a DOUBLE. |
| `Value::Date` | [value.h:88](../../../../../include/slate/value.h#L88) | Builds a DATE from days since 1970-01-01. |
| `Value::Timestamp` | [value.h:89](../../../../../include/slate/value.h#L89) | Builds a TIMESTAMP from microseconds since the epoch, UTC. |
| `Value::type` | [value.h:130](../../../../../include/slate/value.h#L130) | The type. |
| `Value::IsNull` | [value.h:131](../../../../../include/slate/value.h#L131) | Whether it is NULL. |
| `Value::AsBoolean` | [value.h:135](../../../../../include/slate/value.h#L135) | Reads the union as a `bool`. Unchecked. |
| `Value::AsInteger` | [value.h:136](../../../../../include/slate/value.h#L136) | Reads the union as an `int32_t`. Unchecked; also used for DATE. |
| `Value::AsBigInt` | [value.h:137](../../../../../include/slate/value.h#L137) | Reads the union as an `int64_t`. Unchecked; also used for TIMESTAMP. |
| `Value::AsFloat` | [value.h:138](../../../../../include/slate/value.h#L138) | Reads the union as a `float`. Unchecked. |
| `Value::AsDouble` | [value.h:139](../../../../../include/slate/value.h#L139) | Reads the union as a `double`. Unchecked. |
| `Value::AsString` | [value.h:140](../../../../../include/slate/value.h#L140) | A view of the borrowed bytes. Unchecked. |
| `Value::scale` | [value.h:144](../../../../../include/slate/value.h#L144) | Digits after the point of a DECIMAL. |
| `Value::MakeStr` | [value.h:162–169](../../../../../include/slate/value.h#L162) | Shared by the three string constructors. Truncates the length to 32 bits, so a string of 4 GiB or more would be cut without an error. Rows are limited to a page long before that. |

The unchecked accessors have one precondition: not NULL, and a matching type. Reading the wrong member of a union is undefined behaviour in C++, and in practice gives the low bits of something else. That is the bug [`value_cast.h`](../../src/common/value_cast.h.md) exists to prevent.

### `Value::Decimal`

<!--facts-->**Where** [value.h:93–101](../../../../../include/slate/value.h#L93) · **Called by** `DecimalAdd`, `DecimalDivide`, `DecimalFromInteger`, `DecimalNegate`, `DecodeKey`, `Make`, `RoundDecimal`, `TupleRef::GetValue`, `Zero` · **Runs in the tests** 547,804<!--/facts-->

Builds a DECIMAL from an unscaled 128-bit integer and a scale: `Decimal(1999, 2)` is 19.99. The integer is converted to unsigned, which keeps the two's-complement bits, and split into halves. Checks nothing.

### `Value::AsDecimal`

<!--facts-->**Where** [value.h:141–143](../../../../../include/slate/value.h#L141) · **Called by** `AddSigned`, `CastValue`, `ConvertBound`, `DecimalAdd`, `DecimalCompare`, `DecimalCompareDouble`, `DecimalDivide`, `DecimalFit`, `DecimalHashText` and 11 more · **Runs in the tests** 1,650,429<!--/facts-->

Reassembles the two halves and converts back to signed. The conversion from an out-of-range unsigned value is modular in C++20, so this is well defined, unlike the same code in C++17, where it was implementation-defined.

### `Value::Varchar`, `Value::Text`, `Value::Blob`

<!--facts-->**Where** [value.h:106](../../../../../include/slate/value.h#L106), [value.h:118](../../../../../include/slate/value.h#L118), [value.h:126](../../../../../include/slate/value.h#L126) · **Called by** `AggregateExecutor::Init`, `AggregateState::Extreme`, `CastValue`, `Catalog::CreateView`, `Catalog::SetConstraints`, `Catalog::WriteColumnRows`, `Catalog::WriteIndexRow`, `Catalog::WriteTableRow`, `DecodeKey` and 10 more · **Calls** `Value::MakeStr` · **Runs in the tests** 2,624,219, 10<!--/facts-->

<!--facts-->**Where** [value.h:107](../../../../../include/slate/value.h#L107), [value.h:119](../../../../../include/slate/value.h#L119), [value.h:127](../../../../../include/slate/value.h#L127) · **Called by** `CastValue`, `DecodeKey`, `TupleRef::GetValue` · **Calls** `Value::MakeStr` · **Runs in the tests** 56, 0<!--/facts-->

<!--facts-->**Where** [value.h:108](../../../../../include/slate/value.h#L108), [value.h:120](../../../../../include/slate/value.h#L120), [value.h:128](../../../../../include/slate/value.h#L128) · **Called by** `CastValue`, `DecodeKey`, `TupleRef::GetValue` · **Calls** `Value::MakeStr` · **Runs in the tests** 8, 0<!--/facts-->

Each has three overloads: from a `string_view` (borrows), from a `const char*` (so that literals work), and from `std::string&&` (deleted). Without the `const char*` overload a literal could convert equally well to `string_view` or `string`, and the call would be ambiguous. Passing a named `std::string` picks the `string_view` overload.

## Tests

There is no separate suite for `Value`: `tuple_test`, `key_codec_test`, `executor_test` and `sql_correctness_test` exercise it. `scripts/checks/compare_queries.py` compares its semantics with SQLite.
