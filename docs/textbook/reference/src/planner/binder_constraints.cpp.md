# `src/planner/binder_constraints.cpp`

**Why it exists.** `CHECK`, `FOREIGN KEY` and views have two things in common: the catalog keeps them as SQL text or as links between tables, and a change of one table can break another. This file binds them, and works out what a write brings with it. **Depends on** `binder.h`, the lexer and parser (to read stored SQL again). **Used by** `CREATE`/`ALTER`/`DROP`, by every query on a view, and by every `INSERT`, `UPDATE` and `DELETE`.

**The principle.** Text is stored, not a tree. That keeps the file format independent of the binder and survives new versions, at the price of parsing again on each use and of having to edit text when a column is renamed.

## Small functions

| Function | Defined | What it does |
|---|---|---|
| `BindError` | [binder_constraints.cpp:17–19](../../../../../src/planner/binder_constraints.cpp#L17) | A `kBindError` status. |
| `Lower` | [binder_constraints.cpp:21–25](../../../../../src/planner/binder_constraints.cpp#L21) | ASCII lower case. |
| `Tokens` | [binder_constraints.cpp:28–30](../../../../../src/planner/binder_constraints.cpp#L28) | Runs the lexer over stored SQL. |
| `QuoteName` | [binder_constraints.cpp:32–39](../../../../../src/planner/binder_constraints.cpp#L32) | `"name"`, quotes doubled. |
| `Mentions` | [binder_constraints.cpp:63–69](../../../../../src/planner/binder_constraints.cpp#L63) | Does the SQL contain an identifier with this name? Text only, so a string literal does not count, but a column of the same name in another table does. |
| `Overlap` | [binder_constraints.cpp:71–74](../../../../../src/planner/binder_constraints.cpp#L71) | Do two column lists share a column? |

### `Rename`

<!--facts-->**Where** [binder_constraints.cpp:43–61](../../../../../src/planner/binder_constraints.cpp#L43) · **Called by** `Binder::BindAlterConstraints` · **Calls** `Lower`, `QuoteName`, `Tokens` · **Runs in the tests** 2<!--/facts-->

Replaces a table or column name in a stored `CHECK`.

1. Split the text into tokens.
2. For each identifier with the old name: a table name counts only before a dot, a column name only when not before a dot; skip function names (before a bracket) and type names (after `AS`).
3. Copy the text in between unchanged and write the new name in quotes.

The offset comes from subtracting two pointers into the same string, which is valid because the tokens are views into `sql`. Working on tokens instead of raw text keeps string literals and longer names safe: renaming `a` does not touch `'a'` or `ab`.

## CHECK constraints

### `Binder::BindCheck`

<!--facts-->**Where** [binder_constraints.cpp:80–109](../../../../../src/planner/binder_constraints.cpp#L80) · **Called by** `Binder::BindAlterConstraints`, `Binder::BindConstraints`, `Binder::BindWriteRules` · **Calls** `BindError`, `Binder::BindExpr`, `Binder::ContainsAggregate`, `Binder::SwapState`, `Parser::Parse`, `Status::message`, `TypeName` · **Runs in the tests** 86<!--/facts-->

Binds a stored condition against one table.

1. Parse `"SELECT " + text`: the parser has no entry point for a bare expression.
2. Refuse parameters and aggregates.
3. Swap in an empty `QueryState` with only this table in scope, and cut the link to any enclosing query.
4. Bind; swap back *before* looking at errors.
5. Refuse subqueries, by noticing that `subquery_plans` grew. (The plan of a refused subquery stays there until the statement is thrown away.)
6. Require `BOOLEAN`.
7. Move the parse result into `out_->parsed`, since the bound constants point into its text.

### `Binder::BindWriteRules`

<!--facts-->**Where** [binder_constraints.cpp:113–165](../../../../../src/planner/binder_constraints.cpp#L113) · **Called by** `Binder::BindDelete`, `Binder::BindInsert`, `Binder::BindUpdate` · **Calls** `Binder::BindCheck`, `Catalog::GetTable`, `Catalog::ReferencesTo`, `Overlap` · **Runs in the tests** 5,961<!--/facts-->

Works out everything that writing to a table can reach. This decides which locks are taken before the statement runs.

1. Look up what was already followed for this (table, kind of write). For an update, only columns not seen before count. If nothing is new, stop. This ends the recursion on circles.
2. Add the table to `tables_written`, and on the first visit bind its `CHECK`s.
3. Insert or update of a foreign key's own columns: the table it refers to is read.
4. Delete, or update of a referenced column: for each foreign key that points here,
   - `NO ACTION`, `RESTRICT`: the referring table is read;
   - `CASCADE`: recurse with the same kind of write;
   - `SET NULL`, `SET DEFAULT`: recurse with an update of the key's columns.

**Example.** `customers ← orders ← items`, both with `ON DELETE CASCADE`. `DELETE FROM customers` must lock all three tables exclusively, and all of them *before* it starts. Taking locks while cascading would also be correct under two-phase locking, but would bring deadlocks that ordering the locks avoids.

**Termination.** Each recursion adds at least one (table, write, column) triple to a finite set.

### `Binder::BindConstraints`

<!--facts-->**Where** [binder_constraints.cpp:169–200](../../../../../src/planner/binder_constraints.cpp#L169) · **Called by** `Binder::BindAlterConstraints`, `Binder::BindCreateTable` · **Calls** `BindConstraints::operator()`, `BindError`, `Binder::BindCheck`, `Binder::BindForeignKey`, `Lower` · **Runs in the tests** 540<!--/facts-->

For each constraint of a `CREATE` or `ALTER`: choose a name (`table_column_fkey`, `table_check`, with a number if taken) or refuse a duplicate; then bind it as a trial. `Lower` is called for each comparison, so many constraints on one table cost quadratic time, which does not matter in practice.

### `Binder::BindForeignKey`

<!--facts-->**Where** [binder_constraints.cpp:202–290](../../../../../src/planner/binder_constraints.cpp#L202) · **Called by** `Binder::BindConstraints` · **Calls** `BindError`, `BindForeignKey::operator()`, `Binder::ResolveTable`, `Catalog::FindUniqueIndex`, `Catalog::GetTableIndexes`, `IsNumeric`, `IsSystemTable`, `Lower`, `Schema::ColumnIndex` and 2 more · **Runs in the tests** 41<!--/facts-->

1. Find the target: this very table (perhaps not created yet), or another; never a system table.
2. Resolve both column lists, refusing repeats.
3. Without a column list, use the target's primary key.
4. The two lists must have the same length.
5. The target's columns, in any order, must be exactly those of a unique index. Without one, "the row referred to" would be ambiguous, and every check would scan the table.
6. Types must be equal, or both numeric, or both strings.
7. `SET NULL` needs a nullable column.

`SET DEFAULT` into a missing row is not refused here; the final check at run time finds it.

## Views

### `Binder::BindView`

<!--facts-->**Where** [binder_constraints.cpp:294–315](../../../../../src/planner/binder_constraints.cpp#L294) · **Called by** `Binder::BindFrom`, `Binder::BindViewAlone` · **Calls** `BindError`, `Binder::BindDerived`, `Parser::Parse`, `Status::code`, `Status::message` · **Runs in the tests** 1,819<!--/facts-->

Replaces a view by its query.

1. Refuse a depth over 50. The comment gives the reason: running a query needs stack for every level.
2. Parse the stored text and keep the result in `parsed`.
3. Hide the `WITH` entries around the view: they are not part of its definition.
4. Bind the query as a derived table, isolated from the outer query.
5. On failure, put the view's name in front of the message.

There is no cache: a statement that uses a view parses it each time. And no condition is pushed into it: `SELECT … FROM v WHERE id = 1` computes the whole view and filters afterwards ([chapter 11](../../../11_query_optimisation.md)).

### `Binder::BindCreateView`

<!--facts-->**Where** [binder_constraints.cpp:317–343](../../../../../src/planner/binder_constraints.cpp#L317) · **Called by** `Binder::BindStatement` · **Calls** `BindError`, `Binder::BindDerived`, `Catalog::GetTable`, `Catalog::GetView`, `Lower`, `Schema::columns` · **Runs in the tests** 95<!--/facts-->

Refuses a taken name and parameters, binds the query once to see that it works, and refuses two columns with the same name. The plan is not kept; only the text is stored. The early return through `SLATE_RETURN_IF_ERROR` leaves `view_depth_` raised, which has no effect, because the binder is thrown away.

### `Binder::BindDropView`

<!--facts-->**Where** [binder_constraints.cpp:345–364](../../../../../src/planner/binder_constraints.cpp#L345) · **Called by** `Binder::BindStatement` · **Calls** `BindError`, `Binder::BindViewAlone`, `Catalog::GetTable`, `Catalog::GetView`, `Catalog::Views` · **Runs in the tests** 33<!--/facts-->

Binds every *other* view to find one that uses this. Cost: proportional to the number of views. A table of dependencies in the catalog would make it a lookup and would have to be kept correct; the engine prefers to derive the answer.

### `Binder::BindViewAlone`

<!--facts-->**Where** [binder_constraints.cpp:366–371](../../../../../src/planner/binder_constraints.cpp#L366) · **Called by** `Binder::BindDropView`, `Binder::CheckNoViewUses`, `Binder::CheckViews` · **Calls** `Binder::BindView` · **Runs in the tests** 144<!--/facts-->

Binds one view into a fresh `BoundStatement`, to see what it reads.

### `Binder::CheckViews`

<!--facts-->**Where** [binder_constraints.cpp:373–381](../../../../../src/planner/binder_constraints.cpp#L373) · **Called by** `AlterTable`, `CopyTable` · **Calls** `BindError`, `Binder::BindViewAlone`, `Catalog::Views`, `Status::message` · **Runs in the tests** 59<!--/facts-->

Binds all views and reports the first that fails. Called after an `ALTER TABLE` has changed the catalog, still inside the transaction, so a failure rolls the change back.

### `Binder::CheckNoViewUses`

<!--facts-->**Where** [binder_constraints.cpp:383–395](../../../../../src/planner/binder_constraints.cpp#L383) · **Called by** `Binder::BindAlterConstraints`, `Binder::BindDropTable` · **Calls** `BindError`, `Binder::BindViewAlone`, `Catalog::Views`, `Mentions` · **Runs in the tests** 116<!--/facts-->

Before dropping a table or column, or renaming one: is there a view that reads the table and, if a name is given, mentions it? Because `Mentions` looks at the text alone, this refuses too often rather than too rarely: a view that reads `t` and has a column `x` of *another* table blocks dropping `t.x`. A view with `SELECT *` mentions nothing, so the check lets it pass, and it then has one column fewer.

### `Binder::BindAlterConstraints`

<!--facts-->**Where** [binder_constraints.cpp:399–474](../../../../../src/planner/binder_constraints.cpp#L399) · **Called by** `Binder::BindAlterTable` · **Calls** `BindError`, `Binder::BindCheck`, `Binder::BindConstraints`, `Binder::CheckNoViewUses`, `Binder::CollectBoundColumns`, `Lower`, `Rename`, `Schema::column` · **Runs in the tests** 71<!--/facts-->

What each form of `ALTER TABLE` means for the constraints.

| Action | Work |
|---|---|
| Add column, add constraint | Bind the new constraints against the table as it will be; remember which are new, so that existing rows are tested |
| Drop constraint | Remove it from the lists by name; an error if there is none |
| Drop column | Refuse if a `CHECK` or foreign key uses it; shift the numbers of later columns down by one |
| Rename | Edit the text of the `CHECK`s; refuse if a view would break |

Two unnamed statements in one: `std::erase_if` on both lists, and the sum of removed items tells whether anything was found.

## Tests

`tests/unit/api/constraints_test.cpp`; `rollback_test.cpp` for the undoing of schema changes.
