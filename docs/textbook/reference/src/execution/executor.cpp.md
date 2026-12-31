# `src/execution/executor.cpp`

**Why it exists.** Runs plans: ten reading operators, the writing of rows with their indexes and constraints, the changes to table definitions, and subqueries. **Declared in** [`executor.h`](executor.h.md). **Used by** `Connection`. **Depends on** nearly everything below it: heap, B+ tree, catalog, evaluator, binder.

2,469 lines, all in one file, with every class in an anonymous namespace. The advantage: nothing leaks, and only three functions are visible from outside. The disadvantage: three subjects share one file, and each change recompiles all of it. Splitting it into read operators, writes and definitions would cost only a small internal header.

**Conventions for all operators.** Built by `BuildRead`; each owns its children; `Init` once, then `Next`; not reusable; one thread; errors as `Status`. `output_names` is not discussed separately. A *streaming* operator holds one row at a time; a *blocking* one reads everything first.

| Operator | Kind | Memory | Time |
|---|---|---|---|
| Scan | streaming | one page, one row | O(rows) |
| Index scan | collects row ids, then streams | O(matches) | O(height + matches) |
| Filter, projection, limit, derived | streaming | O(1) | O(rows) |
| Sort | blocking | all rows | O(n log n) |
| Nested-loop join | right side blocking | right side | O(n·m) |
| Hash join | right side blocking | right side | O((n + m) log b), since the table is a `std::map` |
| Aggregate | blocking | one entry per group | O(n log g) |
| Distinct | streaming | all different rows | O(n log d) |
| Set operation | `UNION` streaming, others block on the right | different rows | O(n) |

Nothing can move to disk: a sort or join larger than memory ends the process. That is a limit for big data, and [chapter 20](../../../20_weaknesses_and_future_improvements.md) lists it.

## Reading operators

### `SeqScanExecutor`

