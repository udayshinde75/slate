# 9. The SQL parser

From text to a tree. **Files:** `src/parser/`, [`arena.h`](reference/src/common/arena.h.md). **After this:** [execution](10_query_execution.md).

## 9.1 The problem

`SELECT a + b * 2 FROM t` is a row of 23 characters. The rest of the engine needs to know that this is a query of one table with one expression, and that `b * 2` is calculated first.

It happens in three steps, each with one question:

| Step | Question | Result | In Slate |
|---|---|---|---|
| Lexer | Which *words*? | tokens | [`Lexer::Next`](../../src/parser/lexer.cpp#L260) |
| Parser | Which *structure*? | tree | [`Parser::Run`](../../src/parser/parser.cpp#L32) |
| Binder | What do the names *mean*? | plan | [chapter 11](11_query_optimisation.md) |

`SELECT frog FROM t` is correct for the lexer and the parser. Only the binder knows that `t` has no column `frog`. The parser knows no catalog, so it can be tested with nothing but strings.

## 9.2 The lexer

It cuts the text into tokens: keyword, name, number, string, sign. By the first character it is clear which kind follows. Three things need care:

**The longest sign wins.** `<=` is one token, not `<` and `=`. The rule is called *maximal munch*.

**Quotes.** `'…'` is a value, `"…"` a name. A quote inside is doubled: `'it''s'`. Only then must the text be copied. Otherwise the token just *points* into the SQL, a `std::string_view`; a statement of 10,000 values makes hardly any copy.

**Keywords.** A sorted table and binary search. That the table *is* sorted is checked by the compiler:

```cpp
static_assert(KeywordsAreSorted());
```

A mistake there would mean that some words are not recognised, depending on their neighbours: nasty to find when running, impossible to miss when compiling.

## 9.3 The statements: recursive descent

One function for each rule of the grammar. `ParseSelect` calls `ParseFromClause`, which calls `ParseTable`, which calls `ParseSelect` for a query in brackets. The grammar can be read off the code.

```cpp
// WHERE is optional; what follows must be an expression
if (Match(TokenType::kWhere)) {
  SLATE_ASSIGN_OR_RETURN(select->where, ParseExpr());
}
```

Two helpers carry nearly everything: `Match` takes a token if it is there, `Expect` insists on it and reports line and column.

## 9.4 Expressions: why recursive descent is not enough

`a + b * c = 7`. How does one express that `*` binds more strongly than `+`, and `+` more strongly than `=`? The classical answer is one function for each level: `Or` calls `And`, that calls `Comparison`, `Sum`, `Product`, `Factor`. Seven functions, and each number goes down through all seven.

**Pratt's idea (1973).** Give each operator a number, its *binding power*. Then one function is enough:

> `Expr(min)`: read an operand. As long as the next operator has at least power `min`, take it, read its right side with `Expr(power + 1)`, and put the two together.

**Intuition.** Two operators pull at the same operand. In `a + b * c`, `+` pulls at `b` with 50, `*` with 60. The stronger gets it.

| Power | Operators in Slate |
|---|---|
| 10 | `OR` |
| 20 | `AND` |
| 30 | `NOT` |
| 40 | `=` `<>` `<` `<=` `>` `>=` `IS` `IN` `LIKE` `BETWEEN` |
| 45 | `\|\|` |
| 50 | `+` `-` |
| 60 | `*` `/` `%` |
| 70 | minus sign in front |

### The whole thing in 30 lines

This program compiles and runs. It uses `|`, `&` and `!` for OR, AND, NOT, to do without a lexer.

```cpp
static int Power(char op) {
  switch (op) {
    case '|': return 10;            // OR
    case '&': return 20;            // AND
    case '=': case '<': return 40;
    case '+': case '-': return 50;
    case '*': case '/': return 60;
    default: return 0;              // not an operator: ends the loop
  }
}
std::string Prefix() {
  const char c = Peek();
  ++at;
  if (c == '(') { std::string e = Expr(0); Peek(); ++at; return e; }
  if (c == '-') return "(- " + Expr(70) + ")";
  if (c == '!') return "(not " + Expr(30) + ")";
  return std::string(1, c);         // a name or a digit
}
std::string Expr(int min) {
  std::string left = Prefix();
  while (true) {
    const char op = Peek();
    const int power = Power(op);
    if (power == 0 || power < min) break;
    ++at;
    left = std::string("(") + op + " " + left + " " + Expr(power + 1) + ")";
  }
  return left;
}
```

### Trace of `a + b * c = 7 & ! d`

Real output, with the calls indented:

```text
Expr(0)
  Expr(51)              after a +
    Expr(61)            after b *      61 > 40: "=" ends it
    = c
  = (* b c)                            51 > 40: "=" ends this too
  Expr(41)              after =
  = 7                                  41 > 20: "&" ends it
  Expr(21)              after &
    Expr(30)            after !
    = d
  = (not d)
= (& (= (+ a (* b c)) 7) (not d))
```

Each number in brackets is a threshold: "whatever is weaker than this is none of my business".

**Why `power + 1`?** `a - b - c` must be `(a - b) - c`. After the first `-` the right side is read with 51; the second `-` has 50, ends it, and is then taken by the outer loop. With `power` instead, it would become `a - (b - c)`. For an operator that is to associate to the right, such as a power sign, one would do exactly that.

**What Pratt handles without effort,** and grammars do not: something in front (`-a`), behind (`x IS NULL`), or in several parts (`x BETWEEN a AND b`, `CASE … END`). All are special cases in `ParsePrefix` or `ParseInfix`.

[`Parser::ParseExpr`](../../src/parser/parse_expression.cpp#L121), [`Parser::ParsePrefix`](../../src/parser/parse_expression.cpp#L226) and [`Parser::ParseInfix`](../../src/parser/parse_expression.cpp#L438) are this, with everything SQL demands.

## 9.5 Two traps in SQL

**`BETWEEN a AND b`.** Its `AND` is not the logical one. Reading `a` must stop before `AND`, so Slate reads both bounds with power 21. That solves the trap everyone knows, and leaves another:

| Written | Read as | Should be |
|---|---|---|
| `n BETWEEN 5 AND 15 = TRUE` | `n BETWEEN 5 AND (15 = TRUE)` | `(n BETWEEN 5 AND 15) = TRUE` |

Comparisons have 40, more than 21, and are drawn into the bound. That is **R-36**, a confirmed defect. With 41 for both bounds, `AND` *and* comparisons stop them.

**`NOT`.** In front of an operand it is an operator (30). Behind one it belongs to what follows: `x NOT IN (…)`. In a column definition `DEFAULT 5 NOT NULL` it belongs to neither. Slate looks one token ahead.

## 9.6 Depth

Recursion uses the stack, and the *user* determines the depth. 100,000 opening brackets would end the process. So a counter allows a depth of 1,000, and `StackIsLow` looks at the stack that is really left.

Two paths were forgotten: `EXPLAIN EXPLAIN EXPLAIN …`, and a long list of tables (**R-4**). *Whatever recursion the input controls needs a limit, and all of it.*

## 9.7 Where the tree lives

A tree consists of hundreds of tiny nodes that are created together and die together. `new` for each would be slow and scattered. Slate uses an *arena*: a large block from which pieces are cut off, one after another. To free everything, free the blocks.

| | `new` per node | Arena |
|---|---|---|
| Allocating | ~20–50 ns | a few ns |
| Neighbours in the tree are neighbours in memory | by chance | yes |
| Freeing | each one | all at once |
| Destructors | run | **do not run** |

The last line is the trap. A node with a `std::vector` would leak it. [`Arena`](../../src/common/arena.h#L23) refuses at compile time any type whose destructor does something; lists are therefore `std::span`s to arrays in the arena.

**Lifetimes.** The tokens point into the SQL, the tree into the arena. `ParseResult` owns the arena; the SQL must be kept by the caller. [Chapter 4](04_memory_and_object_lifetime.md) draws the picture.

## 9.8 Why written by hand?

*Recorded in the source and the design document:* control over error messages; SQL fits badly into the grammars of generators; no additional tool in the build.

| | By hand | Generator (Bison) |
|---|---|---|
| Error messages | as good as you make them | "syntax error" |
| Ambiguities in the grammar | you do not notice them | reported |
| Changing the grammar | code | a line in the grammar |

PostgreSQL uses Bison, SQLite its own generator, Clang and GCC parse by hand.

The weak point is the second line. R-36 is an ambiguity that nobody reported.

## 9.9 Common mistakes

1. *"The parser checks whether the table exists."* The binder does.
2. *"Precedence is a matter for the lexer."* It is a matter of structure.
3. *"Prepared statements are faster because of the parser."* In Slate they are *safer*: a value can never become SQL. The text is still parsed each time.
4. *"A string_view is always fine for a token."* Only as long as the text lives.

## 9.10 Exercises

1. Extend the small parser with `^`, associating to the right. *(Power 80, right side with 80.)*
2. Add `BETWEEN`, written `x ~ a & b`. Repeat R-36, then repair it.
3. How would you report several errors at once? *(Skip to the next safe point, such as `;`, and go on.)*
4. Write a test that finds R-36 *without* thinking of it. *(Print a random tree with brackets everywhere, and with as few as the table allows; parse both; compare.)*

## 9.11 Questions

1. *Complexity?* O(n): each token is taken once, and each call either takes one or ends.
2. *How does SQL injection arise, and what helps?* Text of the user becomes structure. With `?` it is put in *after* parsing.
3. *What does the parser do with `SELECT 1; DROP TABLE t`?* Refuses it. Only one statement per call.
