# 03 — Query Engine: Parser, Binder, Optimizer, Executor

The pipeline, and the type at each boundary:

```
  SQL text
     │  Lexer                 → std::vector<Token>
     │  Parser (rec. descent) → AST         (SelectStatement, ...)      pure syntax, no catalog
     │  Binder                → LogicalPlan (names resolved, types checked)
     │  Optimizer             → PhysicalPlan(access paths + join algorithms chosen)
     │  ExecutorFactory       → Executor tree
     │  Execution             → ResultSet
```

Each arrow is a total function with no side effects on the layer above it, which is what makes each stage
independently testable: parser tests are string→AST, binder tests are AST+catalog→plan, optimizer tests are
plan→plan.

---

## 1. Lexer

Hand-written, table-driven, single pass. No regex, no generator.

```cpp
enum class TokenType : uint16_t {
  kEof, kIdentifier, kNumericLiteral, kStringLiteral, kParameter /* ? or $1 */,
  // keywords (one enum value each, contiguous range for fast IsKeyword())
  kSelect, kFrom, kWhere, kInsert, kInto, kValues, kUpdate, kSet, kDelete,
  kCreate, kDrop, kTable, kIndex, kView, kOrder, kBy, kAsc, kDesc, kLimit, kOffset,
  kGroup, kHaving, kJoin, kInner, kLeft, kRight, kOuter, kOn, kAs, kDistinct,
  kAnd, kOr, kNot, kNull, kIs, kIn, kBetween, kLike, kExists, kCase, kWhen, kThen, kElse, kEnd,
  kBegin, kCommit, kRollback, kPrimary, kForeign, kKey, kUnique, kCheck, kDefault, kReferences,
  kInt, kBigint, kFloat, kDouble, kBoolean, kVarchar, kText, kDate, kTimestamp, kBlob,
  // punctuation & operators
  kLParen, kRParen, kComma, kSemicolon, kDot, kStar, kPlus, kMinus, kSlash, kPercent,
  kEq, kNe, kLt, kLe, kGt, kGe, kConcat,
};

struct Token {
  TokenType type;
  std::string_view text;     // ← view into the ORIGINAL sql string, zero copies
  uint32_t line, column;     // for error messages with carets
};
```

**`std::string_view` into the caller's SQL buffer** is the design decision here: the lexer allocates nothing.
It requires that the SQL string outlives the AST, which is naturally true for one statement's compilation and
which you enforce by having `Parser` take the SQL by `string_view` and the arena own a copy if the plan is
cached.

**Keyword recognition:** lex an identifier, then look it up in a `static constexpr` sorted array via binary
search, or a compile-time perfect hash (`frozen`-style `constexpr` map). SQL keywords are case-insensitive;
identifiers are case-insensitive-but-preserving unless double-quoted. Normalise with a lowercase compare that
doesn't allocate.

**Things the lexer must get right, because they are the source of most parser bugs:**
- String literals with doubled single quotes: `'it''s'`.
- Quoted identifiers `"select"` are identifiers, not keywords.
- Comments: `--` to end of line, `/* */` (decide whether nested; say no, and document it).
- Numeric literals: integer vs float disambiguation, `1.`, `.5`, `1e10`, and rejecting `1.2.3`.
- Multi-character operators: `<=`, `>=`, `<>`, `!=`, `||`. Maximal munch.
- Never crash on arbitrary bytes. **This is the first fuzz target** — see 05.

**Error quality is a differentiator.** Every token carries line/column, so errors look like:

```
Error: syntax error at or near "form"
  SELECT * form users WHERE id = 1
           ^^^^
  hint: did you mean "FROM"?
```

That's a Levenshtein check against the keyword table. Twenty lines of code, and it's the first thing anyone
notices when they try your CLI.

---

## 2. Parser

**Recursive descent for statements, Pratt (precedence climbing) for expressions.** This combination is what
essentially every production database uses when it isn't using a legacy yacc grammar, and it's strictly better
here than Bison/ANTLR because:
- Error messages and recovery are under your control (generated parsers produce famously bad ones).
- SQL is not LALR-friendly in its ugly corners; you'll fight the generator.
- No build-step dependency, no generated code in the repo.
- It's the thing you can actually explain on a whiteboard.

