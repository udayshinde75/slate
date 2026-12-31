# `tests/unit/storage/slotted_page_test.cpp`

**What it checks.** Slotted pages. [Source](../../../../../../tests/unit/storage/slotted_page_test.cpp)

**How.** A shadow model, random bytes, and the regressions of commits `f2fb2a2` and `915b0f7`.

16 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [25](../../../../../../tests/unit/storage/slotted_page_test.cpp#L25) | `SlottedPage` | `StartsEmptyAndValid` |  |
| [36](../../../../../../tests/unit/storage/slotted_page_test.cpp#L36) | `SlottedPage` | `InsertAndGet` |  |
| [51](../../../../../../tests/unit/storage/slotted_page_test.cpp#L51) | `SlottedPage` | `FillsUpAndReportsOutOfRange` |  |
| [67](../../../../../../tests/unit/storage/slotted_page_test.cpp#L67) | `SlottedPage` | `DeleteTombstonesAndPreservesSlotNumbering` |  |
| [86](../../../../../../tests/unit/storage/slotted_page_test.cpp#L86) | `SlottedPage` | `UpdateInPlaceWhenShrinkingOrEqual` |  |
| [97](../../../../../../tests/unit/storage/slotted_page_test.cpp#L97) | `SlottedPage` | `UpdateGrowsUsingFreeSpace` |  |
| [107](../../../../../../tests/unit/storage/slotted_page_test.cpp#L107) | `SlottedPage` | `UpdateReportsOutOfRangeWhenItCannotFit` |  |
| [124](../../../../../../tests/unit/storage/slotted_page_test.cpp#L124) | `SlottedPage` | `CompactPreservesSlotNumbersAndContent` | THE critical invariant: compaction must not renumber slots, because every secondary index stores slot numbers as part of a RID. |
| [159](../../../../../../tests/unit/storage/slotted_page_test.cpp#L159) | `SlottedPage` | `InsertReclaimsEmptySlotsButNotTombstones` |  |
| [170](../../../../../../tests/unit/storage/slotted_page_test.cpp#L170) | `SlottedPage` | `ForwardPointerRoundTrips` |  |
| [189](../../../../../../tests/unit/storage/slotted_page_test.cpp#L189) | `SlottedPage` | `RandomisedAgreesWithShadowModel` | Shadow model: a slotted page is a map from slot id to byte string. Run a randomised workload against both and require exact agreement. |
| [237](../../../../../../tests/unit/storage/slotted_page_test.cpp#L237) | `SlottedPage` | `ValidateSurvivesRandomBytes` | Every byte string must be either rejected or safely readable. |
| [257](../../../../../../tests/unit/storage/slotted_page_test.cpp#L257) | `SlottedPage` | `ValidateCatchesDeliberateCorruption` |  |
| [277](../../../../../../tests/unit/storage/slotted_page_test.cpp#L277) | `SlottedPage` | `RedoOfANewSlotTidiesThePageFirst` | Insert() tidies a page whose free space is in pieces before it adds a slot, and nothing in the log says so. Recovery used to give up on such a page instead. |
| [302](../../../../../../tests/unit/storage/slotted_page_test.cpp#L302) | `SlottedPage` | `RedoOfANewSlotIsRefusedWhenThePageIsReallyFull` |  |
| [314](../../../../../../tests/unit/storage/slotted_page_test.cpp#L314) | `SlottedPage` | `ADeletedRowFitsAgainOnceLaterInsertsAreUndone` | An undone insert leaves its slot behind, and enough of them took the room that a deleted row needs when the rest of its transaction is undone. |
