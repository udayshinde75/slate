# `src/planner/logical_plan.h`

**Why it exists.** The binder's output and the executor's input: a tree of operators that says what to compute. Each struct is one operator with its settings and its inputs. **Used by** the binder, the executor, the printer, `Connection`. **Depends on** `bound_expression.h`, the catalog, the syntax tree's enums. Without this layer the executor would have to understand SQL syntax.

"Logical" is only half true. `LogicalIndexScan` names a specific index and `LogicalJoin` carries hash keys, so some physical decisions are already in the tree. Slate has no separate physical plan; the executor chooses only between a hash join and nested loops. For an engine of this size one plan is reasonable. A second level would be needed for an optimiser that compares several complete plans.

## Common to all operators

### `LogicalOpType`

<!--facts-->**Where** [logical_plan.h:23–28](../../../../../src/planner/logical_plan.h#L23)<!--/facts-->

One value per operator below. The executor and the printer `switch` on it.

### `LogicalOp`

<!--facts-->**Where** [logical_plan.h:30–36](../../../../../src/planner/logical_plan.h#L30)<!--/facts-->

**Purpose.** The base: `kind` and `children`.

**Ownership.** `children` are `std::unique_ptr`, so the tree owns itself and is freed from the root. Operators are not in the arena, because they hold vectors and strings that need destructors. The expressions they point to *are* in the arena of the same `BoundStatement`, so a plan must not outlive it.

**Destructor.** Virtual, because children are deleted through a pointer to the base. It is the only virtual function; everything else goes through `kind` and `static_cast`. The destructor recurses, one level per operator; a chain of 50,000 joins overflows the stack (finding R-4).

**Copying** is impossible because of the `unique_ptr`s; moving works but is not used, as only the pointers move.

**Threads.** One at a time.

## Reading operators

| Type | Members | Rows it produces |
|---|---|---|
| `LogicalGet` | `table`, `table_index` | Every row of a table, in the order of the pages |
| `LogicalFilter` | `predicate` | Those for which it is TRUE; also used for `HAVING` |
| `LogicalSort` | `keys` | All, sorted |
| `LogicalSort::SortKey` | `expr`, `descending` | |
| `LogicalLimit` | `limit` (−1: none), `offset` | A slice |
| `LogicalDistinct` | | Without duplicates |
| `LogicalDerived` | `names` | A query used as a table; cuts off columns carried only for its own `ORDER BY` |
| `LogicalSetOp` | `op`, `all`, `names`, `types` | `UNION`, `INTERSECT`, `EXCEPT`; `types` are what both sides are converted to |

### `LogicalJoin`

<!--facts-->**Where** [logical_plan.h:52–70](../../../../../src/planner/logical_plan.h#L52)<!--/facts-->

**Purpose.** Combine two inputs. The output row is the left row followed by the right one.

| Member | Purpose |
|---|---|
| `join_type` | Inner, left, right, full, cross |
| `condition` | The complete `ON` condition; null for a cross join |
| `left_columns`, `right_columns` | Widths, for padding with NULLs |
| `left_keys`, `right_keys` | The two sides of each `left.a = right.b` in the condition, pairwise |

**Invariant.** Both key lists have the same length; `left_keys` read only the left input, `right_keys` only the right. `can_hash()` is true if there is at least one pair. The right keys count their columns from the start of the *joined* row, so the hash join pads the right row on the left before evaluating them.

### `LogicalIndexScan`

<!--facts-->**Where** [logical_plan.h:78–115](../../../../../src/planner/logical_plan.h#L78)<!--/facts-->

**Purpose.** Read a table through an index.

| Member | Purpose |
|---|---|
| `table`, `index` | What to read. Pointers into the catalog; the locks on the statement's tables keep them alive |
| `key_values` | One expression per leading key column with an equality |
| `lower`, `upper`, `lower_inclusive`, `upper_inclusive` | The range on the *next* key column. The comment says "on the first column", which is true only without equalities (R-25) |
| `index_only` | Every needed column is in the index: do not visit the table |
| `projected_key_positions` | For `index_only`: for each table column, its position in the key, or −1 |
| `descending` | Walk backwards |

`key_values` empty and no bounds means "the whole index in order", which `TryOrderedIndexScan` uses for `ORDER BY … LIMIT`.

### `LogicalProjection`

<!--facts-->**Where** [logical_plan.h:122–134](../../../../../src/planner/logical_plan.h#L122)<!--/facts-->

**Purpose.** Compute the select list. `expressions` can be longer than what the user asked for: an `ORDER BY` key that is not selected is appended and cut off at the top. `visible_columns` says how many were asked for; the executor stores it but in fact cuts by the length of `output_names`.

### `LogicalAggregate`

<!--facts-->**Where** [logical_plan.h:141–153](../../../../../src/planner/logical_plan.h#L141)<!--/facts-->

**Purpose.** `GROUP BY` and the aggregates. Output row: the keys, then the results, in the order of `group_keys` and `aggregates`. Everything above addresses that row by position.

### `LogicalAggregate::Aggregate`

<!--facts-->**Where** [logical_plan.h:144–149](../../../../../src/planner/logical_plan.h#L144)<!--/facts-->

One aggregate: `kind`, `argument` (null for `COUNT(*)`), `distinct`, the result `type`. Window functions reuse it.

### `LogicalWindow`

<!--facts-->**Where** [logical_plan.h:171–191](../../../../../src/planner/logical_plan.h#L171)<!--/facts-->

**Purpose.** Append one column per window function to the rows, keeping their order. `windows` are the distinct `PARTITION BY … ORDER BY …` pairs, so that five functions over the same window sort once; `functions` refer to one by number.

### `LogicalWindow::Window`

<!--facts-->**Where** [logical_plan.h:175–178](../../../../../src/planner/logical_plan.h#L175)<!--/facts-->

`partition_by` and `order_by`.

### `LogicalWindow::Function`

<!--facts-->**Where** [logical_plan.h:179–188](../../../../../src/planner/logical_plan.h#L179)<!--/facts-->

`kind`; for aggregates, `aggregate`; `arguments`; `type`; `window` (which one); the `frame` with its two offsets already evaluated.

### `WindowFunction`

<!--facts-->**Where** [logical_plan.h:164–167](../../../../../src/planner/logical_plan.h#L164)<!--/facts-->

`kAggregate` stands for `SUM(x) OVER …` and its like; the other eleven are the ranking and offset functions.

## Writing operators

| Type | Members | Meaning |
|---|---|---|
| `LogicalUpdate` | `table`, `columns`, `values` | New values, pairwise with the columns. The child finds the rows |
| `LogicalDelete` | `table` | The child finds the rows |
| `LogicalDropTable` | `table` | Empty name: `IF EXISTS` found nothing, so there is nothing to do |
| `LogicalDropIndex` | `index` | As above |
| `LogicalDropView` | `view` | As above |
| `LogicalCreateIndex` | `index`, `table`, `columns`, `unique`, `already_exists` | |
| `LogicalCreateView` | `view`, `definition`, `already_exists` | The view's SQL text |
| `LogicalTransaction` | `action` | `BEGIN`, `COMMIT`, `ROLLBACK`; `Connection` handles it, the executor refuses it |

### `LogicalInsert`

<!--facts-->**Where** [logical_plan.h:218–236](../../../../../src/planner/logical_plan.h#L218)<!--/facts-->

**Purpose.** Both forms of `INSERT`. With `VALUES`, `rows` holds one full-width list per row, in table order, defaults filled in. With `SELECT`, `rows` is empty, the query is `children[0]`, `target_columns` says where its columns go, and `defaults` what the others get. `from_select()` tells the two apart.

### `LogicalCreateTable`

<!--facts-->**Where** [logical_plan.h:250–268](../../../../../src/planner/logical_plan.h#L250)<!--/facts-->

| Member | Purpose |
|---|---|
| `table`, `schema` | |
| `keys` | `PRIMARY KEY` and `UNIQUE`; each becomes a unique index |
| `defaults` | Per column an expression or null; the executor evaluates it once and stores the text |
| `checks`, `foreign_keys` | A foreign key to the new table itself has the target `kInvalidTableOid`, as the table has no number yet |
| `already_exists` | `IF NOT EXISTS` and it does |

### `LogicalCreateTable::Key`

<!--facts-->**Where** [logical_plan.h:255–259](../../../../../src/planner/logical_plan.h#L255)<!--/facts-->

The index's name, its columns, and whether it is the primary key.

### `LogicalAlterTable`

<!--facts-->**Where** [logical_plan.h:307–322](../../../../../src/planner/logical_plan.h#L307)<!--/facts-->

**Purpose.** All seven forms of `ALTER TABLE` in one struct. `action` says which members count: `new_name` for a rename, `default_value` for a new column, `dropped` for a removed one. `schema`, `checks` and `foreign_keys` describe the table *afterwards*. `new_checks` and the foreign keys from `old_foreign_keys` on are new and must be tested against the existing rows. Simple for the binder, at the price of members that mean nothing for most actions; a `std::variant` of small structs would be stricter.

### `BoundCheck`

<!--facts-->**Where** [logical_plan.h:302–305](../../../../../src/planner/logical_plan.h#L302)<!--/facts-->

A `CHECK` ready to run: its name and its condition over the table's columns.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `LogicalOp::LogicalOp` | [logical_plan.h:34](../../../../../src/planner/logical_plan.h#L34) | Stores the kind. |
| `LogicalOp::~LogicalOp` | [logical_plan.h:35](../../../../../src/planner/logical_plan.h#L35) | Virtual; frees the children. |
| `LogicalJoin::can_hash` | [logical_plan.h:69](../../../../../src/planner/logical_plan.h#L69) | Whether there is a pair of keys. |
| `LogicalIndexScan::is_range` | [logical_plan.h:97](../../../../../src/planner/logical_plan.h#L97) | Whether there is a bound. |
| `LogicalInsert::from_select` | [logical_plan.h:235](../../../../../src/planner/logical_plan.h#L235) | Whether there is a child. |

Each operator has a default constructor that does nothing but pass its `LogicalOpType` to the base, so `kind` cannot be wrong:

| Function | Defined | Kind it sets |
|---|---|---|
| `LogicalGet::LogicalGet` | [logical_plan.h:40](../../../../../src/planner/logical_plan.h#L40) | `kGet` |
| `LogicalJoin::LogicalJoin` | [logical_plan.h:53](../../../../../src/planner/logical_plan.h#L53) | `kJoin` |
| `LogicalIndexScan::LogicalIndexScan` | [logical_plan.h:79](../../../../../src/planner/logical_plan.h#L79) | `kIndexScan` |
| `LogicalFilter::LogicalFilter` | [logical_plan.h:118](../../../../../src/planner/logical_plan.h#L118) | `kFilter` |
| `LogicalProjection::LogicalProjection` | [logical_plan.h:123](../../../../../src/planner/logical_plan.h#L123) | `kProjection` |
| `LogicalAggregate::LogicalAggregate` | [logical_plan.h:142](../../../../../src/planner/logical_plan.h#L142) | `kAggregate` |
| `LogicalSort::LogicalSort` | [logical_plan.h:156](../../../../../src/planner/logical_plan.h#L156) | `kSort` |
| `LogicalWindow::LogicalWindow` | [logical_plan.h:172](../../../../../src/planner/logical_plan.h#L172) | `kWindow` |
| `LogicalLimit::LogicalLimit` | [logical_plan.h:194](../../../../../src/planner/logical_plan.h#L194) | `kLimit` |
| `LogicalDistinct::LogicalDistinct` | [logical_plan.h:200](../../../../../src/planner/logical_plan.h#L200) | `kDistinct` |
| `LogicalDerived::LogicalDerived` | [logical_plan.h:206](../../../../../src/planner/logical_plan.h#L206) | `kDerived` |
| `LogicalSetOp::LogicalSetOp` | [logical_plan.h:211](../../../../../src/planner/logical_plan.h#L211) | `kSetOp` |
| `LogicalInsert::LogicalInsert` | [logical_plan.h:219](../../../../../src/planner/logical_plan.h#L219) | `kInsert` |
| `LogicalUpdate::LogicalUpdate` | [logical_plan.h:239](../../../../../src/planner/logical_plan.h#L239) | `kUpdate` |
| `LogicalDelete::LogicalDelete` | [logical_plan.h:246](../../../../../src/planner/logical_plan.h#L246) | `kDelete` |
| `LogicalCreateTable::LogicalCreateTable` | [logical_plan.h:251](../../../../../src/planner/logical_plan.h#L251) | `kCreateTable` |
| `LogicalDropTable::LogicalDropTable` | [logical_plan.h:271](../../../../../src/planner/logical_plan.h#L271) | `kDropTable` |
| `LogicalCreateIndex::LogicalCreateIndex` | [logical_plan.h:276](../../../../../src/planner/logical_plan.h#L276) | `kCreateIndex` |
| `LogicalDropIndex::LogicalDropIndex` | [logical_plan.h:285](../../../../../src/planner/logical_plan.h#L285) | `kDropIndex` |
| `LogicalCreateView::LogicalCreateView` | [logical_plan.h:290](../../../../../src/planner/logical_plan.h#L290) | `kCreateView` |
| `LogicalDropView::LogicalDropView` | [logical_plan.h:297](../../../../../src/planner/logical_plan.h#L297) | `kDropView` |
| `LogicalAlterTable::LogicalAlterTable` | [logical_plan.h:308](../../../../../src/planner/logical_plan.h#L308) | `kAlterTable` |
| `LogicalTransaction::LogicalTransaction` | [logical_plan.h:325](../../../../../src/planner/logical_plan.h#L325) | `kTransaction` |

## Tests

`tests/unit/planner/binder_test.cpp` checks the shape of plans through their printed form.