### 2.1 Expression parsing (Pratt)

```cpp
// Binding powers. Higher binds tighter.
constexpr int kBpOr = 10, kBpAnd = 20, kBpNot = 30, kBpCompare = 40,
              kBpAdd = 50, kBpMul = 60, kBpUnary = 70, kBpPostfix = 80;

std::unique_ptr<Expr> Parser::ParseExpr(int min_bp) {
  auto lhs = ParsePrefix();                  // literal, column ref, (expr), NOT x, -x, CASE, EXISTS(...)
  for (;;) {
    auto [lbp, rbp] = InfixBindingPower(Peek().type);
    if (lbp < min_bp) break;
    Token op = Advance();
    if (op.type == TokenType::kBetween) { /* special: expr BETWEEN a AND b */ }
    auto rhs = ParseExpr(rbp);              // rbp = lbp+1 for left-assoc, lbp for right-assoc
    lhs = Arena().Make<BinaryExpr>(op, std::move(lhs), std::move(rhs));
  }
  return lhs;
}
```

Pratt handles SQL's operator zoo — `IS NULL` (postfix), `BETWEEN a AND b` (ternary, and note the trap: the
`AND` inside `BETWEEN` must not be parsed as boolean AND), `IN (list)` vs `IN (subquery)`, `LIKE ... ESCAPE`,
unary minus vs binary minus — with one function and a table, where recursive descent would need a cascade of
`ParseOrExpr → ParseAndExpr → ParseComparison → ParseAdditive → ...`.

### 2.2 AST and arena allocation

```mermaid
classDiagram
    class Node { +NodeType type +SourceLocation loc }
    class Statement
    class Expr { +Accept(visitor) }

    Node <|-- Statement
    Node <|-- Expr

    Statement <|-- SelectStatement
    Statement <|-- InsertStatement
    Statement <|-- UpdateStatement
    Statement <|-- DeleteStatement
    Statement <|-- CreateTableStatement
    Statement <|-- DropTableStatement
    Statement <|-- CreateIndexStatement
    Statement <|-- TransactionStatement
    Statement <|-- ExplainStatement

    Expr <|-- LiteralExpr
    Expr <|-- ColumnRefExpr
    Expr <|-- BinaryExpr
    Expr <|-- UnaryExpr
    Expr <|-- FunctionCallExpr
    Expr <|-- AggregateExpr
    Expr <|-- CaseExpr
    Expr <|-- SubqueryExpr
    Expr <|-- StarExpr
    Expr <|-- ParameterExpr

    class SelectStatement {
        +selectList : SelectItem list
        +distinct : bool
        +from : TableRef
        +where : Expr
        +groupBy : Expr list
        +having : Expr
        +orderBy : OrderByItem list
        +limit : Expr
    }
    class TableRef
    TableRef <|-- BaseTableRef
    TableRef <|-- JoinRef
    TableRef <|-- SubqueryRef
    SelectStatement o-- TableRef
```

**Allocate all AST nodes from a bump arena owned by the parse result.** Not `shared_ptr`, not even
`unique_ptr` per node.

```cpp
class Arena {
  std::vector<std::unique_ptr<std::byte[]>> blocks_;
  std::byte* cur_ = nullptr; size_t remaining_ = 0;
 public:
  template <typename T, typename... A> T* Make(A&&... a) {
    static_assert(std::is_trivially_destructible_v<T>);   // or keep a destructor list
    void* p = Allocate(sizeof(T), alignof(T));
    return new (p) T(std::forward<A>(a)...);
  }
};
struct ParseResult { Arena arena; Statement* root; std::string sql_copy; };
```

Why: ASTs are allocate-many, free-all-at-once — the textbook arena case. It's ~3–5× faster to build, it makes
node pointers plain `T*` (no refcount traffic, trivially copyable, easy to reason about), and freeing the whole
tree is one deallocation. Constrain node types to be trivially destructible (use arena-allocated spans instead
of `std::vector` members) or maintain a destructor list. Apply the same arena to the logical and physical
plans.

