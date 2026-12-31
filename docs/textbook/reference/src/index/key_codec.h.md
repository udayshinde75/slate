# `src/index/key_codec.h`

**Why it exists.** An index orders rows by one or more columns, each with its own type, direction and place for `NULL`. Instead of teaching the tree all that, a key is translated into a string of bytes whose *byte order* is the wanted order. The tree then has a single comparison, `memcmp`. **Used by** the tree, the engine, planner and executor. [Chapter 8](../../../08_indexing_and_bplus_trees.md) explains each encoding with examples.

**The rule everything depends on:** `sign(memcmp(E(a), E(b))) = sign(compare(a, b))`.

| Type | Encoding | Why |
|---|---|---|
| Null mark | `00` null, `01` value (`FF` for null last) | `NULL` sorts at one end |
| Boolean | 1 byte | |
| Integer, date | 4 bytes, highest first, sign bit flipped | `-1` is `FFFFFFFF` in memory and would come after `0` |
| Bigint, timestamp | 8 bytes, likewise | |
| Float, double | IEEE bits; negative: all flipped, positive: the sign only | Negative numbers run backwards in IEEE |
| Decimal | 16 bytes, highest first, sign flipped | All values in a column have the same scale |
| Text, blob | the bytes, `00` → `00 FF`, end `00 00` | The end sorts before every continuation |
| `DESC` | all of the above inverted | Reverses the order |

**Alternative:** a comparison function per column type. The keys would be shorter and need no translating, but each comparison would branch over types. With encoded keys, a search in a node is a loop over `memcmp`.

**Out of date in the comments:** "Decoding is deliberately absent" (it is there, and used for index-only reads), and `kMaxKeySize` = 1,000, which only a test uses. The real limit is in `BPlusTree::Insert`: 4,062 bytes.

### `SortOrder`, `NullOrder`

<!--facts-->**Where** [key_codec.h:65](../../../../../src/index/key_codec.h#L65)<!--/facts-->

<!--facts-->**Where** [key_codec.h:66](../../../../../src/index/key_codec.h#L66)<!--/facts-->

Direction, and where `NULL` goes. SQL in Slate offers no way to choose either for an index; `CREATE INDEX` always uses the defaults. Tests cover the rest.

### `KeyColumn`

<!--facts-->**Where** [key_codec.h:68–74](../../../../../src/index/key_codec.h#L68)<!--/facts-->

Column number, type, direction, place of nulls, and the length, which for a decimal contains its scale.

### `KeySchema`

<!--facts-->**Where** [key_codec.h:77–91](../../../../../src/index/key_codec.h#L77)<!--/facts-->

The definition of a key. An *empty* one is allowed: recovery opens trees by their root page alone, with keys that are encoded already. **Invariant** of one made by `Create`: 1–32 columns, each with a type.

| Function | Defined | What it does |
|---|---|---|
| `KeySchema::KeySchema` | [key_codec.h:82](../../../../../src/index/key_codec.h#L82), [key_codec.h:89](../../../../../src/index/key_codec.h#L89) | Empty; private from columns. |
| `KeySchema::columns`, `KeySchema::column_count` | [key_codec.h:85](../../../../../src/index/key_codec.h#L85), [key_codec.h:86](../../../../../src/index/key_codec.h#L86) | Queries. |

## Tests

`tests/unit/index/key_codec_test.cpp`: for each type, the order of many pairs is compared with the order of their encodings. That test found the case of −0.0.
