# 10. Query execution

How a plan becomes rows. **Files:** `src/execution/`. **Before this:** [the parser](09_sql_parser.md). **After this:** [optimisation](11_query_optimisation.md).

## 10.1 Relational algebra in one page

A table is a set of rows. A query is a formula of a few operations, each of which takes tables and gives a table. That is why they can be nested at will.

| Operation | Sign | SQL | In a plan |
|---|---|---|---|
| Selection | σ | `WHERE` | `filter` |
| Projection | π | the select list | `project` |
| Product | × | `FROM a, b` | `join:CROSS` |
| Join | ⋈ | `JOIN … ON` | `join:INNER` |
| Union, difference, intersection | ∪ − ∩ | `UNION`, `EXCEPT`, `INTERSECT` | set operation |
| Grouping | γ | `GROUP BY` | `aggregate` |

SQL deviates in one point: its tables are *bags*, not sets. The same row may occur twice, unless you say `DISTINCT`.

## 10.2 A plan is a tree

```sql
SELECT shop, SUM(v) FROM s WHERE day < 4 GROUP BY shop HAVING SUM(v) > 10;
```

`EXPLAIN` says:

```text
(project #0.1 agg#0 (filter (> agg#0 10) (aggregate (by #0.1) (SUM #0.2) (filter (< #0.0 4) (get s)))))
```

```mermaid
flowchart BT
  G["get s"] --> F1["filter day < 4"]
  F1 --> A["aggregate by shop, SUM(v)"]
  A --> F2["filter SUM > 10"]
  F2 --> P["project shop, SUM"]
```

`#0.1` means: table 0, column 1. After binding there are no names any more, only positions.

**The order is not that of the text.** `SELECT` stands first and is done nearly last. That explains a classical puzzle: why does `WHERE SUM(v) > 10` not work? When `WHERE` runs, there are no groups yet.

## 10.3 The Volcano model

*Graefe, 1994.* Each operator has the same small interface:

```cpp
class Executor {
 public:
  virtual Status Init() = 0;
  virtual Result<std::optional<Row>> Next() = 0;   // the next row, or none
};
```

Whoever wants a row asks the operator below. The rows are *pulled* upwards, one at a time.

**What makes this good.** Each operator knows nothing of the others: a filter works over a table, a join, another filter. And with `LIMIT 3` the top simply stops asking, and nothing more is read.

**What it costs.** For each row and operator a virtual call, and an object that is passed up. For a million rows and five operators: five million calls.

| Model | Unit | Per row | Used by |
|---|---|---|---|
| Volcano | a row | much | Slate, PostgreSQL, SQLite (as byte code) |
| Vectorised | ~1,000 values of a column | little | DuckDB |
| Compiled | machine code for this query | very little | HyPer, Umbra |

The design document knows this and estimates a factor of ten for analytical queries. For "fetch me customer 7" it does not matter.

**Streaming or blocking?** A filter lets rows pass; a sort must see all of them before it can give the first. Blocking operators need memory for everything: in Slate sort, aggregate, window, the right side of a join, and `DISTINCT` bit by bit. None can move to the disk. A sort larger than memory ends the process.

## 10.4 A row in Slate

