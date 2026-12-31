# `src/parser/ast_printer.cpp`

**Why it exists.** Writes a tree as text, in the style of Lisp: `(select a (from t) (where (= b 1)))`. For tests, where comparing one line replaces twenty checks of pointers.

**It has a second use that is not in its opening comment.** The binder decides *by this text* whether two aggregate or window functions are the same. A comment inside `PrintWindow` knows it: "Two calls are the same one if they print alike, so nothing may be left out."

**Confirmed defect (R-35), wrong results.** Things *are* left out:

- Subqueries: `SubqueryExpr`, `ExistsExpr` and `InSubqueryExpr` have no case, so all print `<expr>`.
- Types of numbers: `4` and `4e0` both print `4`.

| Query, with n = 10, 20, 30 | Slate | Right |
|---|---|---|
| `SELECT SUM(n + (SELECT 1)), SUM(n + (SELECT 100)) FROM t` | 63, 63 | 63, 360 |
| `SELECT SUM(n/4), SUM(n/4e0) FROM t` | 14, 14 | 14, 15 |

**Remedy.** A function that compares two trees, node by node. Without a `default` in its `switch`, the compiler reports each forgotten kind (`-Wswitch`).

**Lesson.** Text for people and identity for programs are two different things. When one function serves both, sooner or later someone shortens the text.

| Function | Defined | What it does |
|---|---|---|
| `ToSExpression` | [ast_printer.cpp:304–308](../../../../../src/parser/ast_printer.cpp#L304), [ast_printer.cpp:310–467](../../../../../src/parser/ast_printer.cpp#L310) | An expression or a statement as text. |
| `PrintExpr` | [ast_printer.cpp:50–192](../../../../../src/parser/ast_printer.cpp#L50) | All expressions; recursive. |
| `PrintSelect` | [ast_printer.cpp:231–300](../../../../../src/parser/ast_printer.cpp#L231) | Queries. |
| `PrintTableRef` | [ast_printer.cpp:19–48](../../../../../src/parser/ast_printer.cpp#L19) | The `FROM` clause. |
| `PrintWindow` | [ast_printer.cpp:194–229](../../../../../src/parser/ast_printer.cpp#L194) | `OVER (…)`, frame included. |

`ALTER TABLE` prints only the table's name, so a test by text cannot tell its six forms apart.