**Traversal via the visitor pattern**, with a `MutableVisitor` for rewrite rules and a `ConstVisitor` for
analysis and printing. `ast_printer.cpp` producing an S-expression dump is essential debugging infrastructure
and doubles as the mechanism for parser golden tests.

### 2.3 Grammar (the target subset, EBNF)

```
statement       ::= select | insert | update | delete | create_table | drop_table
                  | create_index | begin | commit | rollback | explain

select          ::= "SELECT" [ "DISTINCT" ] select_list
                    [ "FROM" table_ref ]
                    [ "WHERE" expr ]
                    [ "GROUP" "BY" expr_list [ "HAVING" expr ] ]
                    [ "ORDER" "BY" order_item ("," order_item)* ]
                    [ "LIMIT" expr [ "OFFSET" expr ] ]

table_ref       ::= base_ref | join_ref | "(" select ")" [ "AS" ] alias
base_ref        ::= identifier [ [ "AS" ] alias ]
join_ref        ::= table_ref join_type "JOIN" table_ref "ON" expr
                  | table_ref "," table_ref                        -- implicit cross join
join_type       ::= [ "INNER" ] | "LEFT" [ "OUTER" ] | "RIGHT" [ "OUTER" ] | "FULL" [ "OUTER" ]

expr            ::= (Pratt, see 2.1)
column_ref      ::= [ table_name "." ] column_name | "*"  | table_name ".*"
```

Grow this file as you implement, and **keep it in `docs/internals/grammar.ebnf` as the source of truth**. It
is also the seed for grammar-aware fuzzing.

---

## 3. Binder / semantic analyzer

The parser knows nothing about your database. The binder is where SQL meets the catalog. Its output is a
**logical plan** with every name resolved to an index and every expression typed.

Responsibilities, in order:

1. **Scope construction.** Build a `BindContext` stack: each `FROM` item contributes a named scope
   (table name or alias → column list). Subqueries push a child scope that can see the parent (for correlated
   references) but not siblings.
2. **Name resolution.** `ColumnRefExpr("u", "name")` → `BoundColumnRef{table_idx: 0, col_idx: 2, type: VARCHAR}`.
   Ambiguity (`name` present in two tables) is an error naming both candidates. Unqualified `*` expands
   in `FROM` order.
3. **Type checking and implicit casts.** Build a promotion lattice (`INT → BIGINT → FLOAT → DOUBLE`); insert
   explicit `CastExpr` nodes rather than casting at runtime, so the executor never has to think about types.
4. **Aggregate/grouping validation.** Every non-aggregated select-list expression must appear in `GROUP BY`.
   Aggregates may not nest. `HAVING` may reference aggregates; `WHERE` may not. Extract aggregate expressions
   into a list and rewrite the select list to reference their output positions.
5. **Constant folding.** `WHERE 1 = 1` → `TRUE`; `WHERE 2 > 3` → `FALSE`. Cheap here, and it lets the
   optimizer see through generated SQL.
6. **DDL validation.** Duplicate column names, unknown types, PK column doesn't exist, FK references a
   non-existent/non-unique column.
7. **Star expansion, alias resolution, ORDER BY ordinal resolution** (`ORDER BY 2`).

Keep `BoundExpression` a *different type* from the AST `Expr`. It's tempting to annotate the AST in place;
don't. A distinct bound tree means the optimizer can't accidentally see unresolved nodes, and the type system
enforces that binding actually happened.

**Logical operators produced:**

```
LogicalGet(table, columns)          LogicalFilter(predicate)
LogicalProjection(exprs)            LogicalJoin(type, condition)
LogicalAggregate(groups, aggs)      LogicalSort(order_by)
LogicalLimit(n, offset)             LogicalDistinct()
LogicalInsert/Update/Delete(table)  LogicalValues(rows)
LogicalCreateTable/DropTable/CreateIndex
```

