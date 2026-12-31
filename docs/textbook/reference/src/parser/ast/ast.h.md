# `src/parser/ast/ast.h`

**Why it exists.** The form of a statement after parsing: a tree. **Used by** the parser, which builds it, and the binder, which reads it.

**The tree is pure syntax.** `SELECT no FROM nothing` is a perfectly good tree. Whether the names exist is asked by the binder. So the parser needs no database and can be tested with any text.

**All nodes lie in an arena** and are never destroyed individually. So no node may own anything: lists are `std::span`, texts are `std::string_view`. `Arena::Make` checks at compile time that a node has no destructor.

**No virtual functions.** `Node` has a field `type`; whoever reads it switches on it and uses `static_cast`. **Alternatives:** a class hierarchy with *visitors* (each operation a class, much writing), or `std::variant` (checked by the compiler, all nodes as large as the largest). The drawback of the enumeration: the compiler does not check the cast, and a forgotten case falls into `default`. That is what happened in the printer (**R-35**).

### `Node`, `SourceLocation`, `NodeType`

<!--facts-->**Where** [ast.h:46–49](../../../../../../src/parser/ast/ast.h#L46)<!--/facts-->

<!--facts-->**Where** [ast.h:41–44](../../../../../../src/parser/ast/ast.h#L41)<!--/facts-->

<!--facts-->**Where** [ast.h:28–39](../../../../../../src/parser/ast/ast.h#L28)<!--/facts-->

The base: kind, line and column.

### Expressions

| Type | Example | Remark |
|---|---|---|
| `Expr` | | Base without fields of its own |
| `LiteralExpr` | `42`, `'x'`, `NULL` | |
| `ColumnRefExpr` | `t.id` | `ordinal` is set by the binder for `ORDER BY 2`: the one place where the tree is changed later |
| `StarExpr` | `*`, `t.*` | |
| `ParameterExpr` | `?` | Numbered from 1 |
| `BinaryOpExpr` | `a + b` | `BinaryOp` lists the operators |
| `UnaryOpExpr` | `-a`, `NOT a` | `UnaryOp` |
| `IsNullExpr` | `a IS NOT NULL` | |
| `BetweenExpr` | `a BETWEEN 1 AND 5` | |
| `InListExpr` | `a IN (1, 2)` | |
| `CaseExpr` | `CASE … END` | With `CaseExpr::Branch` |
| `FunctionCallExpr` | `SUM(DISTINCT x) OVER (…)` | Whether it is an aggregate is unknown here |
| `SubqueryExpr` | `(SELECT …)` | One value |
| `ExistsExpr` | `EXISTS (…)` | |
| `InSubqueryExpr` | `a IN (SELECT …)` | |
| `CastExpr` | `CAST(a AS DATE)` | Also for `DATE '2026-01-01'` |

`WindowSpec`, `WindowFrame` and `WindowFrame::Bound` describe `OVER (…)`. `OrderByItem` is one sort key; its `nulls_first` is set and never read.

### FROM

`TableRef` is the base; `BaseTableRef` a table, `SubqueryRef` a query with a name, `JoinRef` two of them joined, by `JoinType`.

### Statements

| Type | |
|---|---|
| `SelectStmt` | A query, or two combined by `SetOp`. With `SelectItem` and `CommonTable` (`WITH`) |
| `InsertStmt`, `UpdateStmt`, `DeleteStmt` | `UpdateStmt::Assignment` is one `SET a = …` |
| `CreateTableStmt` | With `ColumnDef`, `ConstraintDef` and `CreateTableStmt::UniqueKey` |
| `CreateViewStmt` | Also keeps the text, which is what is stored |
| `CreateIndexStmt`, `DropTableStmt`, `DropIndexStmt`, `DropViewStmt` | |
| `AlterTableStmt` | One of six actions, `AlterAction` |
| `TransactionStmt` | `TransactionAction` |
| `ExplainStmt` | Another statement and whether to run it |

`Statement` is the base.

No functions are defined here; the names of operators are in `parser.cpp` and `parse_expression.cpp`.
