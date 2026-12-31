# `src/parser/token.h`

**Why it exists.** The words of the SQL language, as the lexer hands them to the parser.

### `TokenType`

<!--facts-->**Where** [token.h:15–42](../../../../../src/parser/token.h#L15)<!--/facts-->

End, names, literals, the parameter `?`, signs, and one entry per reserved word. Words that are not reserved, such as `ALTER`, `CAST`, `OVER`, `VIEW`, arrive as names, and the parser recognises them where they are expected. So a column may be called `view`. Each new reserved word can break existing tables; that is why most of the newer ones are not reserved.

### `Token`

<!--facts-->**Where** [token.h:50–59](../../../../../src/parser/token.h#L50)<!--/facts-->

Type; `text`, as written; `value`, without quotes; line and column. Both texts are *views* into the SQL, so tokens cost no memory of their own, and the SQL must outlive them.

| Function | Defined | What it does |
|---|---|---|
| `IsKeyword` | [token.h:46–48](../../../../../src/parser/token.h#L46) | By position in the enumeration. |

`TokenTypeName`, `LookupKeyword`: see [`lexer.cpp`](lexer.cpp.md).
