# `src/storage/page/page_layout.h`

**Why it exists.** What all pages have in common: 24 bytes at the front, and how numbers are stored. **Used by** everything that touches a page. **Implemented in** [`page_layout.cpp`](page_layout.cpp.md).

**Why numbers are copied instead of casting the page to a struct.** `reinterpret_cast<PageHeader*>(buffer)` looks simpler and has three faults: the buffer may start at an address that does not suit the struct; the compiler may insert gaps between members, so the layout would depend on it; and reading an object that was never created is undefined behaviour. A `memcpy` of 4 bytes has none of them and compiles to a single load. [Chapter 3](../../../../03_cpp_foundations.md) shows the machine code.

**Byte order.** The comment says "little-endian", but `memcpy` uses the order *of the machine*. All supported processors are little-endian, so the difference is theoretical; on others, files could not be exchanged. A `static_assert(std::endian::native == std::endian::little)` would turn the assumption into a check.

### `PageType`

<!--facts-->**Where** [page_layout.h:49–59](../../../../../../src/storage/page/page_layout.h#L49)<!--/facts-->

What a page is: `kDatabaseHeader`, `kFree`, `kHeap`, `kBTreeInternal`, `kBTreeLeaf`. `kInvalid` marks space not yet used. `kOverflow`, `kFreeSpaceMap` and `kCatalog` are reserved and never written; catalog pages are ordinary heap pages. The numbers are part of the file format and must not change.

### `PageHeader`

<!--facts-->**Where** [page_layout.h:81–95](../../../../../../src/storage/page/page_layout.h#L81)<!--/facts-->

| Offset | Size | Member | Purpose |
|---|---|---|---|
| 0 | 4 | `checksum` | CRC32C over bytes 4 to the end |
| 4 | 4 | `page_id` | The page's own number |
| 8 | 8 | `lsn` | The last log record that changed the page |
| 16 | 2 | `page_type` | |
| 18 | 2 | `flags` | Unused |
| 20 | 4 | `reserved` | Unused |

- **`page_id` in the page** catches what a checksum cannot: a correct page in the wrong place. If the drive writes page 500 where 700 belongs, its checksum is right.
- **`lsn` is the hinge of recovery.** It decides whether a page may be written (the log first) and whether a log record must be repeated on it.

| Function | Defined | What it does |
|---|---|---|
| `LoadU16`, `LoadU32`, `LoadU64` | [page_layout.h:27–31](../../../../../../src/storage/page/page_layout.h#L27), [page_layout.h:32–36](../../../../../../src/storage/page/page_layout.h#L32), [page_layout.h:37–41](../../../../../../src/storage/page/page_layout.h#L37) | Reads a number at any address. |
| `StoreU16`, `StoreU32`, `StoreU64` | [page_layout.h:42](../../../../../../src/storage/page/page_layout.h#L42), [page_layout.h:43](../../../../../../src/storage/page/page_layout.h#L43), [page_layout.h:44](../../../../../../src/storage/page/page_layout.h#L44) | Writes one. |

## Tests

`tests/unit/storage/page_layout_test.cpp`: every field, unaligned addresses, a changed bit at any place in the page, misdirected pages.
