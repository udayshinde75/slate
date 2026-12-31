# 12. Transactions and locking

Several people at once, and every one as if alone. **Files:** `src/concurrency/`, [`database.cpp`](reference/src/api/database.cpp.md). **After this:** [the log](13_write_ahead_logging.md).

## 12.1 The problem

100 euros from account A to account B are two `UPDATE`s. Three things can go wrong: the program stops between them; somebody looks in between; two transfers read the same balance and one is lost.

A **transaction** is a group of statements for which the database promises four things, *ACID*:

| | Promise | Who keeps it in Slate |
|---|---|---|
| **A**tomicity | all or nothing | the log: undo |
| **C**onsistency | the rules hold afterwards | constraints; the rest is your business |
| **I**solation | as if one after the other | locks |
| **D**urability | committed remains | the log: redo, and `fsync` |

## 12.2 What can go wrong without isolation

| Name | What happens |
|---|---|
| **Dirty read** | T2 reads what T1 has written; T1 is rolled back. T2 has seen something that never was |
| **Non-repeatable read** | T1 reads a row twice, T2 changes it in between |
| **Phantom** | T1 counts the rows with `v > 5` twice; T2 *inserts* one in between |
| **Lost update** | Both read 100; one writes 90, the other 80. One change is gone |
| **Write skew** | Two doctors are on duty; each sees that the other is there, and both sign off |

The SQL standard names levels according to the first three. The highest, `SERIALIZABLE`, promises: the result is the same as in *some* order one after another.

**Formally.** Write `r1(x)` for "T1 reads x", `w2(x)` for "T2 writes x". Two operations are in *conflict* if they belong to different transactions, concern the same thing, and at least one writes. Draw an arrow T1 → T2 if an operation of T1 comes before one of T2 that conflicts with it. **The schedule is serialisable (in conflict terms) exactly if this graph has no circle.**

*Example, lost update:* `r1(x) r2(x) w1(x) w2(x)`. r1 before w2: T1 → T2. r2 before w1: T2 → T1. A circle: not serialisable.

## 12.3 Two-phase locking

**The rule.** Before reading, a shared lock (S); before writing, an exclusive one (X). And: *after releasing the first lock, never take another.* So there is a phase of growing and one of shrinking.

**Why does this give serialisability?** Assign to each transaction the moment at which it holds all its locks. If there is an arrow T1 → T2, T1 has released a lock that T2 took afterwards; so T1's moment lies before T2's. A circle would mean that a moment lies before itself.

**Strict.** Slate releases *everything only at the end*. Two reasons. Nobody reads what may yet be rolled back: no dirty read, no chain of rollbacks. And nobody can overwrite what an undo would have to restore.

| | S | X |
|---|---|---|
| **S** | together | wait |
| **X** | wait | wait |

There are also *intention locks*, IS, IX and SIX, for databases that lock rows: "somewhere below me I hold a lock". Slate knows them; SQL uses only S and X on tables.

## 12.4 Slate locks whole tables

`UPDATE t SET … WHERE id = 7` locks all of `t` until the commit.

| Advantage | Disadvantage |
|---|---|
| Simple, and simple to prove right | One writer per table |
| No phantoms: nobody can insert | A long query stops all writers |
| One lock per table instead of a million | A long transaction stops everyone |
| | Deadlocks by "read, then write" |

**Phantoms are the subtle point.** With row locks you lock the rows that *are there*. The one that someone inserts later is locked by nobody. The remedy would be locks on ranges of the index (*next-key locks*). Whole-table locks solve it as a by-product.

**DDL.** Each statement holds S on the catalog, `CREATE` and `DROP` take X. So a `CREATE TABLE` waits for *every* open transaction, even one that has nothing to do with it.

## 12.5 The lock manager

For each table a queue. A request is granted if

1. it is compatible with all *granted* ones, **and**
2. no incompatible one is waiting *ahead* of it.

**Why the second?** T1 reads. T2 wants to write, and waits. T3, T4, T5 … want to read, and would be compatible with T1. If they were let through, T2 would wait for ever: *starvation*.

**Trace.**

| Event | Queue (✓ = granted) |
|---|---|
| T1 wants S | S₁✓ |
| T2 wants X | S₁✓ X₂ |
| T3 wants S | S₁✓ X₂ S₃ |
| T1 ends | X₂✓ S₃ |
| T2 ends | S₃✓ |

**Fast readers.** Every statement needs S on the catalog. If all went through the queue's mutex, all threads would meet there. So a reader puts its number in one of 32 *slots*, each on its own cache line, and then looks at whether anyone wants more than S. A writer first announces itself, and then reads the slots. "Write first, then look", as with the unpinned reads in [chapter 7](07_buffer_pool.md); [`LockManager::TryShareWithoutQueue`](../../src/concurrency/lock_manager.cpp#L47).

## 12.6 Deadlock

A program with two connections, real output:

```text
-- circle
    0 ms  A  BEGIN                 ok
    0 ms  A  UPDATE x SET n = 2    ok
   24 ms  B  BEGIN                 ok
   25 ms  B  UPDATE y SET n = 3    ok
             A  UPDATE y …         (waits for B from about 50 ms)
             B  UPDATE x …         (waits for A from about 85 ms)
   98 ms  B  UPDATE x SET n = 3    Deadlock: transaction 7 aborted (deadlock) while waiting
                                   for table 100; the whole transaction was rolled back
   98 ms  A  UPDATE y SET n = 2    ok
  101 ms  A  COMMIT                ok
```

```mermaid
flowchart LR
  A((A)) -- "waits for y" --> B((B))
  B -- "waits for x" --> A
```

**Four conditions** must all hold (Coffman, 1971): exclusive use, holding while waiting, no taking away, a circle. Breaking one is enough.

