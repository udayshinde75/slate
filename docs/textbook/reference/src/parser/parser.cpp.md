# `src/parser/parser.cpp`

**Why it exists.** All statements of SQL, except expressions. **Pattern of every function:** consume the first word, create the node, follow the grammar with `Expect` and `Match`, collect lists in a vector, copy them into the arena at the end.

### `Parser::Run`

<!--facts-->**Where** [parser.cpp:32–49](../../../../../src/parser/parser.cpp#L32) · **Called by** `Parser::Parse` · **Calls** `Lexer::Tokenize`, `Parser::Check`, `Parser::ErrorAt`, `Parser::Match`, `Parser::ParseStatement`, `Parser::Peek` · **Runs in the tests** 37,651<!--/facts-->

Divides into tokens, parses *one* statement, allows a semicolon, and insists that nothing follows. Ignoring the rest would hide an SQL injection such as `…; DROP TABLE t`.

### `Parser::ParseSetOperation`

<!--facts-->**Where** [parser.cpp:128–159](../../../../../src/parser/parser.cpp#L128) · **Called by** `Parser::ParseSelect` · **Calls** `Parser::Advance`, `Parser::Check`, `Parser::ErrorAt`, `Parser::Expect`, `Parser::MakeNode`, `Parser::Match`, `Parser::MatchWord`, `Parser::ParseSelect`, `Parser::ParseSelectCore` and 2 more · **Runs in the tests** 12,855<!--/facts-->

`UNION`, `INTERSECT`, `EXCEPT` with precedence climbing: `INTERSECT` binds more tightly, equal ones are read from the left.

**Example.** `a UNION b INTERSECT c` = `a UNION (b INTERSECT c)`.

### `Parser::ParseSelect`

<!--facts-->**Where** [parser.cpp:161–212](../../../../../src/parser/parser.cpp#L161) · **Called by** `Parser::ParseCreateView`, `Parser::ParseInfix`, `Parser::ParseInsert`, `Parser::ParsePrefix`, `Parser::ParseSetOperation`, `Parser::ParseStatement`, `Parser::ParseTableRef` · **Calls** `Parser::Check`, `Parser::ErrorAt`, `Parser::Expect`, `Parser::Intern`, `Parser::MakeNode`, `Parser::Match`, `Parser::MatchWord`, `Parser::Nesting::too_deep`, `Parser::ParseColumnNames` and 4 more · **Runs in the tests** 12,847<!--/facts-->

`WITH`, the query, `ORDER BY`, `LIMIT`, `OFFSET`. If a combined or parenthesised query is followed by `ORDER BY`, it is packed: `SELECT * FROM (…) ORDER BY …`. So the binder knows only one form.

### `Parser::ParseSelectCore`

<!--facts-->**Where** [parser.cpp:214–252](../../../../../src/parser/parser.cpp#L214) · **Called by** `Parser::ParseSetOperation` · **Calls** `Parser::Advance`, `Parser::Check`, `Parser::Expect`, `Parser::Intern`, `Parser::MakeNode`, `Parser::Match`, `Parser::ParseExpr`, `Parser::ParseFromClause` · **Runs in the tests** 12,553<!--/facts-->

One `SELECT` up to `HAVING`, in the order of the clauses. An alias without `AS` is any name that follows; a forgotten comma, `SELECT a b FROM t`, thus silently becomes an alias, as in every SQL system.

### `Parser::ParseFromClause`

<!--facts-->**Where** [parser.cpp:254–301](../../../../../src/parser/parser.cpp#L254) · **Called by** `Parser::ParseSelectCore`, `Parser::ParseTableRef` · **Calls** `Parser::Advance`, `Parser::Check`, `Parser::ErrorAt`, `Parser::Expect`, `Parser::MakeNode`, `Parser::Match`, `Parser::Nesting::too_deep`, `Parser::ParseExpr`, `Parser::ParseTableRef` and 1 more · **Runs in the tests** 11,606<!--/facts-->

Tables and joins, from left to right: `a JOIN b JOIN c` = `(a JOIN b) JOIN c`. The loop builds a tree that leans to the left and counts no depth. With 50,000 tables the *binder's* recursion overflows the stack (**R-4**).

### `Parser::ParseTypeName`

<!--facts-->**Where** [parser.cpp:426–473](../../../../../src/parser/parser.cpp#L426) · **Called by** `Parser::ParseColumnDef`, `Parser::ParsePrefix` · **Calls** `DecimalLength`, `Parser::Advance`, `Parser::ErrorAt`, `Parser::Expect`, `Parser::Match`, `Parser::ParseSize`, `TokenTypeName` · **Runs in the tests** 1,370<!--/facts-->

Types, with synonyms. `SMALLINT` becomes `INTEGER` and `REAL` `FLOAT`: at least as wide. `DECIMAL(p, s)` must have valid digits. `INTEGER(5)` is accepted and the 5 kept without meaning.

### `Parser::ParseColumnDef`

<!--facts-->**Where** [parser.cpp:560–608](../../../../../src/parser/parser.cpp#L560) · **Called by** `Parser::ParseAlter`, `Parser::ParseCreate` · **Calls** `Parser::Check`, `Parser::ErrorAt`, `Parser::Expect`, `Parser::Intern`, `Parser::Match`, `Parser::ParseCheck`, `Parser::ParseConstraintName`, `Parser::ParseExpr`, `Parser::ParseReferences` and 2 more · **Runs in the tests** 1,328<!--/facts-->

A column with any number of additions in any order. A bare `DECIMAL` is refused: by the standard it has no decimal places and would drop the cents without a word.

### `Parser::ParseCreate`

<!--facts-->**Where** [parser.cpp:610–675](../../../../../src/parser/parser.cpp#L610) · **Called by** `Parser::ParseStatement` · **Calls** `Parser::Advance`, `Parser::Check`, `Parser::ErrorAt`, `Parser::Expect`, `Parser::Intern`, `Parser::MakeNode`, `Parser::Match`, `Parser::MatchIfExists`, `Parser::MatchWord` and 5 more · **Runs in the tests** 2,632<!--/facts-->

`CREATE TABLE`, `INDEX`, `UNIQUE INDEX`, `VIEW`. Table constraints and columns may be mixed.

### `Parser::ParseAlter`

<!--facts-->**Where** [parser.cpp:698–753](../../../../../src/parser/parser.cpp#L698) · **Called by** `Parser::ParseStatement` · **Calls** `ParseAlter::operator()`, `Parser::Check`, `Parser::ErrorAt`, `Parser::Expect`, `Parser::Intern`, `Parser::MakeNode`, `Parser::Match`, `Parser::MatchWord`, `Parser::ParseColumnDef` and 3 more · **Runs in the tests** 83<!--/facts-->

Six changes. Its words are not reserved, so it must sometimes look two tokens ahead: is `rename to x` "rename the table to x", or a column called `to`?

### `Parser::TextSince`

<!--facts-->**Where** [parser.cpp:497–501](../../../../../src/parser/parser.cpp#L497) · **Called by** `Parser::ParseCheck`, `Parser::ParseCreateView` · **Runs in the tests** 1,932<!--/facts-->

The original SQL from one token to the last. Views and conditions are stored as text.

### `Parser::ParseExplain`

<!--facts-->**Where** [parser.cpp:793–802](../../../../../src/parser/parser.cpp#L793) · **Called by** `Parser::ParseStatement` · **Calls** `Parser::Advance`, `Parser::Check`, `Parser::MakeNode`, `Parser::ParseStatement`, `Parser::Peek` · **Runs in the tests** 409<!--/facts-->

`EXPLAIN` and any statement, even another `EXPLAIN`: this recursion has no limit (**R-4**). `ANALYZE` is recognised only in capitals (**R-19**), because it is compared directly instead of with `MatchWord`.

| Function | Defined | What it does |
|---|---|---|
| `JoinTypeName`, `SetOpName` | [parser.cpp:13–22](../../../../../src/parser/parser.cpp#L13), [parser.cpp:108–116](../../../../../src/parser/parser.cpp#L108) | Names. |
| `Parser::Parse` | [parser.cpp:24–30](../../../../../src/parser/parser.cpp#L24) | The entrance. |
| `Parser::Peek` | [parser.cpp:53–56](../../../../../src/parser/parser.cpp#L53) | A token ahead; past the end always the last, `EOF`. |
| `Parser::Match` | [parser.cpp:58–62](../../../../../src/parser/parser.cpp#L58) | Consumes it if it is of this type. |
| `Parser::Advance` | [parser.cpp:64–68](../../../../../src/parser/parser.cpp#L64) | Consumes one; never beyond the end. |
| `Parser::Expect` | [parser.cpp:70–75](../../../../../src/parser/parser.cpp#L70) | Consumes it or reports what was expected and found. |
| `Parser::ErrorAt` | [parser.cpp:77–81](../../../../../src/parser/parser.cpp#L77) | An error with its place. |
| `Parser::ParseStatement` | [parser.cpp:85–106](../../../../../src/parser/parser.cpp#L85) | Chooses by the first word. |
| `Parser::MatchWord` | [parser.cpp:118–126](../../../../../src/parser/parser.cpp#L118) | A word that is not reserved. It also matches in double quotes. |
| `Parser::ParseTableRef` | [parser.cpp:303–335](../../../../../src/parser/parser.cpp#L303) | A table, a query in parentheses, or a join in parentheses. |
| `Parser::ParseInsert`, `Parser::ParseUpdate`, `Parser::ParseDelete` | [parser.cpp:337–375](../../../../../src/parser/parser.cpp#L337), [parser.cpp:377–400](../../../../../src/parser/parser.cpp#L377), [parser.cpp:402–413](../../../../../src/parser/parser.cpp#L402) | The three changes. |
| `Parser::ParseSize` | [parser.cpp:415–424](../../../../../src/parser/parser.cpp#L415) | A whole number in parentheses. |
| `Parser::MatchIfExists` | [parser.cpp:475–484](../../../../../src/parser/parser.cpp#L475) | `IF EXISTS`, `IF NOT EXISTS`. |
| `Parser::ParseColumnNames` | [parser.cpp:486–495](../../../../../src/parser/parser.cpp#L486) | `(a, b, c)`. |
| `Parser::ParseConstraintName` | [parser.cpp:503–507](../../../../../src/parser/parser.cpp#L503) | `CONSTRAINT name`, or nothing. |
| `Parser::ParseCheck` | [parser.cpp:509–517](../../../../../src/parser/parser.cpp#L509) | `CHECK (…)`; parses the condition only to find its end, and keeps the text. |
| `Parser::ParseReferences` | [parser.cpp:519–544](../../../../../src/parser/parser.cpp#L519) | `REFERENCES t (a) ON DELETE …`. |
| `Parser::ParseTableConstraint` | [parser.cpp:546–558](../../../../../src/parser/parser.cpp#L546) | `CHECK` or `FOREIGN KEY`. |
| `Parser::ParseCreateView` | [parser.cpp:677–694](../../../../../src/parser/parser.cpp#L677) | A view. |
| `Parser::ParseDrop` | [parser.cpp:755–779](../../../../../src/parser/parser.cpp#L755) | Table, index, view. |
| `Parser::ParseTransaction` | [parser.cpp:781–791](../../../../../src/parser/parser.cpp#L781) | `BEGIN`, `COMMIT`, `ROLLBACK`; isolation levels cannot be named. |
