# Note on provenance, 2026-08-01

The working tree at the end of this session contains **311 passing tests**, including
`tests/unit/concurrency/isolation_test.cpp` and a fully lock-wired `TableHeap`.

**Part of that was not produced in the session that wrote this note.** The same thing happened in
phase 5 (see `PHASE5-PROVENANCE.md`): the environment carried edits from outside the session's view.

What is certain, because it was run:

- `ctest`: **311/311 passing**
- `TableHeap` calls the lock interface at 7 sites
- `isolation_test` covers: insert takes table + row locks; concurrent writers to one row are
  serialised; readers and writers conflict; READ UNCOMMITTED takes no shared locks; READ COMMITTED
  releases them immediately; REPEATABLE READ holds them to commit; commit releases locks; concurrent
  updates never interleave

What is **not** certain: nobody has read the lock-wiring line by line. It passes a suite that
exercises the right properties, which is real evidence, but it is not review.

## How the session ended

An attempt to wire locks into `TableHeap` collided with a partially-applied version of the same work
already present in the tree — a dangling `RowLockInterface` type declared nowhere, and call sites
using three different naming conventions at once (`LockRowExclusive`, `LockRowForWrite`,
`ReleaseRowAfterRead`). The result was a build that would not compile.

Rather than keep patching a tree that could not be fully accounted for, the working directory was
replaced with the last archived state. That state turned out to be further along than the one being
patched.

**The broken interleaved tree was left at `/home/claude/slate-broken`** for comparison, and is not
part of this archive.

## What to do next

1. ~~Read the lock wiring.~~ **Done** -- see `REVIEW-lock-wiring.md`. The design is sound; two
   defects found, neither caught by the suite: an inverted lock/latch ordering in `InsertTuple`
   (latent, backstopped by the lock timeout) and **table scans took no locks at all** — a dirty read at
   every isolation level. **Both are now fixed** (317 tests). Scans take a table-level S lock;
   the insert path acquires its row lock non-blockingly, so it never waits beneath a page latch.
2. **Run `./scripts/verify-mac.sh` on the M2.** Still the highest-value single action in the project:
   `file_handle_darwin.cpp` has never been compiled, and every durability claim rests on
   `F_FULLFSYNC`, which has never executed.
3. ~~Read the four B+ tree files.~~ **Done** — see `REVIEW-btree.md`. Well built, but **the tree
   logs nothing**, so a crash leaves the heap recovered and its indexes not, which is silent wrong
   answers on every subsequent index scan. Log index operations before adding concurrency to them.

4. ~~The acceptance test for index logging fails correctly.~~ **Done: it passes.** The B+ tree now
   logs entry changes and redo-only SMO records, and `index_crash_test` is green (318 tests).
5. ~~Index root persistence.~~ **Done: 322 tests green**, including a root split surviving a SIGKILL
   with all 4000 keys reachable. Note the caveat in REVIEW-btree.md: a mutation test showed the
   `kCatalogTxnId` exemption I added is **not** what fixed it and is currently untested.

6. ~~Log the rest of the catalog.~~ **Done: 323 tests.** DDL survives a crash -- a table created and
   then SIGKILLed comes back with its schema and a usable heap. The `kCatalogTxnId` exemption is now
   **verified by mutation** (removing it makes the test fail), resolving the caveat from step 5.

7. **macOS removed; Linux is the target.** See ADR-0005, which supersedes ADR-0001. All 323 tests now
   run against the platform that ships. Two defects surfaced immediately: a `-Werror` multi-line
   comment, and a **heap-use-after-free in `TransactionManager::Abort`** that a passing test had been
   hiding -- see `REVIEW-transaction-lifetime.md`.

8. **Concurrent B+ tree, step one of three: done.** 325 tests, TSan clean. A tree-wide write latch
   held across descent and mutation; readers unaffected. Verified by a falsifier that failed first
   and by mutation. See `PHASE8-CONCURRENT-BTREE.md`.

