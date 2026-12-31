# `tests/unit/storage/page_layout_test.cpp`

**What it checks.** Page header and checksum. [Source](../../../../../../tests/unit/storage/page_layout_test.cpp)

**How.** The header has 24 bytes: the format is pinned down by a test.

11 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [13](../../../../../../tests/unit/storage/page_layout_test.cpp#L13) | `PageHeader` | `RoundTripsEveryField` |  |
| [35](../../../../../../tests/unit/storage/page_layout_test.cpp#L35) | `PageHeader` | `OccupiesExactlyTwentyFourBytes` | The header must occupy exactly the bytes the format spec claims, or every page in every existing database file becomes unreadable on the next release. |
| [46](../../../../../../tests/unit/storage/page_layout_test.cpp#L46) | `PageLayout` | `InitializeProducesAVerifiablePage` |  |
| [57](../../../../../../tests/unit/storage/page_layout_test.cpp#L57) | `PageLayout` | `SealMakesAnArbitraryBufferVerifiable` |  |
| [67](../../../../../../tests/unit/storage/page_layout_test.cpp#L67) | `PageLayout` | `ChecksumDoesNotCoverItself` |  |
| [77](../../../../../../tests/unit/storage/page_layout_test.cpp#L77) | `VerifyPage` | `DetectsBitRotAnywhereInThePage` |  |
| [94](../../../../../../tests/unit/storage/page_layout_test.cpp#L94) | `VerifyPage` | `DetectsMisdirectedWrite` | A page written to the wrong offset is internally consistent -- its checksum passes. Only the stored page id catches it. |
| [105](../../../../../../tests/unit/storage/page_layout_test.cpp#L105) | `VerifyPage` | `DetectsUnknownPageType` |  |
| [115](../../../../../../tests/unit/storage/page_layout_test.cpp#L115) | `VerifyPage` | `DetectsAWhollyZeroedPage` |  |
| [120](../../../../../../tests/unit/storage/page_layout_test.cpp#L120) | `PageTypeNames` | `EveryTypeHasAName` |  |
| [128](../../../../../../tests/unit/storage/page_layout_test.cpp#L128) | `EndianCodec` | `RoundTripsAtUnalignedOffsets` |  |
