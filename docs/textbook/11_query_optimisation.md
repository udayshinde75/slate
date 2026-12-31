# 11. Query optimisation

Many ways lead to the same answer; which one is fast? **Files:** `src/planner/`. **Before this:** [execution](10_query_execution.md).

## 11.1 The problem

SQL says *what*. For three tables there are at least 12 orders of joining, for each join two methods, for each table one or more indexes. The best and the worst can differ by a factor of a million.

**Intuition.** A navigation system. It knows the roads, estimates the time for each, and proposes the least. It can only be as good as its map.

Three parts, in every system:

1. **Rules** that are always right: filter early, leave out columns nobody wants.
2. **Alternatives,** and a way of listing them.
3. **Costs,** which rest on estimates of how many rows there will be.

## 11.2 What Slate does

Honestly: little. The [`Binder`](../../src/planner/binder.h#L57) makes one plan, in one pass, in the order in which the query was written.

| Technique | Slate |
|---|---|
| Choose an index for `WHERE column = value` | yes, by cost |
| Several columns of an index, ending in a range | yes |
| Range alone | considered, never chosen (R-21) |
| Index for `ORDER BY … LIMIT` | yes, by rule |
| Reading only the index (*index-only*) | yes |
| Leave out a sort that is not needed | yes |
| Hash join for equality in `ON` | yes |
| Hash join for equality in `WHERE` | **no** (R-39) |
| Move conditions below a join (*predicate pushdown*) | no |
| Reorder joins | no |
| An index in a join | no |
| Turn correlated subqueries into joins | no |
| Statistics | the number of rows, nothing else |

The design document planned rewriting rules, dynamic programming for join orders, and histograms. None was built. So **the person who writes the query is the optimiser.**

**Why it is like this, structurally.** Names, types and access path are all decided in *one* walk through the syntax tree. There is no moment at which the whole query lies on the table and could be rearranged. The first step towards an optimiser would be to separate the two: first a logical plan, then transformations of it.

## 11.3 Costs

[`CostModel`](../../src/planner/cost_model.h#L48) counts in *pages read*. That is the classical measure, since a page from the disk costs a thousand times as much as a calculation.

> scan = pages of the table
>
> index = height + touched pages × *m*,  where *m* = 1 + 3 · (1 − touched / pages)

*m* stands for the price of jumping around: 4 for a single page among many, 1 if nearly all are read.

**How many rows?** This is *selectivity*, the share that remains. Slate knows only the number of rows, so it takes fixed values:

| Condition | Rows |
|---|---|
| equality | 1 |
| open range, `>` | 30% |
| closed range, `BETWEEN` | 10% |

PostgreSQL does the same if it has no statistics, with 0.5% for equality and for ranges.

**Calculated example.** One million rows, 20,001 pages, height 2.49:

| Condition | Rows | Pages touched | Index | Scan | Choice |
|---|---|---|---|---|---|
| `id = 7` | 1 | 1 | 2.49 + 4.0 = 6.5 | 20,001 | index |
| `id BETWEEN 5 AND 6` | 100,000 | 20,001 | 2.49 + 20,001 = 20,003.5 | 20,001 | **scan** |

The second line is **R-21**. With 50 rows to a page, 10% of the rows are always at least as many as the pages; so the model believes that every page is touched, and the scan wins by the height of the tree. That holds for *every* size. Two rows are wanted, a million are read.

**The lesson.** Each part of the calculation is plausible. The result is a rule that says "never". When you write a cost model, look at where the decision *changes*: is there an input for which the other side wins?

**The next step** would be small: for `BETWEEN 5 AND 6` on an integer column, at most two values are possible, and the index is unique. That is an *upper limit* that needs no statistics.

## 11.4 Which index fits

An index on (a, b, c) is sorted by a, then b, then c, like a telephone book by surname and first name.

| Condition | Usable part |
|---|---|
| `a = 1` | a |
| `a = 1 AND b = 2` | a, b |
| `a = 1 AND b > 2` | a, and a range in b |
| `a = 1 AND c = 3` | only a |
| `b = 2` | nothing |
| `a > 1 AND b = 2` | a range in a; b does not help |

The rule: *equalities from the left, then at most one range.* [`Binder::TryIndexScan`](../../src/planner/binder.cpp#L1527) looks for that.

**The condition is still checked on each row.** The index only makes the amount smaller. That way a mistake in choosing the index part can make a query slow, but not wrong.

**Index-only.** `SELECT id FROM c WHERE id = 7`: everything needed is in the index, and the table is never visited. Slate recognises this *after* the choice, so it does not influence it.

## 11.5 Join orders

For *n* tables there are (2n − 2)! / (n − 1)! orders: 12 for three, 1,680 for five, 17.6 billion for ten.

**Dynamic programming** (Selinger and others, 1979, System R): the best plan for {A, B, C} consists of the best plan for two of them plus the third. So one computes the best plan for all pairs, then all triples, and so on: 2ⁿ sets rather than *n*! orders. For ten tables about 1,000.

**Trace.** A has 1,000,000 rows, B 1,000, C 10. A–B and B–C are connected, each B has one C, each A one B, and a condition leaves 1 row of C.

| Set | Best | Rows |
|---|---|---|
| {A, B} | A ⋈ B | 1,000,000 |
| {B, C} | B ⋈ C | 100 |
| {A, C} | product | 1,000,000 |
| {A, B, C} | (B ⋈ C) ⋈ A | 100,000 |

Written as `A JOIN B JOIN C`, Slate first makes a million rows and then throws nine tenths away.

## 11.6 What you can do as the author of a query

1. Write joins with `ON`, never with a comma.
2. Put the most selective table first.
3. Put the *larger* table on the left: the right one goes into memory.
4. For a range on a large table, add an equality, if there is an index for both.
5. `EXPLAIN`, and look for `(get big_table)` where you expect `index-scan`.

## 11.7 How a real optimiser would be built here

In the order of use per effort:

| | Work | Gain |
|---|---|---|
| 1 | Take equalities between two tables out of `WHERE` into the join | R-39: from product to hash join |
| 2 | Move conditions on one table below the join | less to join; indexes become usable |
| 3 | Limits for ranges on integers | R-21 |
| 4 | Store the smaller side of a hash join | memory |
| 5 | Index nested loop join | a few rows with a large table |
| 6 | Statistics: distinct values, histograms | all estimates |
| 7 | Join order by dynamic programming | from three tables on |

Steps 1 to 4 need no statistics. Together they are about a week of work, and more useful than step 7.

**A caution for step 2:** with outer joins it is not always allowed. `a LEFT JOIN b … WHERE b.x = 1` may move the condition only after turning the join into an inner one. A test against SQLite with random queries is the best protection.

## 11.8 Why estimates go wrong

Even in the best systems. `city = 'Paris' AND country = 'France'`: with 1% and 5%, the usual assumption of *independence* gives 0.05%; the truth is 1%. In a chain of joins the errors multiply. Leis and others (*How Good Are Query Optimizers, Really?*, VLDB 2015) found errors of a factor of 1,000 and more in commercial systems, and concluded that good estimates matter more than a good cost formula.

## 11.9 Common mistakes

1. *"The cost is a time."* It is a number for comparing two plans.
2. *"An index scan always beats a table scan."* With a third of the rows it reads more pages, in a worse order.
3. *"An index on (a, b) helps for b."*
4. *"The optimiser finds the best plan."* It avoids the worst.

## 11.10 Questions

1. *When does the first query on a table take long?* If its `WHERE` could use an index, Slate counts all rows once, by a complete scan.
2. *What is a covering index?* One that contains all columns a query needs.
3. *Why is `WHERE id + 1 = 8` slow?* The left side is not a column, so the index does not fit. Write `id = 7`.
4. *How would you test an optimiser?* Same query with and without index, and compare the results: Slate's tests do that. For the *choice*: compare estimated with measured costs.
