# `tests/unit/storage/table_heap_test.cpp`

**What it checks.** Tables without SQL. [Source](../../../../../../tests/unit/storage/table_heap_test.cpp)

**How.** RIDs stay valid, moved rows appear once, scans beside writers.

**What it does not catch.** Space given free by `DELETE` (R-32); refused rows (R-7).

**Fixtures and helpers.** `TableHeapTest`.

17 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [74](../../../../../../tests/unit/storage/table_heap_test.cpp#L74) | `TableHeapTest` | `InsertAndGet` |  |
| [86](../../../../../../tests/unit/storage/table_heap_test.cpp#L86) | `TableHeapTest` | `GetOnMissingRowIsNotFound` |  |
| [93](../../../../../../tests/unit/storage/table_heap_test.cpp#L93) | `TableHeapTest` | `SpansMultiplePagesAndScansThemAll` |  |
| [112](../../../../../../tests/unit/storage/table_heap_test.cpp#L112) | `TableHeapTest` | `DeletedRowsDisappearFromScans` |  |
| [136](../../../../../../tests/unit/storage/table_heap_test.cpp#L136) | `TableHeapTest` | `UpdateInPlaceKeepsTheSameRid` |  |
| [150](../../../../../../tests/unit/storage/table_heap_test.cpp#L150) | `TableHeapTest` | `RidSurvivesAnUpdateThatForcesTheRowToMove` | THE invariant this phase exists to establish. A row that grows beyond its page must move -- and its RID must keep working, because every secondary index stores RIDs. |
| [171](../../../../../../tests/unit/storage/table_heap_test.cpp#L171) | `TableHeapTest` | `ForwardedRowAppearsExactlyOnceInAScan` |  |
| [199](../../../../../../tests/unit/storage/table_heap_test.cpp#L199) | `TableHeapTest` | `RepeatedGrowingUpdatesDoNotChainForwards` |  |
| [219](../../../../../../tests/unit/storage/table_heap_test.cpp#L219) | `TableHeapTest` | `DeletingAForwardedRowRemovesBothCopies` |  |
| [236](../../../../../../tests/unit/storage/table_heap_test.cpp#L236) | `TableHeapTest` | `SurvivesReopen` |  |
| [259](../../../../../../tests/unit/storage/table_heap_test.cpp#L259) | `TableHeapTest` | `AScanFetchesEachPageOnce` | Model-based: mirror the heap against a std::map keyed on RID and require agreement after thousands of mixed operations. |
| [271](../../../../../../tests/unit/storage/table_heap_test.cpp#L271) | `TableHeapTest` | `TheTableCanChangeUnderAnOpenScan` | The scan holds nothing between rows: each change below would otherwise wait for the scan's own latch, for ever. |
| [307](../../../../../../tests/unit/storage/table_heap_test.cpp#L307) | `TableHeapTest` | `ForwardedRowDeletedAfterItsPageWasCopied` | A scan on its way through a page meets a forwarded row that has gone since. |
| [334](../../../../../../tests/unit/storage/table_heap_test.cpp#L334) | `TableHeapTest` | `ConcurrentScansWhileRowsMove` | READ UNCOMMITTED scans take no table lock. They may see old rows or new ones, but every row that is there all along exactly once, and never half of one. |
| [379](../../../../../../tests/unit/storage/table_heap_test.cpp#L379) | `TableHeapTest` | `RandomisedAgreesWithModel` |  |
| [430](../../../../../../tests/unit/storage/table_heap_test.cpp#L430) | `TableHeapTest` | `RejectsTuplesTooLargeForAPage` |  |
| [440](../../../../../../tests/unit/storage/table_heap_test.cpp#L440) | `TableHeapTest` | `ConcurrentWriterAndAScanOfARowForwardedWithinItsPage` | A row that moved to another page and later back, so that its forward pointer and the row itself share a page. Reading it latched that page twice, and with a writer waiting in between neither could go on, for good. |
