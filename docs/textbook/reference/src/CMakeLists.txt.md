# `src/CMakeLists.txt`

**Why it exists.** Divides the engine into eleven static libraries and says which may use which.

| Library | Files | Links to (`PUBLIC`) |
|---|---|---|
| `slate_common` | `common/` | nothing |
| `slate_storage` | `storage/disk`, `storage/page`, `storage/tuple`, `catalog/schema.cpp` | common |
| `slate_buffer` | `buffer/` | storage |
| `slate_recovery` | `recovery/` | buffer |
| `slate_table` | `storage/table`, `catalog/catalog.cpp` | buffer, recovery |
| `slate_index` | `index/` | table, recovery |
| `slate_concurrency` | `concurrency/` | table, recovery |
| `slate_engine` | `engine/` | table, recovery, concurrency, index |
| `slate_parser` | `parser/` | common |
| `slate_planner` | `planner/` | parser, table |
| `slate_execution` | `execution/` | planner, concurrency |
| `slate` | `api/` | execution, engine |

**`PUBLIC`, `PRIVATE`, `INTERFACE`.** What a library links `PUBLIC` is also passed on to those who link to it.

**The comment in it is not right (R-28).** It says private linkage makes it impossible for upper layers to reach storage internals. In fact all links are `PUBLIC`, and `slate_common` makes the whole of `src/` an include directory for everybody. So any file can include any header; only calling a function that is not linked fails, and with static libraries sometimes not even that.

**Why so many libraries?** A circle in the dependencies shows itself. When recovery needed the tree, which builds on recovery, the linker said so, and a function passed in from the engine solved it.
