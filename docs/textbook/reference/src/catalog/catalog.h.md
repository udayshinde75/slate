# `src/catalog/catalog.h`

**Why it exists.** Knows which tables, indexes, constraints and views exist and where they lie. **Used by** engine, planner, executor. **Implemented in** [`catalog.cpp`](catalog.cpp.md).

**The catalog is stored in tables of its own.**

| Table | One row per |
|---|---|
| `slate_tables` | table |
| `slate_columns` | column |
| `slate_indexes` | index |
| `slate_constraints` | `CHECK` or foreign key |
| `slate_views` | view |

So DDL is rolled back, logged and recovered by the same code as data, and `SELECT * FROM slate_tables` works. **The circle** "to read a table one needs the catalog" is broken twice: these five schemas are fixed in the code, and the header of the file says where `slate_tables` begins.

**In memory** there is a second copy, in maps. Lookups never read a page.

### `Catalog`

<!--facts-->**Where** [catalog.h:153–275](../../../../../src/catalog/catalog.h#L153)<!--/facts-->

| Member | Purpose |
|---|---|
| `tables_`, `name_index_` | By number, and number by name |
| `indexes_`, `index_name_index_` | The same for indexes |
| `views_` | By name |
| `next_oid_`, `next_index_oid_` | |
| `catalog_txn_` | For changes without a transaction: always counted as committed |
| `change_latch_` | Changes take turns |
| `version_` | Counts up with each change; meant for stored plans, of which there are none yet |

**Threads: a rule instead of a lock.** Any number may look things up at once, *as long as nobody changes anything*. The SQL layer guarantees that with the lock on table number 1. Pointers that a lookup returned are valid until the next change; `Reload` makes all of them invalid.

**Alternative:** immutable copies of the catalog behind a `shared_ptr`, replaced as a whole. Readers would then never wait for DDL.

### `IndexInfo`, `CheckInfo`, `ForeignKeyInfo`, `ViewInfo`

<!--facts-->**Where** [catalog.h:76–84](../../../../../src/catalog/catalog.h#L76)<!--/facts-->

<!--facts-->**Where** [catalog.h:88–91](../../../../../src/catalog/catalog.h#L88)<!--/facts-->

<!--facts-->**Where** [catalog.h:94–102](../../../../../src/catalog/catalog.h#L94)<!--/facts-->

<!--facts-->**Where** [catalog.h:104–108](../../../../../src/catalog/catalog.h#L104)<!--/facts-->

What the rows of the system tables say, as structures. Conditions and views are kept as *text* and parsed on each use: simple and robust against changes of internal formats, at the price of time per statement.

### `TableInfo`

<!--facts-->**Where** [catalog.h:110–128](../../../../../src/catalog/catalog.h#L110)<!--/facts-->

A table with its heap, constraints and `row_estimate`, a rough number of rows for the planner. It is kept up by `INSERT` and `DELETE`, not by a rollback. `mutable` and atomic, since it changes through constant pointers from several threads.

### `StorageRef`, `DdlChanges`

<!--facts-->**Where** [catalog.h:132–135](../../../../../src/catalog/catalog.h#L132)<!--/facts-->

<!--facts-->**Where** [catalog.h:140–144](../../../../../src/catalog/catalog.h#L140)<!--/facts-->

Which storage a transaction has made and discarded. It is freed only after the end: what was dropped after commit, what was made after rollback.

| Function | Defined | What it does |
|---|---|---|
| `TableInfo::AdjustRowEstimate` | [catalog.h:123–127](../../../../../src/catalog/catalog.h#L123) | Adds, if anybody has counted before. |
| `Catalog::Catalog` | [catalog.h:159](../../../../../src/catalog/catalog.h#L159), [catalog.h:241](../../../../../src/catalog/catalog.h#L241) | Private; no copying. |
| `Catalog::operator=` | [catalog.h:160](../../../../../src/catalog/catalog.h#L160) | No copying. |
| `Catalog::version` | [catalog.h:225–227](../../../../../src/catalog/catalog.h#L225) | See above. |

## Tests

`tests/unit/catalog/catalog_test.cpp`.
