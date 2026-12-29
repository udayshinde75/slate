# Phase 9: SQL front end — lexer, parser, binder

**341 tests passing.** Text now becomes tokens. Parser, AST and binder follow.

## slate_parser depends on slate_common and nothing else

That is the single most important structural decision in this phase, and it is enforced by the
linker rather than by discipline: no catalog, no buffer pool, no I/O, no global state.

The payoff is immediate. `SurvivesArbitraryBytes` runs 20,000 random byte strings through the lexer
per test run, and it costs 40ms because there is no database to set up. A lexer entangled with the
catalog could not be fuzzed like that at any price.

Name resolution belongs to the binder, which will live in `slate_planner`. The design doc calls
merging the two the most common mistake in hobby database projects; keeping them apart is what makes
"text in, tokens out" a total function.

## Zero allocation on the common path

Every token's `text` is a `std::string_view` into the caller's SQL. The arena is touched only when a
string literal contains a doubled quote and must be unescaped -- there is a test asserting that a
plain `'literal'` points into the SQL buffer and not into the arena.

## The details that bite

Each of these has a test, because each is silent when wrong:

- **`'it''s'`** -- a doubled quote is an escaped quote, not a terminator. Getting this wrong
  truncates every value containing an apostrophe, which is most human names.
- **`"select"`** -- a quoted identifier is never a keyword. Otherwise a column legitimately named
  `select` is unusable.
- **Maximal munch** -- `<=` is one token. `< =` is two.
- **`1.2.3`** must not lex as a single number. It becomes `1.2` then `.3`; rejecting it is the
  parser's job, and the lexer's job is only to not swallow it whole.
- **A comment marker inside a string is text**, and an unterminated block comment consumes the rest
  rather than erroring, which is what every SQL implementation does.
- **Line and column on every token**, so errors can point at the offending text rather than saying
  "syntax error".

## Keyword table

Sorted `constexpr` array, binary searched, with a `static_assert` that it is sorted -- so a keyword
added in the wrong place fails the build rather than becoming silently unfindable. Lookup lowercases
into a stack buffer; SQL keywords are case-insensitive and the lookup must not allocate.

`EveryKeywordRoundTrips` checks all 71 resolve to themselves. A missing entry is otherwise silent
until some query using that word mysteriously fails to parse.

The array size is deduced via `std::to_array` rather than hand-written. The first version said 66
for a 71-element list and did not compile, which is the cheap version of that mistake.

## Parser: recursive descent for statements, Pratt for expressions

**366 tests passing, ASan clean.** SQL now becomes an arena-allocated AST.

Pratt handles SQL's operator zoo -- `IS NULL` (postfix), `BETWEEN a AND b` (ternary),
`IN (list)`, `LIKE`, unary minus versus binary minus -- with one function and a binding-power table.
Recursive descent would need a cascade of `ParseOr -> ParseAnd -> ParseComparison -> ParseAdditive`
and a new function per precedence level.

Statements are recursive descent: SELECT (with joins, GROUP BY, HAVING, ORDER BY, LIMIT/OFFSET),
INSERT (VALUES and INSERT..SELECT), UPDATE, DELETE, CREATE TABLE, DROP TABLE, CREATE INDEX,
BEGIN/COMMIT/ROLLBACK, EXPLAIN.

### The BETWEEN trap, and how the table solves it

`a BETWEEN 1 AND 10 AND b = 2` contains two ANDs meaning different things. Parsing the bounds at
`kBpAnd + 1` stops `ParseExpr` consuming the boolean AND, so the bound ends where it should:

```
(where (AND (between a 1 10) (= b 2)))
```

There is a test for exactly this, because the wrong parse is a *valid-looking* expression that
silently means something else.

### The AST is pure syntax

`SELECT nosuchcolumn FROM nosuchtable` parses fine. Deciding it is meaningless belongs to the binder,
which has the catalog. Keeping that line sharp is what makes the parser a total function from text
to tree -- and what lets `SurvivesArbitraryBytes` and `SurvivesRandomTokenSequences` run 20,000
inputs per test run with no database in sight.