<!--facts-->**Where** [executor.cpp:21–92](../../../../../src/execution/executor.cpp#L21)<!--/facts-->

**Purpose.** All rows of a table. Used by queries, and directly for `UPDATE`, `DELETE`, index builds and foreign keys.

| Member | Purpose |
|---|---|
| `table_`, `context_` | |
| `iterator_` | Holds a private copy of the current page |
| `spare_values_` | A finished row's vector, for use again |
| `current_rid_`, `last_rid_` | Never set to anything useful, never read (R-26); `NextWithRid` returns the row id instead |
| `names_` | |

### `SeqScanExecutor::Next`

<!--facts-->**Where** [executor.cpp:36–57](../../../../../src/execution/executor.cpp#L36) · **Called by** `CheckExistingRows`, `CopyTable`, `RowWriter::Doubt` · **Calls** `IsVariableLength`, `Row::Own`, `Schema::column_count`, `TableHeap::End`, `TableIterator::operator++`, `TableIterator::operator==`, `TableIterator::rid`, `TableIterator::status`, `TableIterator::tuple` and 4 more · **Runs in the tests** 1,558,775<!--/facts-->

1. Look at the iterator's *status first*. A failed iterator equals `End()`, so without that a read error would look like the end of the table and the query would return part of it as if it were everything.
2. At the end: no row.
3. Decode every column; copy each string into the row, as the next step overwrites the page copy.
4. Advance.

All columns are decoded, even if the query needs one of fifty. Passing the list of needed columns down would be a simple and effective improvement.

### `SeqScanExecutor::NextWithRid`

<!--facts-->**Where** [executor.cpp:66–80](../../../../../src/execution/executor.cpp#L66) · **Called by** `BuildIndex`, `CollectTargets`, `RowWriter::FindReferring` · **Calls** `IsVariableLength`, `Row::Own`, `Schema::column_count`, `TableHeap::End`, `TableIterator::operator++`, `TableIterator::operator==`, `TableIterator::rid`, `TableIterator::status`, `TableIterator::tuple` and 4 more · **Runs in the tests** 201,324<!--/facts-->

The same, together with the row id. The code is repeated instead of shared, and without the reuse of vectors.

### `IndexScanExecutor`

<!--facts-->**Where** [executor.cpp:131–401](../../../../../src/execution/executor.cpp#L131)<!--/facts-->

**Purpose.** Rows by way of an index.

| Member | Purpose |
|---|---|
| `plan_`, `context_`, `key_schema_` | |
| `tree_` | The open tree. It must outlive its iterators |
| `prefix_key_` | The encoded equalities |
| `lower_key_`, `upper_key_` and flags | The encoded bounds, *including* the prefix |
| `strings_` | Strings computed for the bounds |
| `rids_` | All matching row ids |
| `keys_` | The keys themselves, for an index-only scan |
| `position_` | Next entry |

### `IndexScanExecutor::Init`

<!--facts-->**Where** [executor.cpp:140–250](../../../../../src/execution/executor.cpp#L140) · **Called by** `CollectTargets`, `RowWriter::LookUp` · **Calls** `BPlusTree::Begin`, `BPlusTree::End`, `BPlusTree::Lookup`, `BPlusTree::Open`, `BPlusTree::Seek`, `EqualityIndexKey`, `ExpressionEvaluator::Evaluate`, `IndexIterator::key`, `IndexIterator::operator!=` and 13 more · **Runs in the tests** 8,255<!--/facts-->

1. Compute each equality value and convert it *into the column's type*, because the index compares bytes: 5 as a `BIGINT` has other bytes than 5 as an `INTEGER`. If no stored value can equal it (`int_column = 2.5`), the result is empty.
2. Encode the prefix.
3. Encode the bounds. `LowerIndexBound` and `UpperIndexBound` handle values between two storable ones: `x > 2.5` on integers becomes `x ≥ 3`.
4. A complete equality on a unique index, and not index-only: a single `Lookup`.
5. Descending: `CollectDescending`.
6. Otherwise `Seek` to the start and walk forward, stopping past the upper bound or outside the prefix, collecting every entry.

**A consequence.** *All* matches are collected before the first row is returned. `ORDER BY id LIMIT 1` therefore walks the complete index: about 26 ms per query on 600,000 rows (measured), against almost nothing for a plain `LIMIT 1`. The comments in the binder promise "read ten rows". Holding the iterator open and advancing it in `Next` would keep the promise; the tree's iterator already copies a leaf at a time. Finding R-17.

**Why it was perhaps done like this.** Original design rationale not recoverable from the available source. Inferred: `UPDATE` and `DELETE` need the complete list before they change anything, and a finished list needs no thought about latches.

### `IndexScanExecutor::Next`

<!--facts-->**Where** [executor.cpp:255–309](../../../../../src/execution/executor.cpp#L255) · **Called by** `CollectTargets`, `RowWriter::LookUp` · **Calls** `DecodeKey`, `IsVariableLength`, `Row::Own`, `Schema::column_count`, `Status::code`, `TableHeap::GetTuple`, `Tuple::GetValue`, `Value::AsString`, `Value::IsNull` and 1 more · **Runs in the tests** 345,885<!--/facts-->

- **Index-only:** decode the key and put each column where it belongs in the row; a column that is not in the key becomes NULL, which nothing reads.
- **Otherwise:** fetch the row by its id. An entry whose row is missing is skipped, not reported. That keeps queries running, and it also hides a damaged index.

| Function | Defined | What it does |
|---|---|---|
| `IndexScanExecutor::IndexScanExecutor` | [executor.cpp:133–138](../../../../../src/execution/executor.cpp#L133) | Keeps the plan, lists the column names. |
| `IndexScanExecutor::current_rid` | [executor.cpp:253](../../../../../src/execution/executor.cpp#L253) | The id of the row returned last. Not valid for index-only scans. |
| `IndexScanExecutor::output_names` | [executor.cpp:311](../../../../../src/execution/executor.cpp#L311) | Column names. |
| `IndexScanExecutor::Collect` | [executor.cpp:341–347](../../../../../src/execution/executor.cpp#L341) | Adds an entry's row id, and its key if index-only. |
| `IndexScanExecutor::EncodePartial` | [executor.cpp:354–362](../../../../../src/execution/executor.cpp#L354) | Encodes fewer values than the index has columns, with a shortened key schema. |
| `IndexScanExecutor::ComparePrefix` | [executor.cpp:372–374](../../../../../src/execution/executor.cpp#L372) | Compares a stored key with a bound on the bound's length only. Works because each column's encoding ends itself. |
| `IndexScanExecutor::PastPrefix` | [executor.cpp:379–382](../../../../../src/execution/executor.cpp#L379) | The bound followed by four bytes `FF`: greater than every key that starts with it, less than everything after. |

### `IndexScanExecutor::CollectDescending`

<!--facts-->**Where** [executor.cpp:315–339](../../../../../src/execution/executor.cpp#L315) · **Called by** `IndexScanExecutor::Init` · **Calls** `BPlusTree::End`, `BPlusTree::Last`, `BPlusTree::SeekLast`, `IndexIterator::key`, `IndexIterator::operator!=`, `IndexIterator::operator--`, `IndexIterator::status`, `IndexScanExecutor::Collect`, `IndexScanExecutor::ComparePrefix` and 1 more · **Runs in the tests** 3<!--/facts-->

The mirror image: start at the last possible entry with `SeekLast`, walk backwards, stop below the lower bound. It relies on `Last` and `SeekLast`, which return the end when they meet an *empty* leaf; rows are then missing from the answer (finding R-2, [`b_plus_tree.cpp`](../index/b_plus_tree.cpp.md)).

### `FilterExecutor`

<!--facts-->**Where** [executor.cpp:404–453](../../../../../src/execution/executor.cpp#L404)<!--/facts-->

**Purpose.** Passes on rows for which the predicate is true. Serves `WHERE` and `HAVING`. A rejected row is given back to the child.

**A leak in slow motion.** Strings that the predicate computes go into `strings_`, which belongs to the operator and is never emptied. `WHERE s || 'x' = …` over 600,000 rows raised the peak memory from 34 to 78 MB (measured). Clearing it at the start of each `Next` would be enough, as the verdict is used at once. Finding R-18.

### `ProjectionExecutor`

<!--facts-->**Where** [executor.cpp:456–519](../../../../../src/execution/executor.cpp#L456)<!--/facts-->

**Purpose.** Computes the select list. Without a child (`SELECT 1`) it yields one row from an empty input. Each string is copied into the output row, computed ones even twice: once into `computed_strings`, once into `owned_strings`. `visible_columns_` is stored but never used.

### `LimitExecutor`

<!--facts-->**Where** [executor.cpp:522–553](../../../../../src/execution/executor.cpp#L522)<!--/facts-->

**Purpose.** Skips `offset_` rows, passes on `limit_`, and then never calls the child again. That is the whole advantage of the pull model: below a streaming pipeline, nothing more is read. `OFFSET 1000000` still computes a million rows.

### `SortExecutor`

<!--facts-->**Where** [executor.cpp:556–616](../../../../../src/execution/executor.cpp#L556)<!--/facts-->

**Purpose.** `ORDER BY`. Reads everything, sorts, hands out.

### `SortExecutor::Init`

<!--facts-->**Where** [executor.cpp:563–598](../../../../../src/execution/executor.cpp#L563) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `CompareForSort`, `Executor::Init`, `Executor::Next`, `ExpressionEvaluator::Evaluate`, `Status::operator=` · **Runs in the tests** 1,223<!--/facts-->

`std::stable_sort` with a comparison that evaluates the keys of both rows. An error inside a comparison is kept in `failure`, and from then on everything counts as equal, so that the algorithm ends in an orderly way. The keys are evaluated anew for each comparison, O(n log n) times; they are plain positions by construction, so that costs little. `ORDER BY … LIMIT 10` sorts everything; a heap of ten rows would be O(n log 10).

Neither subqueries nor a string arena are passed to the comparison. That is correct only because the binder replaced every key with a column position.

### `NestedLoopJoinExecutor`

<!--facts-->**Where** [executor.cpp:628–755](../../../../../src/execution/executor.cpp#L628)<!--/facts-->

**Purpose.** Any join with any condition.

| Member | Purpose |
|---|---|
| `right_rows_`, `right_matched_` | The right side, kept, with a mark for each row that found a partner |
| `left_row_`, `right_position_`, `left_matched_` | Where we are |
| `unmatched_position_` | For the last phase |

### `NestedLoopJoinExecutor::Next`

<!--facts-->**Where** [executor.cpp:649–691](../../../../../src/execution/executor.cpp#L649) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `Executor::Next`, `ExpressionEvaluator::EvaluatePredicate`, `ExpressionEvaluator::Passes`, `NestedLoopJoinExecutor::Combine`, `NestedLoopJoinExecutor::EmitUnmatchedRight`, `NestedLoopJoinExecutor::PadRight` · **Runs in the tests** 1,022<!--/facts-->

1. No left row: fetch one. None left: the last phase.
2. For each right row from the current position: join the two rows, test the condition; on true, mark both and return.
3. Right side used up: a left row without a partner is returned with NULLs in `LEFT` and `FULL` joins.
4. Last phase: right rows without a partner, for `RIGHT` and `FULL`.

`Combine` copies all strings of both rows *before* the condition is tested. For n·m pairs of which few match, nearly all this work is wasted. Testing on a view of the two rows would avoid it.

### `HashJoinExecutor`

<!--facts-->**Where** [executor.cpp:770–972](../../../../../src/execution/executor.cpp#L770)<!--/facts-->

**Purpose.** Joins with at least one equality between the sides.

| Member | Purpose |
|---|---|
| `build_` | Key → the right rows with that key and whether they matched |
| `unmatched_right_` | Right rows with a NULL key: they match nothing, but `RIGHT` and `FULL` need them |
| `check_condition_` | The condition has more to it than the key pairs |
| `bucket_`, `bucket_position_`, `left_row_`, `left_matched_` | Where we are |
| `bucket_iterator_`, `unmatched_position_`, `null_position_` | For the last phase |

**It is not a hash table.** `build_` is a `std::map`, a red-black tree of strings, so a probe costs O(log m) string comparisons, not O(1). The comment promises O(n + m). `std::unordered_map` would be a small change (with node stability also guaranteed for the pointer `bucket_`), but the output of unmatched rows would then come in another order.

**The build side** is always the right one, whatever its size. With `small JOIN large` the large table is kept in memory; the statistics to choose better exist, but are not used here.

### `HashJoinExecutor::Init`

<!--facts-->**Where** [executor.cpp:780–814](../../../../../src/execution/executor.cpp#L780) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `Executor::Init`, `Executor::Next`, `HashJoinExecutor::MakeKey` · **Runs in the tests** 39<!--/facts-->

Reads the right side. For each row, puts NULLs in front, since the keys count positions in the joined row; computes the key; NULL goes to `unmatched_right_`.

### `HashJoinExecutor::Next`

<!--facts-->**Where** [executor.cpp:816–869](../../../../../src/execution/executor.cpp#L816) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `Executor::Next`, `ExpressionEvaluator::EvaluatePredicate`, `ExpressionEvaluator::Passes`, `HashJoinExecutor::Combine`, `HashJoinExecutor::EmitUnmatchedRight`, `HashJoinExecutor::MakeKey`, `HashJoinExecutor::PadRight` · **Runs in the tests** 1,155<!--/facts-->

1. More candidates in the current bucket: join; test the rest of the condition if there is one; on success mark both, return.
2. A left row without a match in `LEFT` or `FULL`: return it padded.
3. Fetch the next left row, compute its key, find the bucket. A NULL key goes round the loop and reaches step 2.
4. No more left rows: the last phase.

**The subtle part** is `check_condition_`. For `ON a.x = b.x AND a.z > 5`, equal keys alone are no match, and an outer join must still pad such a row. If only the equalities were tested here and the rest in a filter above, `LEFT JOIN` would lose rows.

| Function | Defined | What it does |
|---|---|---|
| `HashJoinExecutor::HashJoinExecutor` | [executor.cpp:772–778](../../../../../src/execution/executor.cpp#L772) | Works out `check_condition_` by comparing the number of `AND` terms with the number of keys. |
| `HashJoinExecutor::output_names` | [executor.cpp:871](../../../../../src/execution/executor.cpp#L871) | Both sides' names. |
| `HashJoinExecutor::CountTerms` | [executor.cpp:875–881](../../../../../src/execution/executor.cpp#L875) | How many terms `AND` joins. |
| `HashJoinExecutor::MakeKey` | [executor.cpp:885–893](../../../../../src/execution/executor.cpp#L885) | The key values as one string of bytes; empty if one is NULL. `AppendHashKey` writes equal numbers of different types alike, so `INTEGER` joins with `DOUBLE`. |
| `HashJoinExecutor::Combine` | [executor.cpp:895–906](../../../../../src/execution/executor.cpp#L895) | One row from two, strings copied. The same code as in the nested loop. |
| `HashJoinExecutor::PadRight` | [executor.cpp:908–917](../../../../../src/execution/executor.cpp#L908) | A left row and NULLs. |
| `HashJoinExecutor::PadLeft` | [executor.cpp:942–951](../../../../../src/execution/executor.cpp#L942) | NULLs and a right row. |
| `HashJoinExecutor::EmitUnmatchedRight` | [executor.cpp:919–940](../../../../../src/execution/executor.cpp#L919) | The last phase: all candidates without a mark, then the rows with NULL keys. |

### `HashJoinExecutor::Candidate`

<!--facts-->**Where** [executor.cpp:957–960](../../../../../src/execution/executor.cpp#L957)<!--/facts-->

A right row and whether it matched.

### `AggregateExecutor`

<!--facts-->**Where** [executor.cpp:983–1111](../../../../../src/execution/executor.cpp#L983)<!--/facts-->

**Purpose.** `GROUP BY` and aggregates.

| Member | Purpose |
|---|---|
| `groups_` | Key bytes → group; again a `std::map` |
| `order_` | The keys in the order of first appearance, so that the output is repeatable. A second copy of every key |

### `AggregateExecutor::Init`

<!--facts-->**Where** [executor.cpp:996–1070](../../../../../src/execution/executor.cpp#L996) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `AggregateState::Add`, `AppendHashKey`, `Executor::Init`, `Executor::Next`, `Executor::TakeBack`, `ExpressionEvaluator::Evaluate`, `IsVariableLength`, `Value::AsString`, `Value::IsNull` and 2 more · **Runs in the tests** 4,615<!--/facts-->

For each input row: compute the key; find or create the group, keeping its own copy of the key's strings; add each argument to its aggregate. NULLs are skipped except by `COUNT(*)`; `DISTINCT` asks a set first. Afterwards: with no rows and no keys there is still one group, so `COUNT(*)` over nothing is 0; with keys there is none.

### `AggregateExecutor::Accumulator`

<!--facts-->**Where** [executor.cpp:1093–1096](../../../../../src/execution/executor.cpp#L1093)<!--/facts-->

A state and, for `DISTINCT`, the values seen.

### `AggregateExecutor::Group`

<!--facts-->**Where** [executor.cpp:1097–1101](../../../../../src/execution/executor.cpp#L1097)<!--/facts-->

The key's values, their strings, one accumulator per aggregate. `key_strings` is a vector whose capacity is reserved first, so that the views into it stay valid.

### `DistinctExecutor`

<!--facts-->**Where** [executor.cpp:1114–1138](../../../../../src/execution/executor.cpp#L1114)<!--/facts-->

**Purpose.** Drops rows already seen, using a `std::set` of row keys. Two NULLs count as the same here, unlike in a comparison: the standard speaks of rows that are "not distinct".

### `DerivedExecutor`

<!--facts-->**Where** [executor.cpp:1142–1160](../../../../../src/execution/executor.cpp#L1142)<!--/facts-->

**Purpose.** Cuts a subquery's helper columns off and gives new names.

### `SetOpExecutor`

<!--facts-->**Where** [executor.cpp:1162–1233](../../../../../src/execution/executor.cpp#L1162)<!--/facts-->

**Purpose.** `UNION` streams the left, then the right side, and drops repeats unless `ALL`. `INTERSECT` and `EXCEPT` first read the right side into a hash set, then let through the left rows that are, or are not, in it, once each. `NextFrom` converts the values to the common types.

| Function | Defined | What it does |
|---|---|---|
| `SeqScanExecutor::SeqScanExecutor` | [executor.cpp:23–28](../../../../../src/execution/executor.cpp#L23) | Lists the column names. |
| `SeqScanExecutor::Init` | [executor.cpp:30–34](../../../../../src/execution/executor.cpp#L30) | Opens the iterator. |
| `SeqScanExecutor::output_names` | [executor.cpp:59](../../../../../src/execution/executor.cpp#L59) | Column names. |
| `SeqScanExecutor::TakeBack` | [executor.cpp:61](../../../../../src/execution/executor.cpp#L61) | Keeps the vector for the next row. Without that, several threads scanning at once compete for the allocator. |
| `SeqScanExecutor::current_rid` | [executor.cpp:64](../../../../../src/execution/executor.cpp#L64) | Returns a member that nothing sets. Unused (R-26). |
| `SeqScanExecutor::table` | [executor.cpp:82](../../../../../src/execution/executor.cpp#L82) | The table. |
| `FilterExecutor::FilterExecutor` | [executor.cpp:406–413](../../../../../src/execution/executor.cpp#L406) | Stores its parts. |
| `FilterExecutor::Init` | [executor.cpp:415](../../../../../src/execution/executor.cpp#L415) | Prepares the child. |
| `FilterExecutor::Next` | [executor.cpp:417–438](../../../../../src/execution/executor.cpp#L417) | Fetches rows until one passes. |
| `FilterExecutor::TakeBack` | [executor.cpp:440](../../../../../src/execution/executor.cpp#L440) | Passes the row on to the child. |
| `FilterExecutor::output_names` | [executor.cpp:442–444](../../../../../src/execution/executor.cpp#L442) | The child's. |
| `ProjectionExecutor::ProjectionExecutor` | [executor.cpp:458–467](../../../../../src/execution/executor.cpp#L458) | Stores its parts; copies the list of expressions. |
| `ProjectionExecutor::Init` | [executor.cpp:469](../../../../../src/execution/executor.cpp#L469) | Prepares the child, if any. |
| `ProjectionExecutor::Next` | [executor.cpp:471–501](../../../../../src/execution/executor.cpp#L471) | Computes one output row. |
| `ProjectionExecutor::output_names` | [executor.cpp:503](../../../../../src/execution/executor.cpp#L503) | The select list's names. |
| `ProjectionExecutor::set_visible_columns` | [executor.cpp:507](../../../../../src/execution/executor.cpp#L507) | Stores a number. |
| `ProjectionExecutor::visible_columns` | [executor.cpp:508](../../../../../src/execution/executor.cpp#L508) | Returns it; no caller (R-26). |
| `LimitExecutor::LimitExecutor` | [executor.cpp:524–525](../../../../../src/execution/executor.cpp#L524) | Stores its parts. |
| `LimitExecutor::Init` | [executor.cpp:527](../../../../../src/execution/executor.cpp#L527) | Prepares the child. |
| `LimitExecutor::Next` | [executor.cpp:529–541](../../../../../src/execution/executor.cpp#L529) | Skips, counts, passes on. |
| `LimitExecutor::output_names` | [executor.cpp:543–545](../../../../../src/execution/executor.cpp#L543) | The child's. |
| `SortExecutor::SortExecutor` | [executor.cpp:558–561](../../../../../src/execution/executor.cpp#L558) | Stores its parts. |
| `SortExecutor::Next` | [executor.cpp:600–603](../../../../../src/execution/executor.cpp#L600) | Moves the next row out. |
| `SortExecutor::output_names` | [executor.cpp:605–607](../../../../../src/execution/executor.cpp#L605) | The child's. |
| `NestedLoopJoinExecutor::NestedLoopJoinExecutor` | [executor.cpp:630–635](../../../../../src/execution/executor.cpp#L630) | Joins the names of both sides. |
| `NestedLoopJoinExecutor::Init` | [executor.cpp:637–647](../../../../../src/execution/executor.cpp#L637) | Reads the right side. |
| `NestedLoopJoinExecutor::output_names` | [executor.cpp:693](../../../../../src/execution/executor.cpp#L693) | Both sides' names. |
| `NestedLoopJoinExecutor::Combine` | [executor.cpp:696–709](../../../../../src/execution/executor.cpp#L696) | One row from two, strings copied. |
| `NestedLoopJoinExecutor::PadRight` | [executor.cpp:711–720](../../../../../src/execution/executor.cpp#L711) | A left row and NULLs. |
| `NestedLoopJoinExecutor::EmitUnmatchedRight` | [executor.cpp:724–742](../../../../../src/execution/executor.cpp#L724) | The last phase of `RIGHT` and `FULL`. |
| `AggregateExecutor::AggregateExecutor` | [executor.cpp:985–994](../../../../../src/execution/executor.cpp#L985) | Names the columns `group0`, `agg0`, … |
| `AggregateExecutor::Next` | [executor.cpp:1072–1088](../../../../../src/execution/executor.cpp#L1072) | One row per group: keys, then results. |
| `AggregateExecutor::output_names` | [executor.cpp:1090](../../../../../src/execution/executor.cpp#L1090) | Those names. |
| `DistinctExecutor::DistinctExecutor` | [executor.cpp:1116](../../../../../src/execution/executor.cpp#L1116) | Stores the child. |
| `DistinctExecutor::Init` | [executor.cpp:1118](../../../../../src/execution/executor.cpp#L1118) | Prepares it. |
| `DistinctExecutor::Next` | [executor.cpp:1120–1129](../../../../../src/execution/executor.cpp#L1120) | Fetches until a new row comes. |
| `DistinctExecutor::output_names` | [executor.cpp:1131–1133](../../../../../src/execution/executor.cpp#L1131) | The child's. |
| `DerivedExecutor::DerivedExecutor` | [executor.cpp:1144–1145](../../../../../src/execution/executor.cpp#L1144) | Stores its parts. |
| `DerivedExecutor::Init` | [executor.cpp:1147](../../../../../src/execution/executor.cpp#L1147) | Prepares the child. |
| `DerivedExecutor::Next` | [executor.cpp:1149–1153](../../../../../src/execution/executor.cpp#L1149) | Shortens each row. |
| `DerivedExecutor::output_names` | [executor.cpp:1155](../../../../../src/execution/executor.cpp#L1155) | The new names. |
| `SetOpExecutor::SetOpExecutor` | [executor.cpp:1164–1166](../../../../../src/execution/executor.cpp#L1164) | Stores its parts. |
| `SetOpExecutor::Init` | [executor.cpp:1168–1177](../../../../../src/execution/executor.cpp#L1168) | Prepares both sides; reads the right one unless `UNION`. |
| `SetOpExecutor::Next` | [executor.cpp:1179–1198](../../../../../src/execution/executor.cpp#L1179) | The next row of the result. |
| `SetOpExecutor::output_names` | [executor.cpp:1200](../../../../../src/execution/executor.cpp#L1200) | The left side's. |
| `SetOpExecutor::NextFrom` | [executor.cpp:1205–1219](../../../../../src/execution/executor.cpp#L1205) | A row of one side, shortened and converted. |
| `SetOpExecutor::KeyOf` | [executor.cpp:1221–1225](../../../../../src/execution/executor.cpp#L1221) | A row as bytes, for comparing. |

### `BuildRead`

<!--facts-->**Where** [executor.cpp:1246–1356](../../../../../src/execution/executor.cpp#L1246) · **Called by** `Execute`, `RunDml`, `SubqueryRunner::Run` · **Calls** `LogicalJoin::can_hash`, `MakeWindowExecutor`, `ProjectionExecutor::set_visible_columns` · **Runs in the tests** 25,215<!--/facts-->

Builds operators from plan nodes, recursively from the leaves.

Two things travel along by pointer. `schema` describes the rows of the scan below and is null once a join, an aggregate or a derived table lies between. `group_keys` is the number of key columns before the aggregate results. A join chooses the hash algorithm whenever there is a key pair. There is no stack check here; the binder has already recursed as deeply.

## Writing rows

### `EncodeIndexEntry`

<!--facts-->**Where** [executor.cpp:100–108](../../../../../src/execution/executor.cpp#L100) · **Called by** `ApplyToIndexes`, `BuildIndex` · **Calls** `AppendRid`, `EncodeKey`, `Value::IsNull` · **Runs in the tests** 130,395<!--/facts-->

The key under which a row stands in an index. **Every** writer uses this function, or a delete would look for a key that an insert never wrote. A non-unique index, and any key with a NULL, gets the row id appended, which makes all keys different. So a `UNIQUE` column may hold many NULLs, as the standard says.

### `CoerceRow`

<!--facts-->**Where** [executor.cpp:1392–1403](../../../../../src/execution/executor.cpp#L1392) · **Called by** `InsertRow`, `RowWriter::Insert`, `RowWriter::Update` · **Calls** `CastValue`, `Schema::column`, `Status::code`, `Status::message` · **Runs in the tests** 265,676<!--/facts-->

Converts a row in place to its columns' types. Tuple and index keys are then built from the *same* values; converting for one and not for the other is how they would come to disagree.

### `InsertRow`

<!--facts-->**Where** [executor.cpp:1469–1479](../../../../../src/execution/executor.cpp#L1469) · **Called by** `CopyTable`, `RowWriter::Insert` · **Calls** `ApplyToIndexes`, `CoerceRow`, `TableHeap::InsertTuple`, `TableInfo::AdjustRowEstimate`, `Transaction::context`, `Tuple::Build`, `Tuple::operator TupleRef` · **Runs in the tests** 56,655<!--/facts-->

Convert, build the tuple, insert into the heap, add to every index, count. If an index refuses, the heap row is already there; the statement's savepoint takes it back.

### `ApplyToIndexes`

<!--facts-->**Where** [executor.cpp:1417–1467](../../../../../src/execution/executor.cpp#L1417) · **Called by** `InsertRow`, `RowWriter::Delete`, `RowWriter::Update` · **Calls** `BPlusTree::Insert`, `BPlusTree::Open`, `BPlusTree::Remove`, `BPlusTree::set_log`, `BPlusTree::set_txn`, `Catalog::GetTableIndexes`, `EncodeIndexEntry`, `IndexKeySchema`, `Status::code` and 2 more · **Runs in the tests** 380,132<!--/facts-->

For every index of the table (on update: every index that has a changed column): build the key, insert or remove it.

- **Inserting, unique, key exists:** the error "duplicate key (…)".
- **Inserting, not unique, key exists:** the key contains the row id, so it is this row's own entry, left over; accepted.
- **Removing, key missing:** accepted, "the row may predate the index". This tolerance can hide a damaged index.

The catalog lookup, the key schema and the tree handle are made anew for every row *and* every index. Preparing them once per statement would speed up bulk inserts.

### `BuildIndex`

<!--facts-->**Where** [executor.cpp:1488–1542](../../../../../src/execution/executor.cpp#L1488) · **Called by** `CopyTable`, `RunDml` · **Calls** `BPlusTree::Create`, `BPlusTree::Insert`, `BPlusTree::root_page_id`, `Catalog::CreateIndex`, `Catalog::GetIndex`, `DdlTxn`, `EncodeIndexEntry`, `IndexKeySchema`, `SeqScanExecutor::Init` and 3 more · **Runs in the tests** 269<!--/facts-->

1. Refuse a taken name.
2. Create an empty tree and note it in `ddl`, so that a rollback frees it.
3. Scan the table and insert every row's key. The tree logs its pages but not as part of the transaction: undoing means discarding the whole tree.
4. Register it in the catalog *last*. The planner uses every index the catalog lists, so an unfinished one must never be listed.

Row-by-row insertion in table order costs O(n log n) and splits many pages. Sorting first and building the tree bottom-up would be several times faster and give fuller pages.

### `MeetsChecks`

<!--facts-->**Where** [executor.cpp:1572–1591](../../../../../src/execution/executor.cpp#L1572) · **Called by** `CheckExistingRows`, `RowWriter::Check` · **Calls** `ExpressionEvaluator::EvaluatePredicate` · **Runs in the tests** 46<!--/facts-->

Evaluates each `CHECK`. Unknown passes, unlike in `WHERE`: `CHECK (price > 0)` accepts a NULL price.

### `KeySet`

<!--facts-->**Where** [executor.cpp:1594–1637](../../../../../src/execution/executor.cpp#L1594)<!--/facts-->

**Purpose.** A set of foreign-key values, each with the value it is to become. Entries are found by their bytes. It owns copies of the strings in a deque, because a `KeySet` waits in a queue while the rows it came from are gone.

### `KeySet::Entry`

<!--facts-->**Where** [executor.cpp:1596–1599](../../../../../src/execution/executor.cpp#L1596)<!--/facts-->

The `key` and its `replacement`, empty for deletes.

### `RowWriter`

<!--facts-->**Where** [executor.cpp:1644–1917](../../../../../src/execution/executor.cpp#L1644)<!--/facts-->

**Purpose.** Carries out inserts, updates and deletes with everything that constraints ask in return.

| Member | Purpose |
|---|---|
| `context_`, `result_` | Borrowed |
| `queue_` | Cascades still to be done |
| `doubtful_` | Per foreign key, values that may refer to nothing |

**The design.** Foreign keys are judged *at the end of the statement*, so that its rows may refer to each other in any order. `CASCADE`, `SET NULL` and `SET DEFAULT` go through a queue instead of recursion, so a chain of any length needs no stack. This is a breadth-first walk over the graph of referring rows.

**Life.** One statement: `Insert`, `Update` or `Delete`, then `Finish`. Forgetting `Finish` would skip the checks; nothing enforces it.

### `RowWriter::Change`

<!--facts-->**Where** [executor.cpp:1649–1653](../../../../../src/execution/executor.cpp#L1649)<!--/facts-->

New values, their strings, and the finished tuple.

### `RowWriter::Work`

<!--facts-->**Where** [executor.cpp:1763–1768](../../../../../src/execution/executor.cpp#L1763)<!--/facts-->

A cascade: which key, what action, delete or update, which values.

### `RowWriter::Insert`

<!--facts-->**Where** [executor.cpp:1656–1664](../../../../../src/execution/executor.cpp#L1656) · **Called by** `RunDml` · **Calls** `CoerceRow`, `InsertRow`, `KeySet::Add`, `RowWriter::Check` · **Runs in the tests** 56,646<!--/facts-->

Convert, test the `CHECK`s, insert, and note each foreign key's value as doubtful.

### `RowWriter::Update`

<!--facts-->**Where** [executor.cpp:1669–1713](../../../../../src/execution/executor.cpp#L1669) · **Called by** `RowWriter::CarryOut`, `RunDml` · **Calls** `ApplyToIndexes`, `CoerceRow`, `KeySet::Add`, `KeySet::TextOf`, `RowWriter::Check`, `RowWriter::Follow`, `RowWriter::References`, `RowWriter::Update::operator()`, `TableHeap::UpdateTuple` and 3 more · **Runs in the tests** 1,616<!--/facts-->

1. Convert, build and test *all* new rows before writing one.
2. Remove *all* old index entries.
3. Then, row by row, change the heap and add the new entries.
4. The table's own foreign keys: note the new values as doubtful.
5. Foreign keys pointing here: collect the values that changed, and `Follow`.

**Why step 2 comes before step 3.** `UPDATE t SET id = id + 1` on ids 1, 2, 3: row by row, the new 2 would meet the old 2 and fail. Removing all first avoids it.

### `RowWriter::Delete`

<!--facts-->**Where** [executor.cpp:1715–1729](../../../../../src/execution/executor.cpp#L1715) · **Called by** `RowWriter::CarryOut`, `RunDml` · **Calls** `ApplyToIndexes`, `KeySet::Add`, `RowWriter::Follow`, `RowWriter::References`, `TableHeap::DeleteTuple`, `TableInfo::AdjustRowEstimate`, `Transaction::context` · **Runs in the tests** 3,164<!--/facts-->

Removes index entries and rows, then follows the foreign keys that point here.

### `RowWriter::Follow`

<!--facts-->**Where** [executor.cpp:1783–1802](../../../../../src/execution/executor.cpp#L1783) · **Called by** `RowWriter::Delete`, `RowWriter::Update` · **Calls** `KeySet::Add`, `KeySet::entries`, `RowWriter::FindReferring`, `RowWriter::Violation` · **Runs in the tests** 3,096<!--/facts-->

What a foreign key does when a value it may refer to is gone or changed.

| Action | Effect |
|---|---|
| `NO ACTION` | Note as doubtful; judged at the end, as another row may take the value over |
| `RESTRICT` | Look at once; a referring row is an error now |
| the others | Into the queue |

### `RowWriter::CarryOut`

<!--facts-->**Where** [executor.cpp:1804–1831](../../../../../src/execution/executor.cpp#L1804) · **Called by** `RowWriter::Finish` · **Calls** `Catalog::GetTable`, `KeySet::Find`, `ParseValue`, `RowWriter::Delete`, `RowWriter::FindReferring`, `RowWriter::Update`, `Schema::column`, `Value::Null` · **Runs in the tests** 3,021<!--/facts-->

Does one piece of queued work: find the referring rows; delete them, or compute their new values (the changed key, NULL, or the default) and update them. Either can put more work into the queue. A circle ends because the rows are gone or already hold the new value.

### `RowWriter::Finish`

<!--facts-->**Where** [executor.cpp:1743–1760](../../../../../src/execution/executor.cpp#L1743) · **Called by** `CheckExistingRows`, `RunDml` · **Calls** `KeySet::entries`, `RowWriter::CarryOut`, `RowWriter::Exists`, `RowWriter::FindReferring`, `RowWriter::Violation` · **Runs in the tests** 5,871<!--/facts-->

Empties the queue. Then for each doubtful value: does the row it refers to exist? If not, does a row still refer to it? Only both together are a violation. The second question matters if the referring row was deleted by the same statement.

### `RowWriter::FindReferring`

<!--facts-->**Where** [executor.cpp:1834–1864](../../../../../src/execution/executor.cpp#L1834) · **Called by** `RowWriter::CarryOut`, `RowWriter::Finish`, `RowWriter::Follow` · **Calls** `Catalog::GetTable`, `Catalog::GetTableIndexes`, `KeySet::Find`, `KeySet::entries`, `RowWriter::LookUp`, `SeqScanExecutor::Init`, `SeqScanExecutor::NextWithRid` · **Runs in the tests** 3,185<!--/facts-->

Rows of the referring table that hold one of some keys. Uses an index whose first columns are the foreign key's, in any order; otherwise scans the table. Slate does not create such an index by itself, so deleting from a parent table is slow without one. PostgreSQL behaves the same way.

### `RowWriter::LookUp`

<!--facts-->**Where** [executor.cpp:1878–1899](../../../../../src/execution/executor.cpp#L1878) · **Called by** `RowWriter::Exists`, `RowWriter::FindReferring` · **Calls** `IndexScanExecutor::Init`, `IndexScanExecutor::Next`, `IndexScanExecutor::current_rid`, `Value::type` · **Runs in the tests** 6,173<!--/facts-->

Builds a small index-scan plan on the stack and runs it. The `const_cast` is needed only because the plan's member is not a pointer to const.

| Function | Defined | What it does |
|---|---|---|
| `IndexKeySchema` | [executor.cpp:112–120](../../../../../src/execution/executor.cpp#L112) | How an index on given columns encodes keys: always ascending, NULL first. |
| `EvaluateInsertRow` | [executor.cpp:1371–1387](../../../../../src/execution/executor.cpp#L1371) | Computes one `VALUES` row. Strings go into a deque that lives until the statement ends. |
| `DdlTxn` | [executor.cpp:1481–1485](../../../../../src/execution/executor.cpp#L1481) | The transaction for catalog changes; null if nobody would clean up after a rollback. |
| `KeySet::Add` | [executor.cpp:1601–1611](../../../../../src/execution/executor.cpp#L1601) | Adds a row's key, unless it contains a NULL. |
| `KeySet::Find` | [executor.cpp:1612–1618](../../../../../src/execution/executor.cpp#L1612) | The entry for a row's key, or null. |
| `KeySet::TextOf` | [executor.cpp:1619–1626](../../../../../src/execution/executor.cpp#L1619) | A key as bytes; false if it contains a NULL. |
| `KeySet::entries` | [executor.cpp:1627](../../../../../src/execution/executor.cpp#L1627) | The map. |
| `KeySet::Own` | [executor.cpp:1630–1634](../../../../../src/execution/executor.cpp#L1630) | Copies a string into the set. |
| `RowWriter::RowWriter` | [executor.cpp:1646–1647](../../../../../src/execution/executor.cpp#L1646) | Keeps two references. |
| `RowWriter::Doubt` | [executor.cpp:1732–1740](../../../../../src/execution/executor.cpp#L1732) | Notes the keys of all existing rows, for `ADD FOREIGN KEY`. |
| `RowWriter::Check` | [executor.cpp:1770–1776](../../../../../src/execution/executor.cpp#L1770) | Runs a table's `CHECK`s; an internal error if the binder did not supply them. |
| `RowWriter::References` | [executor.cpp:1778–1781](../../../../../src/execution/executor.cpp#L1778) | The foreign keys pointing at a table. |
| `RowWriter::Exists` | [executor.cpp:1866–1875](../../../../../src/execution/executor.cpp#L1866) | Is there a row with this key? Uses the unique index. |
| `RowWriter::Violation` | [executor.cpp:1901–1911](../../../../../src/execution/executor.cpp#L1901) | The error message with table, values and constraint. |

## Definitions

### `DropTable`

<!--facts-->**Where** [executor.cpp:1557–1568](../../../../../src/execution/executor.cpp#L1557) · **Called by** `CopyTable`, `RunDml` · **Calls** `Catalog::DropTable`, `Catalog::GetTable`, `Catalog::GetTableIndexes`, `DdlTxn`, `Status::NotFound` · **Runs in the tests** 86<!--/facts-->

Removes the table from the catalog and notes its pages and its indexes' pages in `ddl->dropped`; they are freed after the commit.

### `AlterTable`

<!--facts-->**Where** [executor.cpp:1945–1968](../../../../../src/execution/executor.cpp#L1945) · **Called by** `RunDml` · **Calls** `Binder::CheckViews`, `Catalog::RenameColumns`, `Catalog::RenameTable`, `Catalog::SetConstraints`, `CheckExistingRows`, `CopyTable`, `DdlTxn` · **Runs in the tests** 65<!--/facts-->

Renames and constraints change only the catalog. Adding or dropping a column goes to `CopyTable`. New constraints are then tested against the existing rows, and all views are bound once to see that they still work. `renames` is counted *before* trying, so that a rename that fails halfway also causes the catalog to be loaded again.

### `CopyTable`

<!--facts-->**Where** [executor.cpp:1970–2056](../../../../../src/execution/executor.cpp#L1970) · **Called by** `AlterTable` · **Calls** `Binder::CheckViews`, `BuildIndex`, `Catalog::CreateTable`, `Catalog::GetTable`, `Catalog::GetTableIndexes`, `Catalog::ReferencesTo`, `Catalog::RenameTable`, `Catalog::SetConstraints`, `CheckExistingRows` and 11 more · **Runs in the tests** 20<!--/facts-->

Rewrites the table with other columns.

1. The new column list; the default is computed once.
2. A new table under a temporary name (`t~`).
3. Copy each row, with the new value added or the dropped one removed. A `NOT NULL` column without a default is refused as soon as there is a row.
4. Remember the indexes, shifting the column numbers after a dropped one.
5. The new table has a new number, so foreign keys that point to the old one are redirected, in other tables and in this one.
6. Drop the old table, give the new one its name.
7. Build the indexes again.
8. Test the constraints and views.

**Cost.** Proportional to the table, in time, log and disk space; the old pages are freed only after the commit. PostgreSQL adds a column with a constant default without touching the rows, by keeping the default in the catalog for rows that are too short.

### `CollectTargets`

<!--facts-->**Where** [executor.cpp:2066–2113](../../../../../src/execution/executor.cpp#L2066) · **Called by** `RunDml` · **Calls** `CollectTargets::operator()`, `ExpressionEvaluator::EvaluatePredicate`, `ExpressionEvaluator::Passes`, `IndexScanExecutor::Init`, `IndexScanExecutor::Next`, `IndexScanExecutor::current_rid`, `SeqScanExecutor::Init`, `SeqScanExecutor::NextWithRid` · **Runs in the tests** 1,762<!--/facts-->

The rows an `UPDATE` or `DELETE` applies to, with their ids, *all* before the first change. That avoids the Halloween problem: a row moved by its own update would be met again by the scan and changed twice.

### `RunDml`

<!--facts-->**Where** [executor.cpp:2115–2299](../../../../../src/execution/executor.cpp#L2115) · **Called by** `Execute` · **Calls** `AlterTable`, `BuildIndex`, `BuildRead`, `Catalog::CreateTable`, `Catalog::CreateView`, `Catalog::DropIndex`, `Catalog::DropView`, `Catalog::GetIndex`, `Catalog::SetConstraints` and 17 more · **Runs in the tests** 6,805<!--/facts-->

A `switch` over all writing plans.

- **INSERT … SELECT** reads the complete source first, or `INSERT INTO t SELECT … FROM t` would never end.
- **INSERT … VALUES** computes all rows first, since a subquery in the second must not see the first.
- **UPDATE** computes all new rows from the old ones, then writes.
- **CREATE TABLE** evaluates the defaults and stores them as text, creates the table, an index per key, then the constraints, replacing the marker for "this table".

| Function | Defined | What it does |
|---|---|---|
| `DefaultText` | [executor.cpp:1546–1555](../../../../../src/execution/executor.cpp#L1546) | Evaluates a default and returns it as text, or nothing for NULL. |
| `CheckExistingRows` | [executor.cpp:1926–1943](../../../../../src/execution/executor.cpp#L1926) | Tests new `CHECK`s and foreign keys against the rows already there. |

## Subqueries and entry points

### `SubqueryRunner`

<!--facts-->**Where** [executor.cpp:2325–2403](../../../../../src/execution/executor.cpp#L2325)<!--/facts-->

**Purpose.** Runs subqueries when the evaluator asks, and remembers results.

`results_` maps each subquery to its known results, by the bytes of the outer values. It is a `std::map` because its nodes stay in place while a nested subquery adds entries.

### `SubqueryRunner::Known`

<!--facts-->**Where** [executor.cpp:2353–2356](../../../../../src/execution/executor.cpp#L2353)<!--/facts-->

The results of one subquery and how much is kept.

### `SubqueryRunner::Get`

<!--facts-->**Where** [executor.cpp:2329–2348](../../../../../src/execution/executor.cpp#L2329) · **Called by** no call found in the engine, tools or benchmarks · **Calls** `AppendHashKey`, `ExpressionEvaluator::Evaluate`, `SubqueryRunner::Run` · **Runs in the tests** 580<!--/facts-->

1. Evaluate the outer values in the enclosing row; build the key.
2. Known: return it.
3. More than a million results and rows kept: forget them all.
4. Otherwise run the plan with these outer values and keep the result.

**Effect.** A correlated subquery over n rows with d different outer values runs d times, not n. In the worst case, where all differ, it is still a scan per row unless the inner query uses an index. Rewriting it as a join, as larger optimisers do, would avoid that.

### `SubqueryRunner::Run`

<!--facts-->**Where** [executor.cpp:2358–2397](../../../../../src/execution/executor.cpp#L2358) · **Called by** `SubqueryRunner::Get` · **Calls** `AppendHashKey`, `BuildRead`, `Executor::Init`, `Executor::Next`, `IsVariableLength`, `Status::InvalidArgument`, `Value::AsString`, `Value::IsNull`, `Value::Varchar` and 1 more · **Runs in the tests** 537<!--/facts-->

Builds and runs the plan. `EXISTS` stops at the first row; a scalar with two rows is an error; for `IN`, the values go into a hash set and NULL is noted; strings are copied, as the rows are about to go.

### `Execute`

<!--facts-->**Where** [executor.cpp:2407–2449](../../../../../src/execution/executor.cpp#L2407) · **Called by** `ExecuteStatement` · **Calls** `BuildRead`, `Executor::Init`, `Executor::Next`, `Executor::output_names`, `RunDml` · **Runs in the tests** 14,356<!--/facts-->

Writing plans go to `RunDml`. For the others: build the operators, `Init`, collect all rows, cut off helper columns.

### `ExecuteStatement`

<!--facts-->**Where** [executor.cpp:2451–2467](../../../../../src/execution/executor.cpp#L2451) · **Called by** `Connection::RunStatement` · **Calls** `Execute`, `Row::Own`, `ToSExpression` · **Runs in the tests** 14,767<!--/facts-->

The entry for `Connection`. `EXPLAIN`: return the printed plan as one row and run nothing. Otherwise set up the subquery runner and the `CHECK`s and call `Execute`.

| Function | Defined | What it does |
|---|---|---|
| `SubqueryRunner::SubqueryRunner` | [executor.cpp:2327](../../../../../src/execution/executor.cpp#L2327) | Copies the context. |
| `QueryResult::ToString` | [executor.cpp:2303–2319](../../../../../src/execution/executor.cpp#L2303) | A plain table for tests, or "3 row(s) affected". |

## Tests

`tests/unit/execution/executor_test.cpp` (134 tests), `constraints_test.cpp`, `sql_correctness_test.cpp`, `rollback_test.cpp`. The equivalence tests are the most valuable: the same query with and without an index, by hash and by nested loop, must give the same rows. Missing: memory use of a long scan, and a `LIMIT` test that counts page reads for an *index* scan.
