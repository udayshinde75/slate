# `src/catalog/catalog.cpp`

**Why it exists.** The catalog of [`catalog.h`](catalog.h.md).

### `Catalog::Bootstrap`

<!--facts-->**Where** [catalog.cpp:163–187](../../../../../src/catalog/catalog.cpp#L163) · **Called by** `Catalog::Open` · **Calls** `BufferPoolManager::FlushAll`, `Catalog::WriteColumnRows`, `Catalog::WriteTableRow`, `DiskManager::Checkpoint`, `DiskManager::mutable_header`, `Lower`, `TableHeap::Create`, `TableHeap::first_page_id` · **Runs in the tests** 524<!--/facts-->

For a new database: create five heaps, then describe them *in themselves*, then flush, then write the header with the place of `slate_tables`.

**The last step is the commit.** A crash before it leaves a file without a catalog; the next opening begins anew. Not logged, because the log is attached later.

### `Catalog::Load`

<!--facts-->**Where** [catalog.cpp:222–335](../../../../../src/catalog/catalog.cpp#L222) · **Called by** `Catalog::Open`, `Catalog::Reload` · **Calls** `Catalog::LoadConstraints`, `Catalog::LoadIndexes`, `Catalog::LoadViews`, `DiskManager::header`, `Lower`, `Schema::Create`, `Schema::column_count`, `Status::Corruption`, `SysColumnsSchema` and 13 more · **Runs in the tests** 366<!--/facts-->

1. Read `slate_tables`, with its built-in schema, from the place in the header.
2. Create a `TableInfo` for each row.
3. Read `slate_columns`, collect by table, sort by position, build schemas.
4. Indexes, constraints, views.
5. A table without columns means damage.

Every value that comes from the file and is used as a number in an array or an enumeration is checked first. Wrong ones give `kCorruption` and no crash.

### `Catalog::AddMissingSystemTables`

<!--facts-->**Where** [catalog.cpp:189–217](../../../../../src/catalog/catalog.cpp#L189) · **Called by** `Engine::Open` · **Calls** `Catalog::CatalogTxn`, `Catalog::DeleteRows`, `Catalog::WriteColumnRows`, `Catalog::WriteTableRow`, `Status::AlreadyExists`, `TableHeap::Create`, `TableHeap::first_page_id` · **Runs in the tests** 1<!--/facts-->

For files of format 2, which know no constraints and views. The row in `slate_tables` is written last; an interruption leaves only superfluous column rows, which are deleted at the next attempt. If the user has a table of that name, it refuses.

### `Catalog::CreateTable`

<!--facts-->**Where** [catalog.cpp:738–785](../../../../../src/catalog/catalog.cpp#L738) · **Called by** `CopyTable`, `RunDml` · **Calls** `Catalog::CatalogTxn`, `Catalog::DeleteRows`, `Catalog::WriteColumnRows`, `Catalog::WriteTableRow`, `IsSystemTable`, `Lower`, `Schema::column_count`, `Status::AlreadyExists`, `Status::InvalidArgument` and 2 more · **Runs in the tests** 1,344<!--/facts-->

1. Check the name against tables, views, system tables.
2. Create the heap, a first page.
3. Enter it in memory.
4. Write the rows. On an error, take the entry in memory back.

The caller also records the storage in `DdlChanges`, so that a rollback can free the page.

### `Catalog::DropTable`

<!--facts-->**Where** [catalog.cpp:826–860](../../../../../src/catalog/catalog.cpp#L826) · **Called by** `DropTable` · **Calls** `Catalog::CatalogTxn`, `Catalog::DeleteRows`, `Catalog::DropIndexLocked`, `Catalog::FreeTablePages`, `IsSystemTable`, `Lower`, `Status::InvalidArgument`, `Status::NotFound` · **Runs in the tests** 101<!--/facts-->

Deletes indexes, then rows in three system tables, then the entries in memory. **With** a transaction, the pages stay until it commits. **Without** one, they are freed at once.

Foreign keys that refer *to* this table are checked by the executor before.

### `Catalog::DeleteRows`

<!--facts-->**Where** [catalog.cpp:671–686](../../../../../src/catalog/catalog.cpp#L671) · **Called by** `Catalog::AddMissingSystemTables`, `Catalog::CreateTable`, `Catalog::DropIndexLocked`, `Catalog::DropTable`, `Catalog::DropView`, `Catalog::RenameColumns`, `Catalog::RenameTable`, `Catalog::SetConstraints` · **Calls** `TableHeap::Begin`, `TableHeap::DeleteTuple`, `TableHeap::End`, `TableIterator::operator!=`, `TableIterator::operator++`, `TableIterator::rid`, `TableIterator::status`, `TableIterator::tuple`, `TupleRef::GetValue` and 1 more · **Runs in the tests** 597<!--/facts-->

Deletes the rows of one object from a system table. Reads the whole table, as system tables have no indexes: with 10,000 tables, `DROP TABLE` reads all their column rows. Collects first, deletes second.

### `Catalog::Reload`

<!--facts-->**Where** [catalog.cpp:708–719](../../../../../src/catalog/catalog.cpp#L708) · **Called by** `Connection::UndoTo` · **Calls** `Catalog::Load`, `TableHeap::set_log` · **Runs in the tests** 44<!--/facts-->

Throws everything away and loads anew, after a rollback of DDL. Simple and always right; expensive for a large catalog. All pointers from earlier lookups dangle, which is why DDL holds the catalog exclusively.

### `Catalog::SetConstraints`

<!--facts-->**Where** [catalog.cpp:502–538](../../../../../src/catalog/catalog.cpp#L502) · **Called by** `AlterTable`, `CopyTable`, `RunDml` · **Calls** `Catalog::CatalogTxn`, `Catalog::DeleteRows`, `JoinOrdinals`, `SetConstraints::operator()`, `Status::InvalidArgument`, `SysConstraintsSchema`, `TableHeap::InsertTuple`, `Tuple::Build`, `Tuple::operator TupleRef` and 3 more · **Runs in the tests** 83<!--/facts-->

Replaces *all* constraints of a table. Adding one means passing the old ones as well.

| Function | Defined | What it does |
|---|---|---|
| `Lower` | [catalog.cpp:13–18](../../../../../src/catalog/catalog.cpp#L13) | Lower case, by `std::tolower`: names are never distinguished by case, not even in double quotes, unlike the standard. |
| `JoinOrdinals`, `SplitOrdinals` | [catalog.cpp:21–28](../../../../../src/catalog/catalog.cpp#L21), [catalog.cpp:30–43](../../../../../src/catalog/catalog.cpp#L30) | Column numbers to `"0,2"` and back, with checking. |
| `BuildOrDie` | [catalog.cpp:45–49](../../../../../src/catalog/catalog.cpp#L45) | A built-in schema; a mistake stops the program. |
| `SysTablesSchema`, `SysColumnsSchema`, `SysIndexesSchema`, `SysConstraintsSchema`, `SysViewsSchema` | [catalog.cpp:57–64](../../../../../src/catalog/catalog.cpp#L57), [catalog.cpp:66–77](../../../../../src/catalog/catalog.cpp#L66), [catalog.cpp:79–92](../../../../../src/catalog/catalog.cpp#L79), [catalog.cpp:94–106](../../../../../src/catalog/catalog.cpp#L94), [catalog.cpp:108–115](../../../../../src/catalog/catalog.cpp#L108) | The five schemas; created at first use, which is safe between threads. |
| `IsSystemTable` | [catalog.cpp:134–138](../../../../../src/catalog/catalog.cpp#L134) | By name. |
| `Catalog::Open` | [catalog.cpp:143–153](../../../../../src/catalog/catalog.cpp#L143) | Bootstraps or loads. |
| `Catalog::WriteTableRow`, `Catalog::WriteColumnRows`, `Catalog::WriteIndexRow` | [catalog.cpp:340–350](../../../../../src/catalog/catalog.cpp#L340), [catalog.cpp:352–372](../../../../../src/catalog/catalog.cpp#L352), [catalog.cpp:381–396](../../../../../src/catalog/catalog.cpp#L381) | Rows for one object. |
| `Catalog::CatalogTxn` | [catalog.cpp:377–379](../../../../../src/catalog/catalog.cpp#L377) | The catalog's own transaction; null without a log. |
| `Catalog::LoadIndexes`, `Catalog::LoadConstraints`, `Catalog::LoadViews` | [catalog.cpp:398–429](../../../../../src/catalog/catalog.cpp#L398), [catalog.cpp:434–480](../../../../../src/catalog/catalog.cpp#L434), [catalog.cpp:482–500](../../../../../src/catalog/catalog.cpp#L482) | Steps of `Load`. |
| `Catalog::ReferencesTo` | [catalog.cpp:540–548](../../../../../src/catalog/catalog.cpp#L540) | Foreign keys that refer to a table; looks through all tables. |
| `Catalog::FindUniqueIndex` | [catalog.cpp:550–559](../../../../../src/catalog/catalog.cpp#L550) | A unique index over exactly these columns, in any order. |
| `Catalog::CreateView`, `Catalog::DropView`, `Catalog::GetView`, `Catalog::Views` | [catalog.cpp:561–580](../../../../../src/catalog/catalog.cpp#L561), [catalog.cpp:582–591](../../../../../src/catalog/catalog.cpp#L582), [catalog.cpp:593–596](../../../../../src/catalog/catalog.cpp#L593), [catalog.cpp:598–604](../../../../../src/catalog/catalog.cpp#L598) | Views. `CreateView` compares names with tables too. |
| `Catalog::CreateIndex` | [catalog.cpp:606–641](../../../../../src/catalog/catalog.cpp#L606) | Registers an index already built. |
| `Catalog::GetIndex`, `Catalog::GetTableIndexes` | [catalog.cpp:651–656](../../../../../src/catalog/catalog.cpp#L651), [catalog.cpp:658–661](../../../../../src/catalog/catalog.cpp#L658), [catalog.cpp:663–669](../../../../../src/catalog/catalog.cpp#L663) | Lookup; the second looks through all indexes, for each statement. |
| `Catalog::DropIndexLocked`, `Catalog::DropIndex` | [catalog.cpp:688–695](../../../../../src/catalog/catalog.cpp#L688), [catalog.cpp:697–706](../../../../../src/catalog/catalog.cpp#L697) | Removes an index's rows and entries. |
| `Catalog::AttachLog` | [catalog.cpp:643–649](../../../../../src/catalog/catalog.cpp#L643) | From here on all heaps log. |
| `Catalog::FreeTablePages` | [catalog.cpp:721–733](../../../../../src/catalog/catalog.cpp#L721) | Collects the chain, then frees. |
| `Catalog::RenameTable`, `Catalog::RenameColumns` | [catalog.cpp:787–809](../../../../../src/catalog/catalog.cpp#L787), [catalog.cpp:811–824](../../../../../src/catalog/catalog.cpp#L811) | Delete the rows and write new ones. |
| `Catalog::GetTable` | [catalog.cpp:865–870](../../../../../src/catalog/catalog.cpp#L865), [catalog.cpp:872–875](../../../../../src/catalog/catalog.cpp#L872) | By name or number; null if absent. |
| `Catalog::TableNames`, `Catalog::table_count` | [catalog.cpp:877–883](../../../../../src/catalog/catalog.cpp#L877), [catalog.cpp:885–887](../../../../../src/catalog/catalog.cpp#L885) | For the command line. |
| `Catalog::Checkpoint` | [catalog.cpp:889–892](../../../../../src/catalog/catalog.cpp#L889) | Flushes everything. |

### `SystemTable`

<!--facts-->**Where** [catalog.cpp:119–123](../../../../../src/catalog/catalog.cpp#L119)<!--/facts-->

Number, name, and the function that gives the schema. The list of these is the one place that says which system tables there are.

## Tests

`tests/unit/catalog/catalog_test.cpp`; DDL and rollback in `tests/unit/api/`.