A `SELECT` binds bottom-up into: `Get → Filter(WHERE) → Aggregate → Filter(HAVING) → Projection → Distinct →
Sort → Limit`. That fixed order *is* SQL's logical evaluation order, and writing it down explicitly resolves
90% of "why doesn't my HAVING work" confusion.

---

## 4. Optimizer

### 4.1 Architecture: two stages

**Stage 1 — rule-based rewriting** on the logical plan. A `RuleEngine` applies rules to fixpoint (with an
iteration cap to guarantee termination):

| Rule | Effect | Why it matters |
|---|---|---|
| **Predicate pushdown** | move filters below joins/projections, toward scans | *the* single highest-value optimization; turns O(n·m) into O(n) by filtering before joining |
| **Projection pushdown** | discard unneeded columns as early as possible | less memory per tuple, smaller hash tables, more tuples per page in spills |
| **Constant folding** | evaluate constant subexpressions | enables other rules |
| **Predicate simplification** | `NOT (a > b)` → `a <= b`; `x AND TRUE` → `x`; contradiction detection | canonical form for index matching |
| **Join condition extraction** | pull equality predicates out of `WHERE` for a cross join → real join condition | turns accidental cross joins into hash joins |
| **Limit pushdown** | push `LIMIT` into sort → Top-N | O(n log k) instead of O(n log n), and bounded memory |
| **Subquery decorrelation** | rewrite correlated `IN`/`EXISTS` into semi/anti-joins | turns O(n) executions of an inner query into one join. Hard; Phase 13. |

**Stage 2 — cost-based physical planning.** Choose access paths and join algorithms/order using statistics.

Start with a **bottom-up System-R style dynamic program**, not Cascades:

```
for each single relation R:        best_plan[{R}] = cheapest access path (seq scan vs each usable index)
for size = 2 .. n:
    for each subset S of size `size` that is connected in the join graph:
        for each split S = L ∪ R:
            plan = MakeJoin(best_plan[L], best_plan[R])     // try NL, hash, (merge later)
            if cost(plan) < cost(best_plan[S]): best_plan[S] = plan
return best_plan[all]
```

with two standard refinements: restrict to **left-deep trees** (drastically smaller search space, and it's what
lets pipelined execution work), and track **interesting orders** (a plan that produces sorted output may be
more expensive but avoids a later sort — so keep the best plan *per sort order*, not just the best overall).
Fall back to a greedy heuristic above ~10 relations, where the DP's O(3ⁿ) becomes unaffordable.

Cascades (a memo structure with transformation rules and branch-and-bound) is the more elegant and more
extensible design, and it's what SQL Server, Greenplum, and CockroachDB use. It is also a *lot* more machinery.
**Recommendation: System-R DP in Phase 11, and note Cascades as the explicit evolution path in an ADR.** If
you later want a standout differentiator, converting to a memo-based Cascades optimizer is one of the most
impressive things in this entire project — but only after the DP version works.

### 4.2 Statistics

Collected by `ANALYZE`, stored in `slate_stats`, refreshed on demand and after bulk changes.

Per table: `row_count`, `page_count`.
Per column:
- **`null_frac`** — fraction of NULLs.
- **NDV (distinct values)** via **HyperLogLog** (~1.6% error at 2 KB of state, single pass, mergeable). Exact
  counting requires memory proportional to cardinality; HLL doesn't. Easy to implement, genuinely impressive
  to have in a portfolio project, and mergeable means parallel ANALYZE is trivial later.
- **Most-common values (MCV)** — top ~30 values with their frequencies. This is what makes skewed data work:
  for `WHERE status = 'active'` where 95% of rows are active, a histogram says "1/NDV = 20%" and an MCV list
  says "95%". The difference is index-scan-vs-seq-scan, i.e. a 100× planning error.
- **Equi-depth histogram** — ~100 buckets each holding ~1% of rows, so bucket boundaries cluster where data
  is dense. Better than equi-width for skewed distributions.
- Sample via **reservoir sampling** (~30k rows) rather than full scans on large tables.

### 4.3 Cost model

