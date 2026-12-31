# `src/common/utf8.h`

**Why it exists.** SQL counts characters and not bytes: `LENGTH('é')` is 1, `_` in a `LIKE` pattern matches one character, and `VARCHAR(5)` holds five. Three small functions, `inline` because they run in loops over text. **Used by** the scalar functions, `LIKE`, and the `VARCHAR(n)` length check.

**Background.** UTF-8 writes a code point in one to four bytes. The first byte says how many: `0xxxxxxx` one, `110xxxxx` two, `1110xxxx` three, `11110xxx` four. Every further byte has the form `10xxxxxx`. That makes the encoding self-synchronising: from any byte you can tell whether it starts a character.

"Character" here means code point. An emoji with a skin tone, or `e` followed by a combining accent, counts as two or more, as in most databases.

### `Utf8Length`

<!--facts-->**Where** [utf8.h:15–24](../../../../../src/common/utf8.h#L15) · **Called by** `ExpressionEvaluator::MatchesLike`, `Utf8Count`, `Utf8Offset` · **Runs in the tests** 47,801,660<!--/facts-->

Bytes in the character that starts at `at`.

1. Classify the lead byte. Anything below `0xC0` counts as one byte, which covers ASCII and also a stray continuation byte.
2. Extend while more bytes are expected, the text has not ended, and the next byte is a continuation byte.

It never reads past the end and always returns at least 1, so callers' loops end even on malformed text. It does not reject overlong forms or surrogates; it is a counter, not a validator. O(1).

### `Utf8Count`

<!--facts-->**Where** [utf8.h:26–30](../../../../../src/common/utf8.h#L26) · **Called by** `EvaluateFunction`, `Tuple::Build` · **Calls** `Utf8Length` · **Runs in the tests** 169,452<!--/facts-->

The number of characters: O(n), one pass.

### `Utf8Offset`

<!--facts-->**Where** [utf8.h:33–40](../../../../../src/common/utf8.h#L33) · **Called by** `Cast`, `Substring` · **Calls** `Utf8Length` · **Runs in the tests** 11<!--/facts-->

The byte offset of character `index`, or the size of the text if there are fewer. O(n), because positions in UTF-8 cannot be computed. `SUBSTR` calls it for both ends.

**Improvement.** For pure ASCII, counting could be vectorised by counting the bytes that are not continuation bytes. Nothing suggests that this matters at Slate's speeds.

**Tests.** Through SQL in `sql_correctness_test` and `executor_test`; there is no direct unit test for malformed input.
