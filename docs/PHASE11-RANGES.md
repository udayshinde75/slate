# Range scans

**466 tests passing.**

```
.explain SELECT n FROM t WHERE n > 2
  (project #0.0 (filter (> #0.0 2) (index-scan t using i (2, +inf))))

.explain SELECT n FROM t WHERE n BETWEEN 2 AND 4
  (project #0.0 (filter (between #0.0 2 4) (index-scan t using i [2, 4])))
```

The printed bounds use interval notation, so an exclusive bound is visibly different from an
inclusive one -- which is the distinction most likely to be wrong and hardest to see in a result set.

## How it works

Seek to the lower bound, walk the leaf chain, **stop at the upper bound**. The chain is ordered, so
nothing past the bound can qualify and the scan does not read on.

Bounds are compared as **encoded bytes**. That is precisely the guarantee the key codec was built to
provide -- `sign(memcmp(EncodeKey(a), EncodeKey(b))) == sign(SqlCompare(a, b))` -- so the range scan
needs no type knowledge at all. It is the first place that property pays for itself outside the
codec's own tests.

Handled: `>`, `>=`, `<`, `<=`, `BETWEEN`, two conjuncts merging into one interval (`n > 2 AND n < 6`),
and reversed operands (`6 < n` becomes `n > 6`, flipping the operator with the operands).

## Only the leading column

`(a, b)` is sorted by a then b, so a range on `a` is one contiguous run of leaves -- but a range on
`b` is scattered across every distinct `a`. Ranging on a non-leading column needs a different access
path, so the planner does not attempt it.

## RIDs are materialised, not streamed

The tree's iterator holds page latches, and holding one while fetching heap rows would mean a latch
spanning arbitrary I/O -- the hazard `REVIEW-lock-wiring.md` called out. Collecting the RIDs first is
the simple correct answer at this size; streaming needs a latch-free iterator.

## The bug: correct answers from dead code

`ThePlannerChoosesARangeScan` failed while **every result-checking test passed**.

`TryIndexScan` began with:

```cpp
if (equalities.empty()) return nullptr;
```

A range predicate has no equalities, so the function returned before reaching the range branch. That
code was unreachable from the moment it was written -- and every range query silently full-scanned
while returning **exactly the right rows**.

The smoke test through the CLI showed correct output for eight range queries and gave no hint. Only
an assertion about the *plan* caught it.

**The lesson: for an optimizer, testing results is not enough.** A missing optimization produces
correct answers, so the test has to assert the shape of the plan. `.explain` existing as a first-class
command is what made that assertion cheap to write.

## Not done

Prefix matches on composite indexes, index-only scans (returning columns from the index without
touching the heap), and a cost model -- the planner still uses an index whenever it *can*, which is
a heuristic rather than a decision.
