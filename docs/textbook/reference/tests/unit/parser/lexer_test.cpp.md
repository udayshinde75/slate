# `tests/unit/parser/lexer_test.cpp`

**What it checks.** Lexer. [Source](../../../../../../tests/unit/parser/lexer_test.cpp)

**How.** Among others 20,000 random texts: error or tokens, never a crash.

**What it does not catch.** Comments that never end (R-19), numbers followed by letters.

**Fixtures and helpers.** `LexerTest`.

16 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [33](../../../../../../tests/unit/parser/lexer_test.cpp#L33) | `LexerTest` | `EmptyInputYieldsOnlyEof` |  |
| [40](../../../../../../tests/unit/parser/lexer_test.cpp#L40) | `LexerTest` | `TokenisesASimpleSelect` |  |
| [47](../../../../../../tests/unit/parser/lexer_test.cpp#L47) | `LexerTest` | `KeywordsAreCaseInsensitiveButIdentifiersPreserveCase` |  |
| [58](../../../../../../tests/unit/parser/lexer_test.cpp#L58) | `LexerTest` | `QuotedIdentifiersAreNeverKeywords` | A quoted identifier is an identifier even when it spells a keyword. Without this, a column legitimately named "select" is unusable. |
| [68](../../../../../../tests/unit/parser/lexer_test.cpp#L68) | `LexerTest` | `DoubledQuotesEscapeWithinStrings` | The doubled-quote rule. Getting it wrong silently truncates every value containing an apostrophe -- which is most human names. |
| [79](../../../../../../tests/unit/parser/lexer_test.cpp#L79) | `LexerTest` | `StringsBorrowFromTheSqlWhenNoEscapingIsNeeded` |  |
| [89](../../../../../../tests/unit/parser/lexer_test.cpp#L89) | `LexerTest` | `UnterminatedStringIsAnError` |  |
| [96](../../../../../../tests/unit/parser/lexer_test.cpp#L96) | `LexerTest` | `NumericLiterals` |  |
| [112](../../../../../../tests/unit/parser/lexer_test.cpp#L112) | `LexerTest` | `MultiCharacterOperators` | Maximal munch: "&lt;=" is one token, not "&lt;" followed by "=". |
| [121](../../../../../../tests/unit/parser/lexer_test.cpp#L121) | `LexerTest` | `Comments` |  |
| [136](../../../../../../tests/unit/parser/lexer_test.cpp#L136) | `LexerTest` | `TracksLineAndColumnForErrorMessages` |  |
| [146](../../../../../../tests/unit/parser/lexer_test.cpp#L146) | `LexerTest` | `RejectsUnexpectedCharacters` |  |
| [153](../../../../../../tests/unit/parser/lexer_test.cpp#L153) | `LexerTest` | `LexesAFullStatementOfEachKind` |  |
| [166](../../../../../../tests/unit/parser/lexer_test.cpp#L166) | `LexerTest` | `SurvivesArbitraryBytes` | The property that makes the parser fuzzable: arbitrary bytes must either tokenise or produce a clean error, never crash and never hang. This is the whole reason slate_parser depends on nothing but slate_common. |
| [188](../../../../../../tests/unit/parser/lexer_test.cpp#L188) | `LexerTest` | `SurvivesPathologicalButValidInput` |  |
| [202](../../../../../../tests/unit/parser/lexer_test.cpp#L202) | `LexerTest` | `EveryKeywordRoundTrips` |  |
