# `src/parser/parser.h`

**Why it exists.** From text to a tree. **Used by** the API and, for stored conditions and views, by the binder. **Implemented in** [`parser.cpp`](parser.cpp.md) (statements) and [`parse_expression.cpp`](parse_expression.cpp.md) (expressions).

### `ParseResult`

<!--facts-->**Where** [parser.h:31–47](../../../../../src/parser/parser.h#L31)<!--/facts-->

Owns everything: arena, SQL text, tree, and the number of parameters.

**Case study.** The text is held by `unique_ptr<std::string>`, not `std::string`. Short strings lie inside the string object (*small string optimisation*). When `ParseResult` was moved, a short text moved to another address, and all views into it dangled. Long names still worked, which made the mistake hard to understand. Moving a `unique_ptr` leaves the text where it is.

### `Parser`

<!--facts-->**Where** [parser.h:49–165](../../../../../src/parser/parser.h#L49)<!--/facts-->

**Recursive descent:** one function per rule of the grammar. The code can be read beside the grammar, errors can say what was expected, and no tool is needed. A generated parser (*bison*) would find contradictions in the grammar; here nobody does, see R-36.

**Members:** the tokens, position, depth of nesting, the result (not owned).

**Limits.** 1,000 levels, 2,000 terms in a chain, and a check of the remaining stack. They hold for expressions and queries, not everywhere: **R-4**.

### `Parser::Nesting`

<!--facts-->**Where** [parser.h:149–159](../../../../../src/parser/parser.h#L149)<!--/facts-->

RAII: one level deeper for as long as the object lives.

| Function | Defined | What it does |
|---|---|---|
| `Parser::Parser` | [parser.h:57](../../../../../src/parser/parser.h#L57) | Private; only `Parse` makes one. |
| `Parser::AtSelect` | [parser.h:68–70](../../../../../src/parser/parser.h#L68) | Whether a query begins here: `SELECT` or `WITH`. |
| `Parser::Check` | [parser.h:118](../../../../../src/parser/parser.h#L118) | Is the next token of this type? |
| `Parser::MakeNode` | [parser.h:128–133](../../../../../src/parser/parser.h#L128) | A node in the arena, with type and place. |
| `Parser::Intern` | [parser.h:138–143](../../../../../src/parser/parser.h#L138) | A vector's contents into the arena. |
| `Parser::Nesting::Nesting`, `Parser::Nesting::~Nesting` | [parser.h:151](../../../../../src/parser/parser.h#L151), [parser.h:153](../../../../../src/parser/parser.h#L153), [parser.h:152](../../../../../src/parser/parser.h#L152) | Up, down. |
| `Parser::Nesting::operator=` | [parser.h:154](../../../../../src/parser/parser.h#L154) | No copying. |
| `Parser::Nesting::too_deep` | [parser.h:155](../../../../../src/parser/parser.h#L155) | More than 1,000, or little stack left. |

The comment at `ToSExpression` promises `parse(print(parse(sql))) == parse(sql)`. That is not so: what is printed is not SQL and cannot be parsed.

## Tests

`tests/unit/parser/`: 41 tests, mostly comparing the printed tree with the expected one.
