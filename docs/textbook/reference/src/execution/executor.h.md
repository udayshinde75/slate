# `src/execution/executor.h`

**Why it exists.** Declares how a plan is run: the interface every operator has, the row they pass to each other, what they need from outside, and the result. **Used by** `Connection`, the window executor, the aggregate state. **Depends on** the binder, the transaction manager, the evaluator. The operators themselves are private to [`executor.cpp`](executor.cpp.md).

The model is Volcano: each operator is an iterator that pulls rows from the one below ([chapter 10](../../../10_query_execution.md)).

## Types

### `Row`

<!--facts-->**Where** [executor.h:50–73](../../../../../src/execution/executor.h#L50)<!--/facts-->

**Purpose.** One row on its way through the operators, together with the memory of its strings.

| Member | Purpose |
|---|---|
| `values` | The columns. A string value is a pointer and a length, not the characters |
| `owned_strings` | Characters copied from a page or another row |
| `computed_strings` | Characters produced by an expression in this row |

**Invariant.** Every string in `values` points into one of the two deques, into the SQL text, or into something that outlives the row, never into a page.

**Why such odd containers.** A `Value` borrows its characters, so their address must not change while the row is moved about. A `std::vector<std::string>` breaks that twice: it moves its elements when it grows, and a short `std::string` keeps its characters *inside* the object, so that moving the object moves them. `std::deque::push_back` never moves existing elements, and moving a whole deque hands over its blocks. For `owned_strings` a `unique_ptr` is added on top; with a deque that is not needed, as `computed_strings` shows. The cost is one or two allocations per string and row.

**Copy and move.** Copying is deleted: the copied values would still point at the original's strings. Moving is defaulted and safe. Note that moving a deque is `noexcept` in libc++ and libstdc++ but not guaranteed by the standard; if it were not, a growing `std::vector<Row>` could not even fall back to copying.

**History, verified.** `docs/history/BUG-multirow-varchar.md` describes the error that led to this design: all rows showed pieces of the last string.

**Alternatives.** One buffer per row with offsets instead of pointers: relocatable, one allocation, no traps. Or batches of rows with a shared arena.

### `ExecutionContext`

<!--facts-->**Where** [executor.h:76–98](../../../../../src/execution/executor.h#L76)<!--/facts-->

**Purpose.** What operators need that is not in the plan. All pointers are borrowed; `Connection` fills it for each statement.

| Member | Purpose |
|---|---|
| `catalog`, `pool`, `transactions`, `txn` | The engine's parts. `txn` is null when a test runs without a transaction |
| `parameters` | The values for `?` |
| `pool_log` | The log, for indexes, which write their own records |
| `ddl` | Where storage created and dropped is noted, to be freed at commit or rollback. Null in tests: a dropped table's pages are then freed at once |
| `checks` | The bound `CHECK`s per table |
| `subqueries` | Runs subqueries on demand |
| `outer_values` | In a subquery, what it reads from outside |

Every operator keeps a *copy*. That is what lets a subquery run with other `outer_values`.

### `Executor`

<!--facts-->**Where** [executor.h:100–118](../../../../../src/execution/executor.h#L100)<!--/facts-->

**Purpose.** The interface of an operator.

**Life cycle.** Construct; `Init()` once; `Next()` until it returns no row; destroy. After an error the operator must not be used again. The comment says that a plan can be executed many times after one construction; no operator resets itself in `Init`, so in fact each execution builds a new tree.

**Ownership.** An operator owns its children. **Pattern:** iterator, composed as a decorator tree. **Threads:** one.

**Alternatives.** *Vectorised*: `Next` returns some thousand rows, which spreads the virtual call and suits the cache (DuckDB). *Compiled*: the plan becomes machine code (HyPer). *Push-based*: the scan drives. The row model is the simplest; its cost is a virtual call per row and operator, and in Slate the string copies weigh more.

### `JoinAlgorithm`

<!--facts-->**Where** [executor.h:127](../../../../../src/execution/executor.h#L127)<!--/facts-->

None, nested loop, hash. Recorded in the result only so that a test can prove that the hash join was used, since both give the same rows.

### `QueryResult`

<!--facts-->**Where** [executor.h:129–137](../../../../../src/execution/executor.h#L129)<!--/facts-->

**Purpose.** The complete answer: column names, all rows, rows affected, whether there is a result set, the join used. Every row is in memory before the caller sees the first. Movable only.

## Functions

| Function | Defined | What it does |
|---|---|---|
| `Row::Row` | [executor.h:51](../../../../../src/execution/executor.h#L51), [executor.h:52](../../../../../src/execution/executor.h#L52), [executor.h:58](../../../../../src/execution/executor.h#L58) | Default and move constructors; copying is deleted. |
| `Row::operator=` | [executor.h:53](../../../../../src/execution/executor.h#L53), [executor.h:59](../../../../../src/execution/executor.h#L59) | Move assignment; copying is deleted. |
| `Row::Own` | [executor.h:69–72](../../../../../src/execution/executor.h#L69) | Copies characters into the row and returns a `VARCHAR` that points to them. A `TEXT` or `BLOB` becomes a `VARCHAR` here; the types behave alike afterwards, except that `LENGTH` counts characters instead of bytes for what was a blob. |
| `Executor::~Executor` | [executor.h:102](../../../../../src/execution/executor.h#L102) | Virtual, for deletion through the base. |
| `Executor::Init` | [executor.h:106](../../../../../src/execution/executor.h#L106) | Pure virtual. Prepares; a blocking operator reads all its input here. |
| `Executor::Next` | [executor.h:109](../../../../../src/execution/executor.h#L109) | Pure virtual. The next row, an empty optional at the end, or an error. |
| `Executor::TakeBack` | [executor.h:114](../../../../../src/execution/executor.h#L114) | Takes back a used row for its memory. Does nothing by default; the scan reuses the vector of values. |
| `Executor::output_names` | [executor.h:117](../../../../../src/execution/executor.h#L117) | Pure virtual. Column names. |

## Tests

`tests/unit/execution/executor_test.cpp`.