| Method | Breaks | Price |
|---|---|---|
| Take all in a fixed order | the circle | the order must be known beforehand |
| **Detect and abort** (Slate) | no taking away | a thread; one loses its work |
| Wait-die, wound-wait | the circle, by age | aborts without need |
| Timeout | holding while waiting | how long? |

**Slate.** Every 100 ms a thread builds the graph "who waits for whom" and looks for a circle by depth-first search. The youngest transaction in it is aborted: it has probably done the least. A timeout, 30 s, is the safety net. *Within* one statement tables are locked in ascending order, so a single statement cannot cause a circle with another single one.

**Why all of B is rolled back,** not just the statement: A waits for `y`, which B has held since its *first* statement.

### The upgrade

```text
-- upgrade
    0 ms  A  SELECT n FROM x       ok
   21 ms  B  SELECT n FROM x       ok
             A  UPDATE x …         (waits for B from about 50 ms)
   85 ms  B  UPDATE x SET n = 5    TxnAborted: another transaction is already upgrading its lock …
   85 ms  A  UPDATE x SET n = 4    ok
```

Both hold S and want X. Each waits for the other to give up its S, which happens only at the end. No waiting could help, so the second is aborted *at once*.

This is the most frequent deadlock in practice: read, calculate, write. **Remedy:** begin with the `UPDATE`. Other systems have `SELECT … FOR UPDATE`; Slate does not.

**Whoever uses transactions must be able to repeat them.**

```cpp
for (int attempt = 0; attempt < 5; ++attempt) {
  const slate::Status s = Transfer(connection);   // BEGIN … COMMIT
  if (s.ok()) return s;
  const auto code = s.code();
  if (code != slate::StatusCode::kDeadlock && code != slate::StatusCode::kLockTimeout &&
      code != slate::StatusCode::kTxnAborted) return s;      // a real error
}
```

### What the detector does not see (R-6)

It draws arrows only to those who *hold* a lock. But by rule 2 above, a request also waits for others *in the queue*. A circle that contains such an arrow is not found; the timeout ends it after 30 s. *When you change the rule for granting, change the graph too.*

## 12.7 Commit and rollback

**Commit** ([`TransactionManager::Commit`](../../src/concurrency/transaction_manager.cpp#L29)):

1. Append COMMIT to the log.
2. Flush the log up to there. **Now it is committed.**
3. Release the locks.
4. Append TXN-END, without waiting.

**Rollback** ([`TransactionManager::Abort`](../../src/concurrency/transaction_manager.cpp#L64)):

1. Take back every change, the newest first; for each write a *compensation record* (CLR).
2. Append ABORT.
3. Release the locks, TXN-END.

**Why the newest first?** Slot 5: 10 → 11 → 12. Backwards: 12 → 11 → 10. Forwards you would end at 11.

**When only one statement fails,** the same happens up to its beginning: an unnamed savepoint. The transaction goes on.

## 12.8 Crash at an exact point

| Crash | On the disk | After recovery |
|---|---|---|
| in the middle of an `UPDATE` | perhaps some log records | undone |
| after 1, before 2 | COMMIT perhaps | whatever the log says; nobody was told "done" |
| after 2, before 3 | COMMIT | committed; locks were only in memory |
| after 3 | the same | committed |
| during a rollback | some CLRs | undoing goes on where it stopped |

[Chapter 14](14_crash_recovery_and_aries.md) shows this by experiment, for every point.

## 12.9 The alternative: MVCC

*Multi-version concurrency control.* An `UPDATE` does not overwrite, it makes a new version, and the old one remains. Each transaction sees the versions that were valid at its beginning.

| | Two-phase locking (Slate) | MVCC |
|---|---|---|
| Reader and writer | exclude each other | **do not disturb each other** |
| Memory | one version | several; must be cleaned up |
| Serialisable | for nothing | extra effort: write skew |
| Reading | takes a lock | decides for each version whether it is visible |
| Used by | SQL Server by default, Db2 | PostgreSQL, Oracle, InnoDB, SQLite in WAL mode (readers keep a snapshot) |

Slate's row header has had fields reserved for it from the beginning. The design planned "snapshot isolation later". For most uses it would be the greatest step forward.

## 12.10 Common mistakes

1. *"A transaction protects from other transactions."* Only if the isolation level does. In many systems, the default is lower than one thinks. In Slate it is always the highest.
2. *"A deadlock is a bug in the database."* It is a consequence of locking. The bug is a program that does not repeat.
3. *"Locks and latches are the same."* [Section 2.12](02_architecture.md).
4. *"Release the lock as soon as you are done with the row."* Then an undo would overwrite someone else's work.
5. *"The C in ACID is like the C in CAP."* It is not.

## 12.11 Exercises

1. Is `r1(x) w2(x) w2(y) r1(y)` serialisable? *(T1 → T2 by x, T2 → T1 by y: no.)*
2. Write a lock manager with S and X for one table, with a queue. Test: writers do not starve.
3. Add deadlock detection. Then construct R-6.
4. Which locks would `UPDATE t SET v = v + 1 WHERE id = 7` need with row locks? What about the index?
5. Design MVCC for Slate: what goes into the 24 bytes of the header? When may a version be deleted?

## 12.12 Questions

1. *Ten threads insert into one table. How many commits per second?* About one per sync: the lock is held until the sync is done. On ten tables, group commit helps.
2. *How would you make that faster without row locks?* Release the lock *before* the sync (*early lock release*) and let a reader's commit wait for its predecessor's sync.
3. *Why can the detector work without stopping everything?* Under strict 2PL, "Ti waits for Tj" ends only when Tj ends. In a circle nobody ends, so a circle once seen stays.
