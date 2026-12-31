# `src/parser/lexer.cpp`

**Why it exists.** Written by hand. For SQL's few forms of words this is short, fast, and gives good messages; a generator such as *flex* would bring a tool into the build.

### `Lexer::Next`

<!--facts-->**Where** [lexer.cpp:260–313](../../../../../src/parser/lexer.cpp#L260) · **Called by** `Lexer::Tokenize` · **Calls** `IsIdentifierStart`, `Lexer::Advance`, `Lexer::LexIdentifierOrKeyword`, `Lexer::LexNumber`, `Lexer::LexString`, `Lexer::Make`, `Lexer::Peek`, `Lexer::SkipWhitespaceAndComments`, `Status::operator=` · **Runs in the tests** 1,402,813<!--/facts-->

Skips white space and comments, then decides by the first character: name, number, string, two-character sign (tried before one-character ones: *maximal munch*), sign.

### `Lexer::LexString`

<!--facts-->**Where** [lexer.cpp:212–258](../../../../../src/parser/lexer.cpp#L212) · **Called by** `Lexer::Next` · **Calls** `Arena::CopyString`, `Lexer::Advance`, `Lexer::Make`, `Lexer::Peek` · **Runs in the tests** 25,311<!--/facts-->

Text between single quotes is a value, between double quotes a name. A doubled quote stands for one. Only then is the text copied, into the arena; otherwise a view suffices.

### `Lexer::LexNumber`

<!--facts-->**Where** [lexer.cpp:184–210](../../../../../src/parser/lexer.cpp#L184) · **Called by** `Lexer::Next` · **Calls** `Lexer::Advance`, `Lexer::Make`, `Lexer::Peek` · **Runs in the tests** 166,158<!--/facts-->

Digits, at most one point, at most one exponent. An `e` belongs to the number only if digits follow, so `1 e` is a number and an alias.

**Oddity.** `12abc` becomes `12` and `abc`, so `SELECT 12abc` is a column with the alias `abc`. PostgreSQL has refused this since version 15.

### `Lexer::SkipWhitespaceAndComments`

<!--facts-->**Where** [lexer.cpp:149–172](../../../../../src/parser/lexer.cpp#L149) · **Called by** `Lexer::Next` · **Calls** `Lexer::Advance`, `Lexer::Peek` · **Runs in the tests** 1,402,755<!--/facts-->

`-- …` and `/* … */`, not nested. **R-19:** an unterminated `/*` is accepted silently: everything behind it is ignored. An error would be better.

### `LookupKeyword`

<!--facts-->**Where** [lexer.cpp:113–126](../../../../../src/parser/lexer.cpp#L113) · **Called by** `Lexer::LexIdentifierOrKeyword` · **Calls** `Lower` · **Runs in the tests** 572,596<!--/facts-->

Binary search in a sorted table; the word is made lower case in a buffer on the stack. `KeywordsAreSorted` is checked by the *compiler*, so nobody can insert a word in the wrong place unnoticed.

### `KeywordEntry`

<!--facts-->**Where** [lexer.cpp:13–16](../../../../../src/parser/lexer.cpp#L13)<!--/facts-->

A word and its type.

| Function | Defined | What it does |
|---|---|---|
| `KeywordsAreSorted` | [lexer.cpp:62–67](../../../../../src/parser/lexer.cpp#L62) | For the `static_assert`. |
| `Lower`, `IsIdentifierStart`, `IsIdentifierChar` | [lexer.cpp:70](../../../../../src/parser/lexer.cpp#L70), [lexer.cpp:72–74](../../../../../src/parser/lexer.cpp#L72), [lexer.cpp:75–77](../../../../../src/parser/lexer.cpp#L75) | Characters. Names: ASCII letters, digits, `_`; others need double quotes. |
| `TokenTypeName` | [lexer.cpp:81–111](../../../../../src/parser/lexer.cpp#L81) | A name for messages. |
| `Lexer::Advance` | [lexer.cpp:128–137](../../../../../src/parser/lexer.cpp#L128) | One character on; counts lines and columns, in bytes, not characters. |
| `Lexer::Make` | [lexer.cpp:139–147](../../../../../src/parser/lexer.cpp#L139) | A token from a start to here. |
| `Lexer::LexIdentifierOrKeyword` | [lexer.cpp:174–182](../../../../../src/parser/lexer.cpp#L174) | A name or reserved word. |
| `Lexer::Tokenize` | [lexer.cpp:315–327](../../../../../src/parser/lexer.cpp#L315) | All tokens; at most a million. |
| `Lexer::Describe` | [lexer.cpp:329–331](../../../../../src/parser/lexer.cpp#L329) | "line 1, column 5". |
