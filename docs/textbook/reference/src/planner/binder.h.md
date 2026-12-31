# `src/planner/binder.h`

**Why it exists.** Declares the binder, which turns a syntax tree into a plan: it looks up tables and columns, checks types, expands `*`, decides on indexes, and collects which tables must be locked. **Used by** `Connection` (once per statement) and the executor (`CheckViews` after `ALTER TABLE`). **Depends on** the catalog, the parser and the plan types. It is the only place that knows both SQL and the catalog.

The implementation is split over three files: [`binder.cpp`](binder.cpp.md) (queries, writes, tables), [`binder_constraints.cpp`](binder_constraints.cpp.md) (`CHECK`, foreign keys, views) and [`binder_window.cpp`](binder_window.cpp.md).

## Types

### `BoundStatement`

<!--facts-->**Where** [binder.h:34–55](../../../../../src/planner/binder.h#L34)<!--/facts-->

**Purpose.** Everything about one bound statement, ready to lock and run.

| Member | Purpose |
|---|---|
| `arena` | Owns every bound expression |
| `subquery_plans` | Owns the plans of subqueries; the expressions hold plain pointers to them |
| `derived_tables` | Owns the descriptions of queries used as tables, and of a table being created |
| `plan` | The root |
| `output_names` | Column headings of a query |
| `parameter_count` | How many values must be supplied |
| `tables_read`, `tables_written` | What to lock. A table that is written is in both |
| `views_read` | For "drop that view first" |
| `checks` | The bound `CHECK`s of every table the statement can write to, also through a cascade |
| `parsed` | The parsed SQL of views and `CHECK`s; the plan's strings point into it |
| `explain` | Show the plan instead of running it |

**Invariant.** The statement points into three things it does not own: the caller's `ParseResult`, the catalog's `TableInfo`s, the SQL text. All must outlive it. `Connection` guarantees that by binding again for every execution and holding the table locks until the end.

**Copy and move.** Only movable, because of the arena and the `unique_ptr`s. Moving keeps all internal pointers valid, since the nodes sit in blocks on the heap. The order of members matters for destruction: members die in reverse order, so `parsed` and `plan` go before `arena`. No destructor follows a pointer into another member, so any order would work.

**Threads.** One at a time.

### `Binder`

<!--facts-->**Where** [binder.h:57–355](../../../../../src/planner/binder.h#L57)<!--/facts-->

**Purpose.** The state while one statement is being bound. Created on the stack inside `Bind`, gone afterwards.

| Member | Purpose |
|---|---|
| `out_`, `catalog_` | Where results go, where names come from. Not owned |
| `force_indexes_` | For tests: take an index whatever it costs |
| `scope_` | The tables visible now, in `FROM` order |
| `common_tables_` | The `WITH` entries in effect, latest last |
| `correlation_` | The link to the enclosing query; null outside a subquery |
| `output_columns_` | The columns of the query bound last, a second return value |
| `rules_seen_`, `write_seen_` | Which writes were already followed through the foreign keys, so that a circle ends |
| `aggregate_` | Set while binding above a `GROUP BY` |
| `group_key_forms_`, `aggregate_forms_`, `group_key_types_` | Printed forms of keys and aggregates, for recognising them again |
| `in_aggregate_argument_` | Inside `SUM(…)`: plain columns are allowed here |
| `windows_` | The window functions met so far |
| `view_depth_` | How many views deep |

**Pattern.** One pass, top-down, over a tree, with the context in members ("ambient state"). The advantage is short signatures. The disadvantage is that each nested query must save and restore the context correctly, which `SwapState` and `BindNested` do in one place. Passing an immutable context object down would make forgetting impossible.

**Alternatives.** Many systems separate *analysis* (names and types) from *planning* (choice of access path). Slate does both at once: `TryIndexScan` is called while `WHERE` is being bound. That is short, but it has costs: the key expression is bound twice (finding R-16), and there is no point at which the whole query is known and could be rearranged, for instance to reorder joins.

### `Binder::ScopeEntry`

<!--facts-->**Where** [binder.h:82–98](../../../../../src/planner/binder.h#L82)<!--/facts-->

One table in `FROM`: the `name` it goes by, its `table`, its `index`, the `column_offset` at which its columns start in a joined row, and `nullable_side`, set if an outer join can fill it with NULLs.

### `Binder::Windows`

<!--facts-->**Where** [binder.h:146–153](../../../../../src/planner/binder.h#L146)<!--/facts-->

The `LogicalWindow` being filled (`op`), the printed forms by which equal windows and functions are found again, the column references to fix once the row's width is known, and `inside`, which refuses nesting.

### `Binder::QueryState`

<!--facts-->**Where** [binder.h:158–166](../../../../../src/planner/binder.h#L158)<!--/facts-->

Everything that belongs to one `SELECT`: scope, grouping, windows. `SwapState` exchanges it with the binder's own members. The same members exist twice, once here and once in `Binder`; a single member of type `QueryState` would remove both the repetition and `SwapState`'s list of nine swaps, in which a new member could be forgotten.

### `Binder::Correlation`

<!--facts-->**Where** [binder.h:170–176](../../../../../src/planner/binder.h#L170)<!--/facts-->

The link from a subquery to the query around it: that query's set-aside state (`outer`), its own link (`parent`), what the subquery reads from it (`values`, with their printed `forms`), and `refs`, how many references there were. It lives on the stack of `BindNested`.

### `Binder::Nested`

<!--facts-->**Where** [binder.h:177–181](../../../../../src/planner/binder.h#L177)<!--/facts-->

What a nested query may see. `kSubquery`: the enclosing query's row. `kDerived`: what the enclosing query itself may see from further out, but not its tables (standard SQL without `LATERAL`). `kIsolated`: nothing, for `WITH`, views and the source of an `INSERT`.

### `Binder::Write`

<!--facts-->**Where** [binder.h:138](../../../../../src/planner/binder.h#L138)<!--/facts-->

Insert, update or delete: the kinds of write that foreign keys react to differently.

### `Binder::RangeBound`

<!--facts-->**Where** [binder.h:228–231](../../../../../src/planner/binder.h#L228)<!--/facts-->

One end of a range: the unbound value expression and whether it is included.

### `Binder::ColumnRange`

<!--facts-->**Where** [binder.h:232–235](../../../../../src/planner/binder.h#L232)<!--/facts-->

A lower and an upper `RangeBound` for one column.

### `Binder::CallKind`

<!--facts-->**Where** [binder.h:263](../../../../../src/planner/binder.h#L263)<!--/facts-->

What `Contains` looks for: aggregates or window functions.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `Binder::Binder` | [binder.h:78–79](../../../../../src/planner/binder.h#L78) | Private: use `Bind`. Stores the three pointers and flags. |
| `Binder::ContainsAggregate` | [binder.h:265–267](../../../../../src/planner/binder.h#L265) | `Contains` for aggregates. |
| `Binder::Make` | [binder.h:320–325](../../../../../src/planner/binder.h#L320) | Creates a node in the statement's arena and sets its kind and type. |

## Tests

`tests/unit/planner/binder_test.cpp` (35 tests). Through SQL, `executor_test.cpp`, `sql_correctness_test.cpp`, `constraints_test.cpp` and `window_test.cpp`.
