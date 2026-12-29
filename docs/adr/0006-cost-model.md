# ADR-0006: A cost model in page reads

## Status
Accepted (2026-08-09).

## Context
The planner had accumulated real choices -- sequential scan, index lookup, range scan, forward or
reverse -- and took **the first option that fit**. That is correct when one option exists and wrong
as soon as two do: an index scan matching most of a table is slower than reading the table, because
it walks two structures instead of one and fetches rows in index order rather than sequentially.

## Decision
Cost is measured in **page reads**. That is the unit that actually varies between plans; CPU per row
is roughly constant across access methods, so counting it adds noise rather than signal.

`TableStats` holds a row count and a page count, and nothing else. Column histograms would refine
selectivity and are a later change.

## The three corrections that made it work

The first version rejected every index at every scale -- worse than having no model. Three bugs, each
found by printing the model's decisions across table sizes rather than by reading the code:

**1. Random reads were charged per ROW, not per PAGE.** An equality lookup on a million rows cost
40,000 reads against a 20,001-read scan. Matching rows land on at most `min(rows, pages)` distinct
pages, and that ceiling is what makes an unselective scan lose while a selective one wins.

**2. Equality selectivity was a FRACTION.** At 1%, an equality on a million rows estimates 10,000
matches, so an index never won at exactly the scale where it matters most. An equality on an indexed
column returns roughly the same handful of rows whatever the table size, so it is now a **fixed row
count**. This was the single most important fix.

**3. The random penalty did not fade.** Charging 4x regardless made a 30% range cost four times a
full scan, so no range ever used an index -- the case ranges exist for. The multiplier now decays as
the fraction of the table touched grows: fully selective stays random, fully unselective is
sequential.

## Consequences

The planner now distinguishes cases it previously could not. On a 400-row table:

```
SELECT n FROM t WHERE id = 200   ->  (index-scan t using idx 200)
SELECT n FROM t WHERE id > 5     ->  (get t)
```

**Seven existing tests failed, and the model was right.** They asserted an index is chosen on a
5-row table -- which fits in one page, so a scan genuinely is cheaper. Rather than weaken the model
until it made wrong choices, `Binder::BindForcingIndexes` was added for tests, so index *mechanics*
can be exercised on tables too small to justify an index on merit. The alternative -- building
thousand-row fixtures for every index test -- would have made the suite slow to protect a number
that is a guess anyway.

## What is a guess, stated plainly

- `kRandomPageMultiplier = 4.0` -- a stand-in for the sequential/random gap, not a measurement. It is
  the one constant here that should be **calibrated against the benchmark** rather than reasoned
  about.
- `kRangeSelectivity = 0.30` -- the textbook default, pessimistic for the common case. With it, a
  range costs about the same as a full scan, so the planner rarely picks an index for one. That is
  defensible and it is a guess standing in for a histogram.
- `CostModel::Gather` walks the heap counting rows, O(pages), once per planned statement. Affordable
  here and clearly not at production scale, where counters are maintained by DML and refreshed by
  ANALYZE. It is a placeholder that is **correct, not fast**.

The tests pin down the *decisions* -- equality beats a scan on a large table, a scan wins on a tiny
one, sorting is never free -- rather than the numbers, so the constants can be calibrated without
rewriting the suite.
