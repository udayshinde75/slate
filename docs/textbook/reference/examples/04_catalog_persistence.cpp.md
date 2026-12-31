# `examples/04_catalog_persistence.cpp`

**Why it exists.** Shows that a database describes itself: one process writes a table, another, which knows only the path, finds and reads it. The number 04 comes from the phase in which it was written; examples 01 to 03 are not in the repository.

It uses the lower layers (`DiskManager`, `BufferPoolManager`, `Catalog`) without engine and log. It is therefore *not* a model for programs: without a log there is no recovery. For those, see the example at [`database.h`](../src/api/database.h.md).

### `Stack`

<!--facts-->**Where** [04_catalog_persistence.cpp:20–40](../../../../examples/04_catalog_persistence.cpp#L20)<!--/facts-->

The three layers in one object. `Close` destroys them from top to bottom.

| Function | Defined | What it does |
|---|---|---|
| `Stack::Open`, `Stack::Close` | [04_catalog_persistence.cpp:25–33](../../../../examples/04_catalog_persistence.cpp#L25), [04_catalog_persistence.cpp:34–39](../../../../examples/04_catalog_persistence.cpp#L34) | Build up, tear down. |
| `Write` | [04_catalog_persistence.cpp:42–76](../../../../examples/04_catalog_persistence.cpp#L42) | Creates `employees` with four rows. |
| `Read` | [04_catalog_persistence.cpp:78–101](../../../../examples/04_catalog_persistence.cpp#L78) | Lists all tables and rows. |
| `main` | [04_catalog_persistence.cpp:105–112](../../../../examples/04_catalog_persistence.cpp#L105) | `write` or `read`. |
