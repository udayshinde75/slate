# Concurrent B+ tree: steps one and two of three

**325 tests passing, TSan clean.** The tree is now safe under concurrent writers. It is not yet fast
under them, and the distinction is the point of this note.

## The falsifier came first

`tests/stress/btree_concurrency_test.cpp` was written to FAIL, and did:

```
the tree is structurally invalid: Corruption: leaf 5 key at or above its upper separator
1 of 2000 successfully inserted keys cannot be found
```

**The failure mode is not a crash.** It is a key that was inserted successfully and then cannot be
found, alongside a tree that no longer satisfies its own invariants. A test asserting only "no
crash" would have passed against a tree losing data, which is why every assertion here is about the
data: keys retrievable, leaf chain agreeing with point lookups, `Validate()` clean.

## The defect

`DescendToLeaf` takes a **read** latch per level and releases each as it moves down. `Insert` then
re-fetches the leaf with a **write** latch. Between those two acts the leaf can split, merge, or be
reused for a different key range -- so the writer mutates a page its descent never selected.

## The fix, and why it is deliberately coarse

A tree-wide `recursive_mutex` held across descent **and** mutation, in `Insert` and `Remove`.
Readers are unaffected: they take page latches only and still run fully concurrently.

This is **step one of three**. The design calls for latch crabbing (hold the parent until the child
is proven safe), then optimistic descent (read latches down, write latch on the leaf, restart
pessimistically if it would split), then B-link (high keys and right-links, so a split never needs
the parent's latch at all). Each is a real improvement and each is a place to get concurrency subtly
wrong.

Shipping the coarse lock now is the honest order: it is correct, it is verified, and it gives
crabbing a baseline to beat. A fine-grained scheme with no measured predecessor is a scheme whose
value nobody can state.

**Recursive** because `SplitLeafAndInsert` calls `InsertIntoParent`, which recurses toward the root,
and root replacement re-enters through `root_changed_`.

**Held by `unique_ptr`** because a mutex member makes `BPlusTree` non-movable, and `Create()` returns
`Result<BPlusTree>` by value. The compiler caught that immediately.

## Verification

- Concurrency test passes: 4 threads x 500 interleaved inserts, all retrievable, `Validate()` clean,
  leaf chain agreeing with point lookups.
- Readers running against a splitting writer never lose a key that predated them.
- **Mutation-tested.** Removing the latch from `Insert` reproduces the original corruption --
  "170 of 2000 successfully inserted keys cannot be found". The lock is load-bearing.
- **TSan clean**, which for concurrency work is the verification that counts.

## The baseline benchmark, and why it produced almost nothing

`benchmarks/micro/btree_concurrency_bench.cpp` measures three curves that should behave differently
once latch crabbing lands: inserts (serialized today, should scale after), lookups (page latches
only, should already scale), and a 90/10 mixed workload.

**The development container has one hardware thread.** On one core every "speedup" column measures
context-switch overhead, and a serialized writer is indistinguishable from a concurrent one --
nothing was going to run in parallel either way. The first run duly produced a table showing 0.75x
to 1.02x across all three, which looks like a finding and is noise.

The benchmark now **refuses to print those tables** below 4 cores and says why. A baseline that
cannot detect the thing crabbing is meant to change is worse than no baseline: it would let a
regression pass as a result.

### What one core CAN measure honestly

The uncontended cost of the latch, which is a genuine regression risk independent of parallelism:

| keys | with latch | without latch | cost |
|---|---|---|---|
| 50,000 | 749 ns/insert | 737 ns | +12 ns |
| 200,000 | 769 ns | 749 ns | +20 ns |
| 500,000 | 868 ns | 814 ns | +54 ns |

Roughly **2%**, which is the right order for an uncontended `std::mutex`. The safety fix is not being
paid for out of single-threaded throughput. (The rise with tree size is the extra descent level, and
appears in both columns.)

Measured by removing the latch, rebuilding, and putting it back -- the same mutation technique used
to prove the latch is load-bearing for correctness.

## Step two: optimistic descent

The tree-wide latch is now taken only by writers that actually **restructure**. Since an insert
splits roughly once per (fanout/2) inserts, the overwhelming majority of writes never touch it.

```
optimistic:   read-latch down, write-latch the leaf, mutate, done
pessimistic:  leaf full, or leaf no longer covers the key
              -> release everything, take the structure latch, re-descend
```

**Restart rather than upgrade.** `std::shared_mutex` has no atomic upgrade, so upgrading means
release-then-reacquire -- after which the page may have changed anyway, which is exactly the
descent/mutation gap that made step one necessary. Restarting is both simpler and correct.

**`LeafCoversKey` is what makes the optimistic path safe.** `DescendToLeaf` releases each level's
read latch as it goes, so the leaf it names may have split before we write-latch it -- and the half
we hold may no longer own the key. Checking the key against the leaf's last entry (unless it is the
rightmost leaf) answers that locally, using the invariant the split already maintains.

`Remove` still takes the latch unconditionally. Proving a delete will not rebalance requires reading
the node's occupancy, which is the same read the optimistic path would redo under the lock -- so
optimistic delete is a later refinement with a much smaller payoff than optimistic insert.

## Two data races, found by TSan, that the tests did not catch

Both suites **passed** while both races were present. This is the case for running TSan on
concurrency work rather than trusting a green suite.

**1. `root_page_id_` was a plain `page_id_t`.** Every descent reads it; a root split writes it. The
writer holds the structure latch and the readers deliberately do not -- that is the point of the
optimistic path -- so this was a genuine race.

Now `std::atomic<page_id_t>`, relaxed. Relaxed is sufficient because the value is a page id and
everything reached through it is protected by that page's own latch, which supplies the ordering. A
stale root sends a reader down a subtree that is still valid, and `LeafCoversKey` catches the case
where the key has moved. Making it atomic also forced an explicit move constructor, since
`std::atomic` is not movable -- the same lesson the mutex taught in step one.

**2. The concurrency test captured its loop variable by reference.** `[&]` on `for (int r = ...)`
races with the loop that increments `r`. A reminder that a concurrency test is concurrent code and
gets no exemption.

## Status

- 325 tests passing.
- **TSan clean across all 52 concurrency tests** (B+ tree, lock manager, deadlock, isolation,
  transactions).
- Both `std::map` shadow models still pass, so the optimistic path did not change single-threaded
  semantics.

## What is NOT verified

**That any of this is faster.** The development container has one hardware thread, so the scaling
benchmark refuses to run and there is no baseline. Optimistic descent is verified *correct* and
verified *race-free*; its performance claim is unmeasured.

Run `btree_concurrency_bench` on the real machine to get the numbers. Expect insert throughput to
scale where step one did not, and lookup throughput to be unchanged.

## Step three, not done

B-link: high keys and right-links so a split never needs the parent's latch at all, letting splits
proceed concurrently with descents. Worth doing only after the benchmark shows where the structure
latch actually hurts.
