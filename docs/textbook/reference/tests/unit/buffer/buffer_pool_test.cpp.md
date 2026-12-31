# `tests/unit/buffer/buffer_pool_test.cpp`

**What it checks.** Pool, guards, reading without a pin. [Source](../../../../../../tests/unit/buffer/buffer_pool_test.cpp)

**How.** A `WhileWritingTest` stops the disk in the middle of a write, to bring about rare interleavings on purpose: the technique that made the mistake of commit `b9ea0f2` repeatable.

**What it does not catch.** `FlushAll` beside a writer (R-33).

**Fixtures and helpers.** `BufferPoolTest`, `UnpinnedReadTest`, `WhileWritingTest`.

28 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [76](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L76) | `BufferPoolTest` | `NewPageIsPinnedAndUsable` |  |
| [86](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L86) | `BufferPoolTest` | `GuardUnpinsOnScopeExit` |  |
| [100](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L100) | `BufferPoolTest` | `RepeatedFetchesPinCumulatively` |  |
| [114](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L114) | `BufferPoolTest` | `MoveTransfersThePin` |  |
| [126](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L126) | `BufferPoolTest` | `DropReleasesEarlyAndIsIdempotent` |  |
| [139](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L139) | `BufferPoolTest` | `SecondFetchIsAHit` |  |
| [153](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L153) | `BufferPoolTest` | `DirtyPagesAreWrittenBackOnEviction` |  |
| [168](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L168) | `BufferPoolTest` | `DataSurvivesFlushAndReopen` |  |
| [185](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L185) | `BufferPoolTest` | `CleanPagesAreNotRewritten` |  |
| [201](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L201) | `BufferPoolTest` | `ReportsExhaustionWhenEverythingIsPinned` |  |
| [219](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L219) | `BufferPoolTest` | `DeletePageRefusesWhilePinned` |  |
| [229](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L229) | `BufferPoolTest` | `DeletedPageReturnsToTheDiskFreeList` |  |
| [241](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L241) | `BufferPoolTest` | `ShardingSpreadsPagesAndPreservesCorrectness` |  |
| [257](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L257) | `BufferPoolTest` | `ShardCountIsRoundedToAPowerOfTwo` |  |
| [264](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L264) | `BufferPoolTest` | `ConcurrentReadersAndWritersStayConsistent` |  |
| [309](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L309) | `BufferPoolTest` | `ConcurrentFetchOfTheSamePageIssuesOneRead` |  |
| [336](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L336) | `BufferPoolTest` | `EveryPolicyProducesCorrectResults` |  |
| [355](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L355) | `BufferPoolTest` | `APageSomeoneStillReadsIsFreedLater` |  |
| [389](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L389) | `UnpinnedReadTest` | `OnlyWhenAllowedAndUntilThePageIsWritten` |  |
| [406](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L406) | `UnpinnedReadTest` | `AWriterWaitsForTheReader` |  |
| [433](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L433) | `UnpinnedReadTest` | `APageInUseIsNotEvicted` | The replacer never hears of these reads, and would take the busiest page for one that nobody wants. |
| [455](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L455) | `UnpinnedReadTest` | `EveryFrameBeingSparedStillLeavesOneToReuse` |  |
| [467](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L467) | `UnpinnedReadTest` | `MoreThreadsThanMarksFallBack` |  |
| [491](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L491) | `UnpinnedReadTest` | `ConcurrentWritersAndEvictionsNeverShowATornPage` | Readers without a pin, readers with one, writers and evictions, all at once. |
| [598](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L598) | `WhileWritingTest` | `APageSomeoneElseBringsInIsNotBroughtInTwice` |  |
| [613](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L613) | `WhileWritingTest` | `APageIsDeletedOnlyOnceItIsWritten` |  |
| [641](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L641) | `WhileWritingTest` | `APageBeingFlushedIsNotEvicted` |  |
| [655](../../../../../../tests/unit/buffer/buffer_pool_test.cpp#L655) | `WhileWritingTest` | `AChangeDuringAFlushIsNotForgotten` | As when a page is changed while a flush is under way. The later change has to be written as well, whenever the page goes. |
