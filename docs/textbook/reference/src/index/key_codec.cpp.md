# `src/index/key_codec.cpp`

**Why it exists.** The encodings of [`key_codec.h`](key_codec.h.md).

### `EncodeKey`

<!--facts-->**Where** [key_codec.cpp:79–141](../../../../../src/index/key_codec.cpp#L79), [key_codec.cpp:143–145](../../../../../src/index/key_codec.cpp#L143) · **Called by** `EncodeIndexEntry`, `EncodeKeyFromTuple`, `Fixture::Key`, `IndexScanExecutor::EncodePartial` · **Calls** `AppendBigEndian`, `AppendBytes`, `AppendDouble`, `AppendFloat`, `AppendSigned`, `DecimalFit`, `KeySchema::columns`, `Status::Internal`, `Status::OutOfRange` and 8 more · **Runs in the tests** 1,617,131, 1,078,205<!--/facts-->

For each key column: null mark, then the value by type, then, if descending, all bytes of the field inverted. `col.column` is the position in `values`, not in the key.

**Precondition not checked:** the value has the column's type. `AsInteger` on another type stops the program (`SLATE_CHECK`), so the binder must have converted it.

**Worked example.** `(INTEGER 5, VARCHAR 'ab')`: `01 80 00 00 05` `01 61 62 00 00`. For `(-1, …)`: `01 7F FF FF FF`, smaller at the second byte.

**Cost.** O(length), with several growths of the vector; a `reserve` would save them. Bytes are appended one by one.

### `DecodeKey`

<!--facts-->**Where** [key_codec.cpp:169–282](../../../../../src/index/key_codec.cpp#L169) · **Called by** `IndexScanExecutor::Next` · **Calls** `DecimalScale`, `DecodeKey::operator()`, `FixedTypeSize`, `KeySchema::column_count`, `KeySchema::columns`, `ReadBigEndian`, `Status::Corruption`, `Status::Internal`, `Value::BigInt` and 11 more · **Runs in the tests** 145,021<!--/facts-->

The way back, for reading values straight from the index. Texts are unescaped into `arena`, and the values point there. That is why the arena reserves its space first: with short strings the characters lie *inside* the `std::string` object, and moving the vector's contents would leave the pointers dangling.

**Worth noticing.** The reservation helps for the one call. A second call with the same arena reserves again and may move the strings of the first. The executor uses a fresh arena per row; anybody else must do the same.

**Errors.** Everything that cannot come from `EncodeKey` is `kCorruption`.

### `AppendDouble`

<!--facts-->**Where** [key_codec.cpp:32–44](../../../../../src/index/key_codec.cpp#L32) · **Called by** `EncodeKey` · **Calls** `AppendBigEndian` · **Runs in the tests** 82,620<!--/facts-->

Two values need care: `-0.0` equals `0.0` but has other bits, and NaN has many bit patterns. Both are brought to one form first. `if (value == 0.0) value = 0.0;` looks like a joke and is the correction of the first.

### `EncodeKeyFromTuple`

<!--facts-->**Where** [key_codec.cpp:147–157](../../../../../src/index/key_codec.cpp#L147) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `EncodeKey`, `Schema::column_count`, `TupleRef::GetValue` · **Runs in the tests** 0<!--/facts-->

Reads *all* columns of a tuple and encodes the key columns. Reading only those needed would be cheaper for wide tables.

| Function | Defined | What it does |
|---|---|---|
| `KeySchema::Create` | [key_codec.cpp:68–77](../../../../../src/index/key_codec.cpp#L68) | Checks count and types. |
| `AppendRid` | [key_codec.cpp:284–290](../../../../../src/index/key_codec.cpp#L284) | Appends page and slot. This makes keys of non-unique indexes distinct. |
| `CompareKeys` | [key_codec.cpp:292–300](../../../../../src/index/key_codec.cpp#L292) | `memcmp` over the common length, then the shorter first. |
| `AppendBigEndian` | [key_codec.cpp:14–19](../../../../../src/index/key_codec.cpp#L14) | Highest byte first. |
| `AppendSigned` | [key_codec.cpp:23–27](../../../../../src/index/key_codec.cpp#L23) | Sign bit flipped. |
| `AppendFloat` | [key_codec.cpp:46–53](../../../../../src/index/key_codec.cpp#L46) | As `AppendDouble`, 4 bytes. |
| `AppendBytes` | [key_codec.cpp:57–64](../../../../../src/index/key_codec.cpp#L57) | Escaped, with the end mark. |
| `ReadBigEndian` | [key_codec.cpp:161–165](../../../../../src/index/key_codec.cpp#L161) | The reverse. |

## Tests

`key_codec_test.cpp`.
