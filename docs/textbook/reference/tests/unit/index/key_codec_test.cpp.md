# `tests/unit/index/key_codec_test.cpp`

**What it checks.** Encoding of keys. [Source](../../../../../../tests/unit/index/key_codec_test.cpp)

**How.** The property itself: `memcmp` orders as SQL does, on random values, for all types, directions and `NULL`.

12 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [62](../../../../../../tests/unit/index/key_codec_test.cpp#L62) | `KeyCodec` | `PreservesOrderForIntegers` |  |
| [76](../../../../../../tests/unit/index/key_codec_test.cpp#L76) | `KeyCodec` | `PreservesOrderForBigInts` |  |
| [88](../../../../../../tests/unit/index/key_codec_test.cpp#L88) | `KeyCodec` | `PreservesOrderForDoubles` |  |
| [106](../../../../../../tests/unit/index/key_codec_test.cpp#L106) | `KeyCodec` | `PreservesOrderForFloats` |  |
| [117](../../../../../../tests/unit/index/key_codec_test.cpp#L117) | `KeyCodec` | `PreservesOrderForStrings` |  |
| [131](../../../../../../tests/unit/index/key_codec_test.cpp#L131) | `KeyCodec` | `EncodingIsPrefixFree` | The escaping exists for exactly these cases. A plain 0x00 terminator gets them wrong, and the bug only shows up on data containing NUL bytes. |
| [146](../../../../../../tests/unit/index/key_codec_test.cpp#L146) | `KeyCodec` | `NullsFirstAndLast` |  |
| [162](../../../../../../tests/unit/index/key_codec_test.cpp#L162) | `KeyCodec` | `CompositeKeysOrderLexicographically` | Composite keys are just concatenation -- which is only correct because each field's encoding is prefix-free. |
| [175](../../../../../../tests/unit/index/key_codec_test.cpp#L175) | `KeyCodec` | `MixedAscendingAndDescendingColumns` | Mixed directions in one index: ORDER BY a ASC, b DESC. |
| [185](../../../../../../tests/unit/index/key_codec_test.cpp#L185) | `KeyCodec` | `RidSuffixMakesDuplicateKeysDistinctAndOrdered` |  |
| [203](../../../../../../tests/unit/index/key_codec_test.cpp#L203) | `KeyCodec` | `RejectsOversizedKeysAndBadDefinitions` |  |
| [216](../../../../../../tests/unit/index/key_codec_test.cpp#L216) | `CompareKeys` | `HandlesEmptyAndPrefixInputs` |  |
