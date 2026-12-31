# `src/parser/lexer.h`

**Why it exists.** Divides SQL text into tokens. **Used by** the parser only.

### `Lexer`

<!--facts-->**Where** [lexer.h:14–47](../../../../../src/parser/lexer.h#L14)<!--/facts-->

**Members:** the text, position, line, column, the first error, the arena for strings that had to be rewritten.

**An error is kept, not thrown:** `Next` returns "end", and `Tokenize` then asks for the error.

| Function | Defined | What it does |
|---|---|---|
| `Lexer::Lexer` | [lexer.h:19](../../../../../src/parser/lexer.h#L19) | Text and arena. |
| `Lexer::Peek` | [lexer.h:36–38](../../../../../src/parser/lexer.h#L36) | A character ahead, or `\0` past the end. A real zero byte in the text looks the same; it ends the loop for names and is refused as an unexpected character. |

## Tests

`tests/unit/parser/`.
