# `tests/unit/buffer/replacer_test.cpp`

**What it checks.** The three replacement policies. [Source](../../../../../../tests/unit/buffer/replacer_test.cpp)

**How.** A *conformance suite*: the same tests for all three (`TYPED_TEST`), then one or two for the special property of each.

**What it does not catch.** The hot fallback of LRU-K with many frames, as to time.

**Fixtures and helpers.** `ReplacerConformance`.

17 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [36](../../../../../../tests/unit/buffer/replacer_test.cpp#L36) | `ReplacerConformance` | `EmptyReplacerEvictsNothing` |  |
| [42](../../../../../../tests/unit/buffer/replacer_test.cpp#L42) | `ReplacerConformance` | `NeverEvictsANonEvictableFrame` |  |
| [52](../../../../../../tests/unit/buffer/replacer_test.cpp#L52) | `ReplacerConformance` | `SizeTracksEvictableCount` |  |
| [68](../../../../../../tests/unit/buffer/replacer_test.cpp#L68) | `ReplacerConformance` | `EvictReturnsEachFrameExactlyOnce` |  |
| [84](../../../../../../tests/unit/buffer/replacer_test.cpp#L84) | `ReplacerConformance` | `EvictedFrameIsNoLongerEvictable` |  |
| [93](../../../../../../tests/unit/buffer/replacer_test.cpp#L93) | `ReplacerConformance` | `RemoveForgetsAFrame` |  |
| [104](../../../../../../tests/unit/buffer/replacer_test.cpp#L104) | `ReplacerConformance` | `RemoveIsSafeOnUnknownAndPinnedFrames` |  |
| [114](../../../../../../tests/unit/buffer/replacer_test.cpp#L114) | `ReplacerConformance` | `FrameCanBeReintroducedAfterEviction` |  |
| [128](../../../../../../tests/unit/buffer/replacer_test.cpp#L128) | `ReplacerConformance` | `RandomisedAgreesWithModel` | Randomised: whatever the policy, the set of evictable frames it reports must always match a plain model of the same operations. |
| [169](../../../../../../tests/unit/buffer/replacer_test.cpp#L169) | `LruReplacer` | `EvictsLeastRecentlyUsed` |  |
| [182](../../../../../../tests/unit/buffer/replacer_test.cpp#L182) | `ClockReplacer` | `GivesASecondChanceToReferencedFrames` |  |
| [200](../../../../../../tests/unit/buffer/replacer_test.cpp#L200) | `ClockReplacer` | `ScanAccessesDoNotEarnASecondChance` |  |
| [214](../../../../../../tests/unit/buffer/replacer_test.cpp#L214) | `LruKReplacer` | `PrefersFramesWithFewerThanKAccesses` | The property LRU-K exists for: a page seen only once is evicted before a page seen twice, no matter which was touched more recently. |
| [227](../../../../../../tests/unit/buffer/replacer_test.cpp#L227) | `LruKReplacer` | `AmongColdFramesEvictsTheOldest` |  |
| [240](../../../../../../tests/unit/buffer/replacer_test.cpp#L240) | `LruKReplacer` | `CorrelatedAccessesCountAsOne` | Without damping, a scan that touches a page twice in quick succession would promote it to full K-history and defeat the whole policy. |
| [305](../../../../../../tests/unit/buffer/replacer_test.cpp#L305) | `ScanResistance` | `LruKBeatsLruWhenAScanCutsThroughAHotSet` |  |
| [329](../../../../../../tests/unit/buffer/replacer_test.cpp#L329) | `ReplacerFactory` | `BuildsEveryPolicy` |  |
