# `tests/unit/catalog/catalog_test.cpp`

**What it checks.** Catalog without SQL. [Source](../../../../../../tests/unit/catalog/catalog_test.cpp)

**How.** Creating, dropping, opening again, names, damaged roots, threads.

**What it does not catch.** Very wide tables (R-3).

**Fixtures and helpers.** `CatalogTest`.

20 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [85](../../../../../../tests/unit/catalog/catalog_test.cpp#L85) | `CatalogTest` | `BootstrapsSelfDescribingSystemTables` | The catalog must describe itself: slate_tables contains a row for slate_tables. That self-reference is what makes one header field enough to bootstrap everything. |
| [102](../../../../../../tests/unit/catalog/catalog_test.cpp#L102) | `CatalogTest` | `SystemTablesAreProtected` |  |
| [111](../../../../../../tests/unit/catalog/catalog_test.cpp#L111) | `CatalogTest` | `CreateAndLookUpATable` |  |
| [124](../../../../../../tests/unit/catalog/catalog_test.cpp#L124) | `CatalogTest` | `RejectsDuplicatesAndBadDefinitions` |  |
| [135](../../../../../../tests/unit/catalog/catalog_test.cpp#L135) | `CatalogTest` | `OidsAreUniqueAndMonotonic` |  |
| [147](../../../../../../tests/unit/catalog/catalog_test.cpp#L147) | `CatalogTest` | `SchemasSurviveReopen` |  |
| [181](../../../../../../tests/unit/catalog/catalog_test.cpp#L181) | `CatalogTest` | `ColumnOrderSurvivesReopen` |  |
| [204](../../../../../../tests/unit/catalog/catalog_test.cpp#L204) | `CatalogTest` | `RowsWrittenThroughTheCatalogSurviveReopen` |  |
| [235](../../../../../../tests/unit/catalog/catalog_test.cpp#L235) | `CatalogTest` | `ManyTablesSurviveReopen` |  |
| [248](../../../../../../tests/unit/catalog/catalog_test.cpp#L248) | `CatalogTest` | `AwkwardNamesRoundTrip` |  |
| [266](../../../../../../tests/unit/catalog/catalog_test.cpp#L266) | `CatalogTest` | `DropRemovesTheTableAndReclaimsPages` |  |
| [289](../../../../../../tests/unit/catalog/catalog_test.cpp#L289) | `CatalogTest` | `DropSurvivesReopenAndFreesTheName` |  |
| [309](../../../../../../tests/unit/catalog/catalog_test.cpp#L309) | `CatalogTest` | `DropUnknownTableIsNotFound` |  |
| [313](../../../../../../tests/unit/catalog/catalog_test.cpp#L313) | `CatalogTest` | `DropDoesNotDisturbNeighbours` |  |
| [329](../../../../../../tests/unit/catalog/catalog_test.cpp#L329) | `CatalogTest` | `VersionAdvancesOnEveryDdl` |  |
| [344](../../../../../../tests/unit/catalog/catalog_test.cpp#L344) | `CatalogTest` | `ConcurrentLookupsAreSafe` |  |
| [365](../../../../../../tests/unit/catalog/catalog_test.cpp#L365) | `CatalogTest` | `ConcurrentCreatesProduceUniqueOids` |  |
| [390](../../../../../../tests/unit/catalog/catalog_test.cpp#L390) | `CatalogTest` | `DetectsACatalogRootPointingAtTheWrongPage` |  |
| [419](../../../../../../tests/unit/catalog/catalog_test.cpp#L419) | `CatalogTest` | `IndexMetadataSurvivesReopen` | Index metadata, and the root pointer in particular. The root moves when it splits. |
| [440](../../../../../../tests/unit/catalog/catalog_test.cpp#L440) | `CatalogTest` | `MultipleIndexesPerTableAreTracked` |  |