```
cost = cpu_tuple_cost   × tuples_processed
     + cpu_operator_cost × operator_invocations
     + seq_page_cost    × sequential_pages
     + random_page_cost × random_pages
```

Defaults borrowed from PostgreSQL's well-tuned constants: `seq_page_cost = 1.0`,
`random_page_cost = 4.0` (≈1.1 on SSD/NVMe — **make it configurable and default it low, since you're on an
M2's NVMe**), `cpu_tuple_cost = 0.01`, `cpu_operator_cost = 0.0025`.

Illustrative operator costs:

| Operator | Cost |
|---|---|
| Seq scan | `seq_page_cost × P + cpu_tuple_cost × N` |
| Index scan | `random_page_cost × (height + leaf_pages_touched + matching_rows × clustering_factor)` |
| Nested loop join | `cost(outer) + rows(outer) × cost(inner)` |
| Hash join | `cost(build) + cost(probe) + cpu_op × (rows_build + rows_probe)` (+ spill if build > memory) |
| Sort | in-memory: `cpu_op × N log N`; external: `+ 2 × seq_page_cost × P × ceil(log_B(P))` |

The `clustering_factor` term is the subtle one and worth implementing: an index scan returning 10% of rows
from an index **correlated** with physical order costs far less than one returning 10% from an uncorrelated
index, because the former reads pages sequentially and the latter random-reads each row's page. Measure
correlation during `ANALYZE` (Spearman on sampled RID vs. key order) and fold it in. Without it, the optimizer
will happily pick an index scan that is 50× slower than a seq scan — the most common real-world planner bug.

### 4.4 Cardinality estimation

Selectivity formulas (with the assumptions they rest on named, because naming them is the point):

| Predicate | Selectivity | Assumption |
|---|---|---|
| `col = const` | MCV frequency if present, else `(1 − null_frac) / NDV` | uniformity outside the MCV list |
| `col < const` | from histogram, interpolating within the straddling bucket | |
| `col BETWEEN a AND b` | histogram range | |
| `col IS NULL` | `null_frac` | exact |
| `P1 AND P2` | `s1 × s2` | **independence** — usually wrong, the dominant source of error |
| `P1 OR P2` | `s1 + s2 − s1×s2` | independence |
| `NOT P` | `1 − s` | |
| `A.x = B.x` (join) | `1 / max(NDV_A, NDV_B)` | containment + uniformity |

**Errors compound multiplicatively up the join tree** — this is the well-known result that estimation error
grows exponentially with join depth. Two practical mitigations worth building:

- **Clamp**: never estimate below 1 row; cap join output at `|A| × |B|`.
- **Instrument**: have `EXPLAIN ANALYZE` print *estimated vs. actual* rows per operator. This single feature
  makes the optimizer debuggable instead of mystical, and demoing it — "here's where my estimator is wrong and
  here's why" — is exactly the kind of thing that makes a portfolio project credible.

### 4.5 `EXPLAIN`

```
EXPLAIN SELECT u.name, o.total FROM users u JOIN orders o ON u.id = o.user_id WHERE u.age > 30;

HashJoin (INNER)  (cost=142.30 rows=310 width=48)
  Hash Cond: (o.user_id = u.id)
  ->  SeqScan on orders o  (cost=88.00 rows=5000 width=16)
  ->  Hash  (cost=42.10 rows=310 width=36)
        ->  IndexScan on users u using idx_users_age  (cost=8.30 rows=310 width=36)
              Index Cond: (u.age > 30)
```

`EXPLAIN ANALYZE` adds `(actual time=0.031..2.14 rows=287 loops=1)`. Build the plan-printing infrastructure in
Phase 9 alongside the first plans; it is your primary debugging tool for everything that follows.

---

## 5. Execution engine

### 5.1 Volcano iterator model

```cpp
class Executor {
 public:
  virtual ~Executor() = default;
  virtual void   Init() = 0;
  virtual Status Next(Tuple* out, RID* rid) = 0;   // kOk | kNotFound(=exhausted) | error
  virtual const Schema& OutputSchema() const = 0;
 protected:
  ExecutorContext* ctx_;    // txn, catalog, bufferpool, memory budget
};
```

Every operator pulls from its children. A plan is a tree of these; `Next()` on the root cascades down.

**Why Volcano:** operators compose without knowing each other, memory use is O(tree depth) not O(data), and
pipelining means the first row can come back before the last is read (which is what makes `LIMIT` fast).
It is the model in the textbook, in BusTub, and in PostgreSQL, so it's the model an interviewer expects you
to discuss.

**Its cost, stated honestly:** one virtual call per tuple per operator. At ~5–10 ns of overhead against maybe
1–2 ns of actual work for a simple filter, that's the dominant cost in analytical queries — the well-known
result is roughly an order of magnitude versus vectorized execution.

**The mitigation, designed in from the start:** make the interface batch-shaped even while the implementation
is single-tuple.

```cpp
virtual Status NextBatch(TupleBatch* out) {          // default impl for simple operators
  out->Clear();
  while (out->size() < kBatchSize) {
    Tuple t; RID r;
    Status s = Next(&t, &r);
    if (s.code() == StatusCode::kNotFound) break;
    SLATE_RETURN_IF_ERROR(s);
    out->Append(t, r);
  }
  return Status::Ok();
}
```

Then in Phase 14, override `NextBatch` in the hot operators (scan, filter, projection, hash join probe) with a
vectorized implementation that processes 1024 tuples with a selection vector and no per-tuple virtual calls.
**You get to publish a before/after benchmark**, which is a much better story than having built it vectorized
from the start.

### 5.2 The operator set

```mermaid
classDiagram
    class Executor {
        <<abstract>>
        +Init()
        +Next(tuple, rid)
        +OutputSchema()
    }
    Executor <|-- SeqScanExecutor
    Executor <|-- IndexScanExecutor
    Executor <|-- FilterExecutor
    Executor <|-- ProjectionExecutor
    Executor <|-- NestedLoopJoinExecutor
    Executor <|-- HashJoinExecutor
    Executor <|-- SortExecutor
    Executor <|-- ExternalSortExecutor
    Executor <|-- TopNExecutor
    Executor <|-- HashAggregateExecutor
    Executor <|-- LimitExecutor
    Executor <|-- DistinctExecutor
    Executor <|-- ValuesExecutor
    Executor <|-- InsertExecutor
    Executor <|-- UpdateExecutor
    Executor <|-- DeleteExecutor
    Executor <|-- NestedIndexJoinExecutor
```

**SeqScan** — iterate the table's extents in page order, prefetch ahead, apply pushed-down predicates *before*
materializing the tuple (evaluate against the raw page bytes where possible; this "late materialization" saves
a copy per rejected row and is a real, measurable win on selective scans).

**IndexScan** — descend the B+ tree once, then walk leaf siblings. Two flavours worth distinguishing:
- *Index scan*: fetch each RID's heap tuple (random I/O per row).
- **Index-only scan**: if the index contains every column the query needs, skip the heap entirely. Huge win,
  easy to detect in the optimizer (`index.key_columns ⊇ required_columns`), and a great `EXPLAIN` line to show.

**NestedLoopJoin** — the fallback that always works, including for non-equi joins (`ON a.x < b.y`). Block
nested loop (buffer M outer tuples, scan inner once per block) reduces inner scans by a factor of M and is a
two-line change. **NestedIndexJoin** — when the inner side has an index on the join key, probe it per outer
row; this is the right plan for a small outer and a large indexed inner, and it's the plan OLTP workloads want.

**HashJoin** — build a hash table on the smaller side, probe with the larger. Design notes that matter:
- Build side chosen by the *optimizer* from estimates, but verify at runtime and be able to swap.
- **Spilling (GRACE hash join):** if the build side exceeds the query memory budget, partition both inputs by
  `hash(key) % P` to the temp file, then join partition-by-partition. Without this, a join on data larger than
  RAM either OOMs or is impossible. Implement it in Phase 13; design the memory-budget accounting in Phase 10.
- Hash table layout: open addressing with linear probing over a `vector<Entry>` beats chaining decisively
  (cache locality). Store the hash alongside the key to make comparisons cheap.
- NULL semantics: `NULL = NULL` is false in SQL, so NULL join keys never match. Filter them out of the build
  side entirely (except for anti-joins, where they're the interesting case — a classic bug).

**Sort / ExternalSort** — in-memory `std::sort` with a comparator built from the sort keys, until the input
exceeds the budget; then **external merge sort**: generate sorted runs of budget-size, write them to the temp
file, then k-way merge with a loser tree (a heap variant with half the comparisons). Number of merge passes is
`ceil(log_B(N/B))`; with a 64 MB budget and 8 KB pages you have B ≈ 8000, so essentially every realistic input
sorts in **one merge pass**. Worth stating in your docs — it's the reason external sort is practical.

**TopN** — for `ORDER BY ... LIMIT k`, a bounded max-heap of size k. O(n log k) time, O(k) memory. Never
materialize and sort the whole input for a `LIMIT 10`.

**HashAggregate** — hash table from group key → running aggregate states. `COUNT/SUM/MIN/MAX/AVG` (AVG stored
as sum+count, finalized at the end). Ungrouped aggregation is the single-group case. Spill via partitioning
like hash join. `SortAggregate` is worth adding only when the input is already sorted (from an index) —
then it's O(n) with O(1) memory and it preserves the ordering for a subsequent `ORDER BY`.

**Insert/Update/Delete** — these are the operators that touch transactions. Each must:
1. Acquire the appropriate lock (or perform the MVCC visibility/write-conflict check).
2. Write the WAL record *before* mutating the page.
3. Update **every** index on the table — this is the #1 source of "my index returns stale rows" bugs. Make
   `TableHeap` and index maintenance go through one code path (`TableModifier`) so it can't be forgotten.
4. Enforce constraints (NOT NULL, CHECK, FK) before mutating anything, so a failure doesn't leave a partial
   write.

### 5.3 Expression evaluation

```cpp
class BoundExpression {
 public:
  virtual Value Evaluate(const Tuple& t, const Schema& s) const = 0;               // single input
  virtual Value EvaluateJoin(const Tuple& l, const Schema& ls,
                             const Tuple& r, const Schema& rs) const = 0;          // join predicates
  TypeId return_type() const;
};
```

`Value` is a tagged union — `{TypeId type; union { int64_t i; double d; bool b; }; std::string_view str;}` —
kept ≤ 24 bytes and trivially copyable. **Three-valued logic is mandatory and pervasive**: `NULL AND FALSE` is
`FALSE`, `NULL AND TRUE` is `NULL`, `NULL = NULL` is `NULL`, and `WHERE NULL` does not pass. Implement the
truth tables once, in one place, and test them exhaustively — a 3×3 table for AND/OR and a handful for
comparisons. This is where subtle wrong-answer bugs live, and where differential testing against SQLite
earns its keep.

Optimization path (Phase 14): compile the expression tree into a small **bytecode** with a stack machine, or
into a flat array of specialised function pointers. This eliminates the pointer-chasing tree walk per tuple.
LLVM JIT is the third step and stays optional — the bytecode VM typically captures most of the win at a small
fraction of the complexity and with no LLVM dependency.

### 5.4 Pipelines and memory

Operators divide into **pipeline breakers** (must consume their entire input before producing output: sort,
hash-join build, aggregate) and **pipelined** operators (scan, filter, projection, hash-join probe, limit).
Drawing the pipeline boundaries on your `EXPLAIN` output is a nice touch and it's the conceptual foundation
for later parallelism: each pipeline can be executed by multiple threads over disjoint input ranges
(morsel-driven parallelism, Phase 15).

**Memory budgeting:** give each query a budget (`Options::query_memory_bytes`), and have every memory-consuming
operator register with a `MemoryTracker` that grants reservations. When a request would exceed the budget, the
tracker tells the operator to spill. Without a central tracker, a query with three concurrent hash joins each
"limited" to 64 MB uses 192 MB, and your OOM story is "sometimes." Build the tracker in Phase 10, before the
operators that need it.