9. **Baseline benchmark written; it cannot run here.** The dev container has ONE hardware thread, so
   every scaling number is context-switch noise. The benchmark refuses to print scaling tables below
   4 cores rather than emit a misleading baseline. It does measure the uncontended latch cost:
   **~2%**, which is the right order for a `std::mutex` and confirms safety was not bought with
   single-threaded throughput.

10. **Optimistic descent done (step two of three).** The structure latch is now taken only by writers
    that restructure. TSan found two real races that the passing tests missed -- an unsynchronised
    `root_page_id_`, and a by-reference loop capture in the test itself. 325 tests, TSan clean across
    52 concurrency tests. **Correctness verified; performance NOT measured** -- this container has one
    core.

11. **Phase 9 started: the lexer is in.** 341 tests. `slate_parser` depends only on `slate_common`,
    so it is fuzzable in isolation -- 20,000 random byte strings per run, in 40ms. See
    `PHASE9-STATUS.md`.

12. **Parser done.** 366 tests, ASan clean. Pratt expressions + recursive-descent statements ->
    arena-allocated AST, with an S-expression printer for golden tests. Found and fixed a
    use-after-MOVE: `ParseResult` held the SQL as a `std::string` member and was returned by value,
    so SSO relocated the buffer and every token view dangled. Now a `unique_ptr<std::string>`.

13. **Binder done.** 400 tests, ASan clean. Names resolve to positions, types are checked, and the
    plan pipeline mirrors SQL's evaluation order. Most tests assert *errors*, since everything the
    binder rejects parses perfectly. Joins/GROUP BY/INSERT..SELECT return explicit "not implemented".

14. **Executor done -- SQL in, rows out.** 423 tests, ASan clean. Volcano iterators, three-valued
    logic verified against the cases that catch most engines, and the Halloween Problem handled by
    collecting RIDs before mutating. See `PHASE10-STATUS.md`.

15. **Aggregates done.** 434 tests, ASan clean. COUNT/SUM/AVG/MIN/MAX, GROUP BY, HAVING,
    COUNT(DISTINCT). NULL semantics verified against the cases that catch most engines, and the
    grouped-query rule rejects bare non-key columns.

16. **Joins done.** 446 tests, ASan clean. INNER/LEFT/RIGHT/FULL/CROSS via nested-loop, columns
    resolved to flat offsets, outer-join NULL semantics verified. Non-equi conditions work, which is
    why nested-loop came before hash join.

17. **Database facade + slate-cli done.** `Database`/`Connection` with autocommit, explicit
    transactions, and an interactive shell with aligned output. 446 tests still pass.

18. ~~Multi-row VARCHAR corruption.~~ **FIXED** (449 tests). `Row::owned_strings` was a
    `std::vector<std::string>`; reallocation invalidated every borrowed `string_view`. Now a
    `deque`, and `Row` is move-only so the compiler catches the copy that was doing the same damage
    in `CollectTargets`. Cause proven by mutation, and the previous session's analysis was wrong on
    two counts -- both corrected in `BUG-multirow-varchar.md`.

19. **Indexes are now used by queries.** 458 tests. CREATE INDEX with backfill, planner selection on
    equality predicates, and maintenance on INSERT/UPDATE/DELETE. Two bugs caught by the CLI and by a
    test before its assertion ran -- see `PHASE11-STATUS.md`.

20. **Range scans done.** 466 tests. `>`, `>=`, `<`, `<=`, `BETWEEN`, merged conjuncts, reversed
    operands. Caught a bug where the range branch was unreachable and every range query silently
    full-scanned while returning correct answers -- see `PHASE11-RANGES.md`. **For an optimizer,
    assert the plan, not just the results.**

21. **Next:** prefix matches on composite indexes, index-only scans, a cost model, hash join, or
    subqueries. Still open: `btree_concurrency_bench` needs a multi-core machine, and B-link waits on
    those numbers.

**Still outstanding:** run `btree_concurrency_bench` on the real machine. B-link (step three of the
concurrent tree) is deferred until those numbers say where the structure latch actually hurts.
4. Then: the concurrent B+ tree — latch crabbing, optimistic descent, B-link. Largest remaining piece
   of phase 8 and the one the roadmap flags as highest risk.