[`Row`](../../src/execution/executor.h#L50) contains the values and the memory of its texts. A text value is only an address and a length. That is quick to compare and copy, and dangerous.

**Case study.** An `INSERT` of several rows with texts once wrote pieces of the last text into *all* rows. The texts were in a `std::vector<std::string>`. When it grew, it moved its strings; short strings keep their characters *inside the object*, so they moved along; and the views pointed to the old place. Now there is a `std::deque`, whose elements never move. [Chapter 4](04_memory_and_object_lifetime.md) goes into it.

## 10.5 Joins

Two tables, *n* and *m* rows. Three methods:

| | How | Time | When |
|---|---|---|---|
| Nested loop | for each left row all right rows | O(n · m) | any condition, small tables |
| Hash join | put the right side into a table by key; look up each left row | O(n + m) | equality |
| Merge join | sort both, go through them together | O(n log n + m log m) | equality, already sorted |

Slate has the first two. If the condition of a `JOIN … ON` contains an equality between the two sides, it takes the hash join.

**Trace of a hash join.** `customers c JOIN orders o ON o.customer = c.id`; the right side is stored.

| Step | Table | Output |
|---|---|---|
| store (10, 1) | 1 → {10} | |
| store (11, 1) | 1 → {10, 11} | |
| store (12, 2) | 1 → {10, 11}, 2 → {12} | |
| Ada, 1 | found 2 | (Ada, 10), (Ada, 11) |
| Grace, 2 | found 1 | (Grace, 12) |
| Edgar, 3 | nothing | none; with `LEFT JOIN` (Edgar, NULL) |

**Two differences from the textbook.** Slate's "hash" table is a `std::map`, a balanced tree, so each search is O(log m) and not O(1). And it always stores the *right* side, where one would store the smaller one. If you write the large table on the right, all of it goes into memory.

**NULL.** A NULL key equals nothing, not even another NULL. Such rows are not stored; with `LEFT JOIN` they come out alone.

### The comma that costs a factor of 18

These two mean the same:

```sql
SELECT COUNT(*) FROM c JOIN o ON c.id = o.customer;     -- 0.13 s
SELECT COUNT(*) FROM c, o WHERE c.id = o.customer;      -- 2.31 s
```

Measured with 2,000 and 6,000 rows, including the program's start. The second is planned as a *product* of twelve million rows, filtered afterwards: `(filter (= #0.0 #1.4) (join:CROSS …))`. Slate looks for join keys only in `ON`, never in `WHERE`. This is **R-39**. With ten times as many rows in both, the difference is about a hundred times larger still.

## 10.6 Grouping

A table from group key to *state*. Each row changes the state of its group; at the end each state gives a value.

| Aggregate | State | At the end |
|---|---|---|
| `COUNT` | a number | itself |
| `SUM` | a sum, and "was there anything?" | sum, or NULL |
| `AVG` | sum and number | sum / number |
| `MIN`, `MAX` | the best so far | itself, or NULL |
| `COUNT(DISTINCT x)` | the *set* of values | its size |

**`COUNT(*)` and `COUNT(x)`** differ: the second leaves out NULL. **`SUM` of nothing is NULL**, `COUNT` of nothing is 0. Interviewers like both.

## 10.7 Window functions

A grouping makes one row of many. A *window function* leaves every row and gives it a value computed from its surroundings.

```sql
SELECT shop, day, v,
       SUM(v) OVER (PARTITION BY shop ORDER BY day) AS run,
       MIN(v) OVER (PARTITION BY shop ORDER BY day
                    ROWS BETWEEN 2 PRECEDING AND CURRENT ROW) AS low,
       RANK() OVER (ORDER BY v DESC) AS r
FROM s;
```

Real output, rearranged by shop:

| shop | day | v | run | low | r |
|---|---|---|---|---|---|
| A | 1 | 5 | 5 | 5 | 3 |
| A | 2 | 1 | 6 | 1 | 6 |
| A | 3 | 4 | 10 | 1 | 4 |
| A | 4 | 3 | 13 | 1 | 5 |
| B | 1 | 7 | 7 | 7 | 1 |
| B | 2 | 7 | 14 | 7 | 1 |

Both sevens have rank 1, and the next has 3: `RANK` leaves gaps, `DENSE_RANK` does not.

**How `low` is computed.** For each row the least of the last three. Doing it anew each time costs O(n · width). A *sum* could be continued: add the new, subtract the old. A minimum cannot: when the least one leaves, who is next?

**The trick: two stacks.** The frame is cut in two. For the older part, the results *from each position to the cut* are prepared; for the newer part, one running result. The answer is the smaller of both. Shop A, with 5, 1, 4, 3:

| Frame | What happens | Older part | Newer part | Minimum |
|---|---|---|---|---|
| 5 | add 5 | – | 5 | 5 |
| 5 1 | add 1 | – | 1 | 1 |
| 5 1 4 | add 4 | – | 1 | 1 |
| 1 4 3 | add 3; 5 leaves: *turn over* | from 1: 1, from 4: 3, from 3: 3 | – | 1 |

Each value is added once and turned over once: O(1) on average per row, whatever the width. [`SlidingAggregate`](../../src/execution/window_executor.cpp#L23) does this; it is the same trick as "a queue made of two stacks".

## 10.8 Subqueries

| Kind | Example | How it runs |
|---|---|---|
| Not correlated | `id IN (SELECT customer FROM o)` | once; the result is kept |
| Correlated | `EXISTS (SELECT 1 FROM o WHERE o.customer = c.id)` | again for each outer row |

A correlated one is a nested loop in disguise: *n* · *m*. Good optimisers turn it into a *semi-join*; Slate does not. In the plan it can be recognised by `with #0.0` and `(outer 0 id)`: the value passed in.

## 10.9 NULL and three-valued logic

A comparison with NULL is neither true nor false but *unknown*. `WHERE` keeps only what is true.

| AND | T | F | U |
|---|---|---|---|
| **T** | T | F | U |
| **F** | F | F | F |
| **U** | U | F | U |

**The trap.** `x NOT IN (1, 2, NULL)` is never true: it means `x<>1 AND x<>2 AND x<>NULL`, and the last part is unknown. Slate does this right, as the standard demands, and people are surprised by it in every database.

## 10.10 Writing

`UPDATE t SET id = id + 1` finds rows and changes them. If it changed each at once, a row might move forwards in the index, and be found *again*, and again. This is the **Halloween problem**, named after the day in 1976 on which it was found at IBM.

Slate collects all affected rows first and then changes them. Simple and certain; it needs memory for all of them.

The order for a new row: types and defaults, `NOT NULL`, `CHECK`, uniqueness, foreign keys, heap, indexes. If one step fails, the whole statement is undone through the log, up to its savepoint.

## 10.11 Common mistakes

1. *"`LIMIT` makes every query fast."* Not over a sort. In Slate, not over an index scan either (R-17).
2. *"The hash join is always faster."* Not for three rows, and not for `<`.
3. *"`WHERE` and `HAVING` are the same."* Before and after grouping.
4. *"`SELECT` is evaluated first, since it comes first."*

## 10.12 Exercises

1. Write `Filter` and `Limit` with the interface of 10.3, over a scan of a `std::vector<Row>`. 40 lines.
2. Write the hash join with `std::unordered_map`. What do you do with NULL?
3. What does `ORDER BY x LIMIT 10` cost with a complete sort, and with a heap of ten? *(O(n log n) and O(n log 10).)*
4. Sorting with less memory: design an *external merge sort*. For 100 GB with 1 GB of memory, how many passes? *(100 sorted runs, then one merge of 100: two.)*
5. How would vectorisation change `Next()`? *(It returns a batch; each expression is a loop over an array.)*
