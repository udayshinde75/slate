# `tests/unit/storage/disk_manager_test.cpp`

**What it checks.** The database file. [Source](../../../../../../tests/unit/storage/disk_manager_test.cpp)

**How.** Both header slots destroyed in turn, swapped pages, free list against a model, and a child process that dies.

**What it does not catch.** Opening a file that is not a database, and looking at it afterwards (R-31).

**Fixtures and helpers.** `DiskManagerTest`.

21 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [67](../../../../../../tests/unit/storage/disk_manager_test.cpp#L67) | `DiskManagerTest` | `CreatesAndReopens` |  |
| [87](../../../../../../tests/unit/storage/disk_manager_test.cpp#L87) | `DiskManagerTest` | `DetectsUncleanShutdown` | Simulates a process that dies without calling Close(): fork, do the work in the child, then _exit() so no destructor runs. |
| [110](../../../../../../tests/unit/storage/disk_manager_test.cpp#L110) | `DiskManagerTest` | `AFailureBeforeUseLeavesTheFileAlone` | The engine readies its log at this point. If that fails, the next open must still find the file as it was: closed properly. |
| [121](../../../../../../tests/unit/storage/disk_manager_test.cpp#L121) | `DiskManagerTest` | `RespectsCreateAndExistsFlags` |  |
| [139](../../../../../../tests/unit/storage/disk_manager_test.cpp#L139) | `DiskManagerTest` | `WritesAndReadsBackPages` |  |
| [160](../../../../../../tests/unit/storage/disk_manager_test.cpp#L160) | `DiskManagerTest` | `DataSurvivesReopen` |  |
| [181](../../../../../../tests/unit/storage/disk_manager_test.cpp#L181) | `DiskManagerTest` | `RejectsOutOfRangeAndBadSizedReads` |  |
| [196](../../../../../../tests/unit/storage/disk_manager_test.cpp#L196) | `DiskManagerTest` | `DetectsBitRotOnRead` |  |
| [221](../../../../../../tests/unit/storage/disk_manager_test.cpp#L221) | `DiskManagerTest` | `DetectsMisdirectedWrite` | Swapping two whole pages leaves both checksums valid. Only the page id embedded in each page reveals it. |
| [253](../../../../../../tests/unit/storage/disk_manager_test.cpp#L253) | `DiskManagerTest` | `TornWriteToTheOlderSlotLosesNothing` | Destroying the slot that is NOT the newest is the realistic torn-write case: a crash mid-write can only damage the slot currently being written, which is always the older one. Nothing is lost. |
| [290](../../../../../../tests/unit/storage/disk_manager_test.cpp#L290) | `DiskManagerTest` | `SurvivesDestructionOfEitherHeaderSlot` | Destroying EITHER slot -- including the newest, which models media failure of an already-fsynced page rather than a torn write -- must still yield an openable, self-consistent database. |
| [332](../../../../../../tests/unit/storage/disk_manager_test.cpp#L332) | `DiskManagerTest` | `FailsLoudlyWhenBothHeaderSlotsAreGone` |  |
| [346](../../../../../../tests/unit/storage/disk_manager_test.cpp#L346) | `DiskManagerTest` | `HeaderWritesAlternateSlots` |  |
| [360](../../../../../../tests/unit/storage/disk_manager_test.cpp#L360) | `DiskManagerTest` | `HeaderFieldsPersist` |  |
| [376](../../../../../../tests/unit/storage/disk_manager_test.cpp#L376) | `DiskManagerTest` | `AllocatesUniquePagesAndExtendsTheFile` |  |
| [392](../../../../../../tests/unit/storage/disk_manager_test.cpp#L392) | `DiskManagerTest` | `AllocatedPagesAreImmediatelyReadable` |  |
| [405](../../../../../../tests/unit/storage/disk_manager_test.cpp#L405) | `DiskManagerTest` | `FreeListReusesPagesLifo` |  |
| [427](../../../../../../tests/unit/storage/disk_manager_test.cpp#L427) | `DiskManagerTest` | `FreeListSurvivesReopen` |  |
| [441](../../../../../../tests/unit/storage/disk_manager_test.cpp#L441) | `DiskManagerTest` | `RejectsDoubleFreeAndHeaderFree` |  |
| [459](../../../../../../tests/unit/storage/disk_manager_test.cpp#L459) | `DiskManagerTest` | `RandomisedAllocateFreeMatchesModel` | Model-based: mirror every allocation and free against a std::set and assert the two agree after every operation. |
| [502](../../../../../../tests/unit/storage/disk_manager_test.cpp#L502) | `DiskManagerTest` | `StatsAreTracked` |  |
