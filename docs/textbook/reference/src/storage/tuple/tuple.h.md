# `src/storage/tuple/tuple.h`

**Why it exists.** The address of a row (`RID`), and how a row looks as bytes. **Used by** nearly everything above. **Implemented in** [`tuple.cpp`](tuple.cpp.md), where the layout is drawn.

### `RID`

<!--facts-->**Where** [tuple.h:20–42](../../../../../../src/storage/tuple/tuple.h#L20)<!--/facts-->

Page number and slot. *Record identifier.* Valid as long as the row exists, even if it moves; every index relies on that. Encoded in 6 bytes, though 8 in memory because of alignment. Sorted by page, then slot, which is the order on disk.

### `RidHash`

<!--facts-->**Where** [tuple.h:44–48](../../../../../../src/storage/tuple/tuple.h#L44)<!--/facts-->

Lets a `RID` be a key in hash containers: both numbers side by side in 64 bits.

### `TupleFlags`

<!--facts-->**Where** [tuple.h:66–75](../../../../../../src/storage/tuple/tuple.h#L66)<!--/facts-->

`kFlagForwardTarget`: these bytes are the *moved copy* of a row. A scan would otherwise meet the row twice, at its address and at its new place. Scans skip marked copies.

### `TupleHeader`

<!--facts-->**Where** [tuple.h:77–87](../../../../../../src/storage/tuple/tuple.h#L77)<!--/facts-->

24 bytes at the front of every row: `xmin`, `xmax`, `next_version`, `flags`.

The first three are meant for multi-version concurrency, which Slate does not have; they are always empty. **Verified:** only `flags` is ever read by the engine. The comment gives the reason for reserving them: changing the format later would invalidate every file. The other side of the scale: 22 useless bytes per row. For a row of two integers (24 + 1 + 8 + 2 = 35 bytes) that is almost two thirds, not the "2 %" of the comment, which assumes rows of 1 KB.

### `TupleRef`

<!--facts-->**Where** [tuple.h:94–116](../../../../../../src/storage/tuple/tuple.h#L94)<!--/facts-->

**Purpose.** A view of an encoded row. Copyable, 16 bytes, owns nothing. Strings that `GetValue` returns point into the same bytes: valid only as long as the page is held.

### `Tuple`

<!--facts-->**Where** [tuple.h:119–145](../../../../../../src/storage/tuple/tuple.h#L119)<!--/facts-->

**Purpose.** A row that owns its bytes (a `vector`). Converts to `TupleRef` by itself, so functions need to accept only that; the same relation as between `std::string` and `std::string_view`, with the same danger: `TupleRef r = MakeTuple();` points to nothing.

| Function | Defined | What it does |
|---|---|---|
| `RID::IsValid` | [tuple.h:24](../../../../../../src/storage/tuple/tuple.h#L24) | Is there a page number? |
| `RID::operator==` | [tuple.h:25–27](../../../../../../src/storage/tuple/tuple.h#L25) | Equality. |
| `RID::operator<` | [tuple.h:28–30](../../../../../../src/storage/tuple/tuple.h#L28) | Order by page, then slot. |
| `RID::ToString` | [tuple.h:31–33](../../../../../../src/storage/tuple/tuple.h#L31) | `(page,slot)`. |
| `RID::Encode` | [tuple.h:35–38](../../../../../../src/storage/tuple/tuple.h#L35) | 6 bytes. |
| `RID::Decode` | [tuple.h:39–41](../../../../../../src/storage/tuple/tuple.h#L39) | And back. |
| `RidHash::operator()` | [tuple.h:45–47](../../../../../../src/storage/tuple/tuple.h#L45) | The hash. |
| `TupleRef::TupleRef` | [tuple.h:96](../../../../../../src/storage/tuple/tuple.h#L96), [tuple.h:97](../../../../../../src/storage/tuple/tuple.h#L97) | Wraps bytes. |
| `TupleRef::bytes`, `TupleRef::size`, `TupleRef::empty` | [tuple.h:99](../../../../../../src/storage/tuple/tuple.h#L99), [tuple.h:100](../../../../../../src/storage/tuple/tuple.h#L100), [tuple.h:101](../../../../../../src/storage/tuple/tuple.h#L101) | About the bytes. |
| `TupleRef::header` | [tuple.h:103](../../../../../../src/storage/tuple/tuple.h#L103) | Decodes the header; aborts if there are fewer than 24 bytes. |
| `Tuple::Tuple` | [tuple.h:121](../../../../../../src/storage/tuple/tuple.h#L121) | Empty. |
| `Tuple::ref` | [tuple.h:126](../../../../../../src/storage/tuple/tuple.h#L126) | A view of itself. |
| `Tuple::operator TupleRef` | [tuple.h:127](../../../../../../src/storage/tuple/tuple.h#L127) | The same, implicitly. |
| `Tuple::bytes`, `Tuple::mutable_bytes`, `Tuple::size`, `Tuple::empty` | [tuple.h:129](../../../../../../src/storage/tuple/tuple.h#L129), [tuple.h:130](../../../../../../src/storage/tuple/tuple.h#L130), [tuple.h:131](../../../../../../src/storage/tuple/tuple.h#L131), [tuple.h:132](../../../../../../src/storage/tuple/tuple.h#L132) | About the bytes. |
| `Tuple::IsNull`, `Tuple::GetValue`, `Tuple::header`, `Tuple::ToString` | [tuple.h:134](../../../../../../src/storage/tuple/tuple.h#L134), [tuple.h:135–137](../../../../../../src/storage/tuple/tuple.h#L135), [tuple.h:138](../../../../../../src/storage/tuple/tuple.h#L138), [tuple.h:141](../../../../../../src/storage/tuple/tuple.h#L141) | Passed on to the view. |
| `Tuple::SetHeader` | [tuple.h:139](../../../../../../src/storage/tuple/tuple.h#L139) | Overwrites the first 24 bytes. |

## Tests

`tests/unit/storage/tuple_test.cpp`: every type, NULL in every position, empty strings, truncated and random bytes.
