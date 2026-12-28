# FIXED: multi-row INSERT corrupted the first VARCHAR column

**Status: FIXED, cause proven by mutation. 449 tests pass, including three regression tests that
fail without the fix.**

## The symptom

```sql
CREATE TABLE t (id INTEGER, name VARCHAR(32), dept VARCHAR(16));
INSERT INTO t VALUES (1,'alice','eng'), (2,'bob','eng'), (3,'carol','sales');
SELECT * FROM t;
```

```
| 1  | \0arol | eng   |     <- should be 'alice'
| 2  | \0ar   | eng   |     <- should be 'bob'
```

Every row's `name` showed fragments of the **last** row's value.

## The cause

`Row::owned_strings` was a `std::vector<std::string>`. Each `Value` in the row borrows a
`string_view` into that vector, and **a vector reallocates as it grows** -- invalidating every view
already handed out. Only the final string survived at its recorded address, which is why every row
displayed pieces of the last one.

The fix is one line: a `std::deque`, which never relocates an element once emplaced.

## Two corrections to the previous session's analysis

The bug report written last session ruled out the read path, on the grounds that
`SELECT name, salary` returned correct values from rows that `SELECT *` rendered as garbage. **That
reasoning was wrong, and so was the conclusion.**

The fault was in `SeqScanExecutor::Next` -- the read path. The narrower query happened to project
one string per row, so only one view existed at a time and no reallocation could occur. The
difference between the two queries was the *number of live borrowed views*, not the code path.

It also blamed `Tuple::Build` and the heap write, and predicted a corrupt offset array. The bytes on
disk were fine throughout.

## Proven, not guessed

Three mutations, each rebuilt and run:

| storage | multi-row tests | CLI output |
|---|---|---|
| `vector<string>` (original) | **3 failed** | `\0arol`, `\0ar` |
| `deque<string>` | 3 passed | correct |
| `deque<unique_ptr<string>>` (shipped) | 3 passed | correct |

So the cure is **`deque` rather than `vector`**; the `unique_ptr` indirection is belt-and-braces
against a future move, not the fix. Recording which change actually mattered is the difference
between a fix and a coincidence.

## Row is now move-only

Making the storage a `deque<unique_ptr<...>>` made `Row` non-copyable, and the compiler immediately
found a `std::vector<std::pair<RID, Row>>` in `CollectTargets` that had been copying rows. That copy
would duplicate the storage while the copied Values still pointed at the original's -- the same bug
in a second place.

`Row` now deletes its copy operations explicitly. **A compile error is better than a comment.**

## Why 449 tests missed it, and what the CLI found in one query

Every prior test inserted strings **one row per statement**, so at most one borrowed view was ever
live. The corruption needs several -- a multi-row `VALUES`, or a `SELECT *` over two varchar columns.

The tests were written by the same mind as the code and shared its blind spot. A person typing at a
prompt writes multi-row inserts on reflex, and the shell surfaced the bug in its first realistic
statement. **That is the argument for building the interactive tool before declaring a phase
finished**, and it is worth more than the tool itself.

The three regression tests now cover two varchars, three varchars, and varchars interleaved with
fixed columns.

## The recurring hazard

This is the fourth appearance of the same shape in this project:

1. the parser's `ParseResult` holding SQL as a `std::string` member -- **moved**, relocating under SSO
2. the scan's strings pointing into a buffer pool page whose pin had been released
3. `BuildInsertTuple`'s `vector<string>` -- **reallocated** (found while chasing this one)
4. `Row::owned_strings` -- **reallocated**

Always a borrowed view outliving what it borrows from, and never caught by ASan, because in every
case the memory was still live and merely in the wrong place. `Value::Varchar(std::string&&) =
delete` catches the temporary case at compile time; the container cases need stable storage chosen
deliberately.

**Rule: anywhere a `Value` borrows, the owner must be address-stable for as long as the `Value`
lives.** In practice that means `deque`, not `vector`, and a member held by pointer rather than by
value.