Trailing input is **rejected**, not ignored. Quietly dropping the second half of
`SELECT 1; DROP TABLE t` is how injection stops looking like an error.

## The bug: a std::string that moved out from under every token

Five tests failed with identifiers rendered as random bytes -- `(delete \xFD)`, `(drop-table \xAC)`.

`ParseResult` held the owned SQL as a `std::string` member and was returned by value. Moving a
**short** string relocates its buffer under SSO, so every `string_view` into it dangled. Long
identifiers survived; short ones like `t` and `a` did not, which is precisely the SSO boundary.

Fixed by holding it as `std::unique_ptr<std::string>`: moving the result now moves a pointer rather
than the characters.

**Worth generalising.** The zero-copy design -- tokens as views into the caller's buffer -- is right,
and this is its characteristic failure: not a use-after-free of freed memory, but a use-after-move of
memory that is still perfectly valid and no longer where anyone was looking. ASan does not catch it,
because nothing was freed. Only the assertions caught it, and only because they compared text rather
than checking that parsing merely succeeded.

## Binder: AST + catalog -> logical plan

**400 tests passing, ASan clean.** This is where SQL stops being text and becomes a question about
actual tables.

### Bound expressions are a different type from AST expressions

It is tempting to annotate the AST in place. A distinct `BoundExpr` tree means the planner *cannot*
accidentally see an unresolved node -- the type system enforces that binding happened, rather than a
comment asking politely.

### Columns become positions

`SELECT name FROM users` binds to `(project #0.1 (get users))`: table 0, column 1. After binding,
nothing downstream ever looks at a string again, which is what makes execution array indexing rather
than hashing.

### The plan pipeline IS SQL's evaluation order

```
Get -> Filter(WHERE) -> Aggregate -> Filter(HAVING) -> Projection -> Distinct -> Sort -> Limit
```

Writing it down explicitly resolves most of the confusion about why HAVING can see aggregates and
WHERE cannot: WHERE runs before grouping exists.

### Most of the tests are about errors

Every one of these parses perfectly -- the parser has no catalog and cannot know better:

- unknown table, unknown column, ambiguous column (the error **names the candidates**)
- `SELECT orders.id FROM users` says *"no table named orders in this query"*, not "no such column".
  Those are different problems and a user needs to know which one they have.
- `WHERE age` -- the predicate must be BOOLEAN, not merely non-null
- `WHERE name > 5` -- **no implicit string/number coercion.** Allowing it is the source of a whole
  class of silently-wrong results.
- `INSERT INTO users (name) VALUES ('bob')` where id is NOT NULL -- caught at bind time
- `UPDATE users SET age = 1, age = 2` -- assigning a column twice is a mistake, not a merge
- `LIMIT age` -- LIMIT must be a constant, because it has to be known before execution starts
- a CASE whose branches have no common type, because nothing downstream can allocate space for it

NULL literals and parameters have no type of their own and take the other side's, which is why
`WHERE name = ?` and `WHERE age = ?` both bind.

### INSERT rows are built full-width in schema order

`INSERT INTO users (name, id) VALUES ('bob', 1)` binds to `(insert users (row 1 'bob' NULL))` --
reordered, with omitted columns filled. The executor never has to consult the column list again.

## The test that was wrong

`RejectsDuplicateTableNameWithoutAnAlias` failed, and the binder was right: `FROM users, users` is a
*join*, so it hits the not-yet-implemented-join error before the duplicate-name check. The test now
asserts what is actually true, and the duplicate-name check is documented as unreachable until joins
land -- rather than being "fixed" by reordering two error messages to satisfy a test.

## Not implemented, and the errors say so

Joins, GROUP BY / HAVING, INSERT ... SELECT. Each returns an explicit "not implemented yet" rather
than something misleading about columns.

## Next

The executor: a Volcano-style iterator tree over these logical operators, and the first point at
which a SQL string produces rows.
