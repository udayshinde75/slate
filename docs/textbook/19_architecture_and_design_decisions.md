# 19. Architecture and design decisions

Every decision that shapes Slate: what it is, why it was made as far as that is *known*, what else would have been possible, and when the other way would be better.

## 19.1 How to read this chapter

Three kinds of statement are strictly separate:

- **Recorded:** a reason that the project itself gives, with the place.
- **Inferred:** what I conclude from the code. Always marked.
- **Assessment:** my own opinion.

Where nothing is recorded, this sentence stands: *"Original design rationale not recoverable from the available source."*

**A caution about the sources.** `docs/design/` was written *before* the code, and says so. It shows what was intended, not always what was built. The table in 19.29 lists the differences.

---

## 19.2 An embedded library, no server

**What.** Slate runs inside your process. **Problem.** How do programs reach the database?

**Recorded.** `docs/design/README.md`: "ships as both an embeddable library (SQLite-shaped) and a standalone server (later phase)". The server was not built.

| | Embedded | Server |
|---|---|---|
| Call | a function, ~µs | network, ~50–500 µs |
| Several programs | no | yes |
| Your program crashes | the database with it; recovery | unaffected |
| To install | nothing | a service |
| Users and rights | none | needed |

**Better the other way** as soon as two programs or two computers need the data. **Assessment.** Right as a first step; everything a server needs underneath is there. But for an embedded library, `abort()` on an internal error is hard: it takes the user's program with it.

## 19.3 Pages, not a memory image

**What.** Everything lies in pages of 8 KiB, read through a pool. **Problem.** Data may be larger than memory.

**Recorded.** 06 §4 compares "page-based" with "in-memory" and chooses pages, as the subject the project wants to teach and since size is then not limited by memory.

**Alternatives.** Everything in memory with a log (Redis, VoltDB): 10 to 100 times faster per operation, as long as it fits. **Why 8 KiB?** The design names 8,192 as the default and 4 to 32 KiB as possible. *Original design rationale not recoverable from the available source.* Inferred: PostgreSQL's value; a tree of three levels then covers over a hundred million keys, a calculation the design makes with this number. **Assessment.** Good. The unmentioned price is torn pages (R-5), since drives guarantee 4 KiB.

## 19.4 One file for everything

**Recorded.** 06 §4: one file against one per table; one file wins for simplicity of copying and opening. **Advantages.** One thing to copy; one lock; the free list serves all tables. **Disadvantages.** `DROP TABLE` does not make the file smaller; tables cannot be placed on different drives. **Better the other way** with very large databases. **Assessment.** Right for an embedded database.

## 19.5 Rows, not columns

**Recorded.** 06 §4, row store against column store. **Reason:** the target is single records (OLTP). [Section 6.6](06_storage_engine.md) compares both. **Better the other way** for analysis. **Assessment.** Right. It limits what vectorising (19.21) could bring.

## 19.6 Slotted pages with stable addresses

**What.** A RID never changes, even if the row moves. **Problem.** Every index stores RIDs.

**Recorded.** 02 §3.2 "RIDs must be stable", README "RID stability": "If a row could move and invalidate its RID, finding the affected index entries would mean reading every index."

| Alternative | Advantage | Disadvantage |
|---|---|---|
| Index holds the primary key (InnoDB) | rows may move freely | each lookup walks two trees |
| Correct all indexes on a move | no second page access | expensive updates |
| Versions in the heap (PostgreSQL) | MVCC | every update makes index entries, except HOT |

**Performance.** At most one page more for moved rows. **Memory.** 4 bytes per row, for ever for deleted ones (R-27). **Assessment.** Well chosen and well tested. What is missing is `VACUUM`.

## 19.7 24 bytes of row header, reserved

**Recorded.** 02 §3.3: fields for `xmin`, `xmax` and a pointer to an older version, for MVCC later. They have stayed unused. 06 §4 names the reason for reserving them now: the risk of "rewriting due to an early wrong decision", answered by "three reserved-fields decisions: MVCC tuple header, B-link node fields, batch-shaped executor interface". **Cost.** 24 bytes per row; with a mean row of 73 bytes, a third. **Assessment.** Reserving space in a file *format* is sensible, since changing it later is expensive. But the format has a version number, and Slate already converts older files. I would add the bytes when they are needed.

## 19.8 A checksum in every page

**Recorded.** 02 §1.3; README, "What corruption looks like". **Alternatives.** None (SQLite by default); in the file system (ZFS). **Cost.** About 1 µs per page read or written; in addition, unnecessarily, after each change in memory. **Assessment.** Right. CRC32C because processors have an instruction for it.

## 19.9 `memcpy` instead of structs on pages

**Recorded.** page_layout.h; README "no struct casts, no alignment assumptions". **Reasons.** No undefined behaviour; the format does not depend on the compiler. **Cost.** None at run time; more to write. **Assessment.** Right, and rarer than it should be.

## 19.10 Two header copies

**Recorded.** 02 §1.2, database_header.h. **Alternative.** Record header changes in the log as well: then allocation would be recoverable, and no free page would be lost in a crash. **Assessment.** The two copies are simple and right. That the *free list* is not logged is the weaker part of the decision: it costs lost pages and extra syncs (R-10).

## 19.11 An own buffer pool, no `mmap`

**Recorded.** 02 §6. The strongest reason is the order "log first", which `mmap` cannot promise. [Section 7.2](07_buffer_pool.md). **Better the other way** for read-only data. LMDB shows that `mmap` with shadow pages works well too. **Assessment.** Right for a system with a write-ahead log.

## 19.12 LRU-K as the default

**Recorded.** ADR-0002, with measurements that I could repeat exactly. **Problem.** A scan evicts what everybody needs.

**Alternatives recorded there:** LRU ("sequential flooding costs it 2.5x hit rate on the scan workload"), CLOCK ("inherits the same blind spot"), 2Q and ARC (more complex, once patented).

**Not recorded:** why the period is 8. *Original design rationale not recoverable from the available source.* Inferred: a small number that covers "read the header, then the body" of one operation. **Better the other way.** In very large pools with many threads CLOCK, since a hit is one bit and no lock. **Assessment.** The best-documented decision in the project: a question, a measurement, an improvement, the same measurement.

## 19.13 A pool divided into shards

**Recorded.** 02 §6.1: one latch would be the bottleneck. The comment in the code explains the hash: "Plain `page_id % shards` clusters badly".

**Not recorded:** the numbers (64 frames per shard, at most 16 shards per core). *Original design rationale not recoverable from the available source.* Inferred: so small that searching a shard is cheap, so many that two threads seldom meet. **Disadvantage.** One shard can be full while others are empty. **Assessment.** Good. A fallback to another shard would remove the disadvantage at the price of a harder invariant.

## 19.14 Reading without a pin

**Recorded.** Commit `8b8eec9` "Make index lookups scale with threads", comments in frame.h and read_marks.h, two models in `scripts/checks/`. **Problem.** Counting readers is a write to shared memory.

| Alternative | Advantage | Disadvantage |
|---|---|---|
| *Optimistic latches* with a version number (LeanStore) | simpler; no marks | reads data that may be changing: a data race by the C++ standard |
| Epochs | cheap | one slow reader holds up everything |
| Keep the inner nodes separately in memory | fastest | another structure to keep right |

**Maintainability.** The most difficult code in the project, about 60 lines, whose correctness rests on an argument. **Assessment.** Justified, because a measurement came first. I would add a model in a real checker.

## 19.15 B+ tree, not LSM

**Recorded.** 02 §7.1 and 06 §4: reading, ranges, the classical structure to learn. **Better the other way** when far more is written than read. **Assessment.** Right for the purpose.

## 19.16 Keys as comparable bytes

**Recorded.** b_plus_tree.h: "KeyCodec has already reduced every schema, direction and null placement to bytes, so there is exactly one comparison function." **Alternative.** Compare by type. **Advantage.** The tree knows no SQL and is tested with bytes. **Disadvantage.** Text gets longer, integers one byte; collation by language would be hard. **Assessment.** Excellent. The best single decision in the index module.

## 19.17 One structure change at a time, on copies

**What.** Splits and merges take one mutex per tree and work on copies.

**Recorded.** b_plus_tree.h: "Shipping a coarse lock you can measure beats shipping a fine one you cannot yet trust." The comment calls it "step two of three"; the third would have been a B-link tree.

**Concurrency.** Splits queue up; with one split per ~270 inserts that hardly matters. *Removals* all queue up, which matters more. **Cost.** 8 KiB copied twice per page. **Assessment.** A model of good judgement: simple, strongly exception-safe, atomic for recovery. I would let removals that need no merge go the optimistic way first.

## 19.18 The catalog in ordinary tables

**Recorded.** ADR-0003, catalog.h. **Reasons.** No new code for durability and recovery; can be queried; transactional `CREATE TABLE` "almost by accident".

**The chicken and the egg.** To read a table one needs its description, which is in a table. Solved by schemas built into the program and one number in the file's header.

**Alternative.** A serialised block: less elegant, needs recovery of its own. **Price.** Recovery must run *before* the catalog can be read, so it may know nothing about types. **Assessment.** Right, and the recorded reasoning is convincing.

## 19.19 A parser by hand, with Pratt

**Recorded.** parser.h, 03 §2, 06 §4: error messages, SQL's awkward grammar, no tool in the build. [Section 9.8](09_sql_parser.md). **Better the other way** if several people change the grammar often. **Assessment.** Right. R-36 shows the price: ambiguities are not reported.

## 19.20 The binder makes the plan directly

**What.** Names, types and choice of access path in one pass.

**Recorded.** 03 §4 planned the opposite: a logical plan, rewriting rules, then a physical plan. *Original design rationale not recoverable from the available source* for not doing so. Inferred: with few choices to make, a second stage seemed unnecessary. Alternative explanation: time.

**Disadvantages.** No place for predicate pushdown, join reordering, or `WHERE` conditions as join keys (R-39); conditions are bound twice (R-16). **Assessment.** The decision I would revise first. It is behind most slow queries.

## 19.21 Row by row

**Recorded.** executor.h: "WHY THE ITERATOR MODEL … operators compose without knowing about each other … The known cost is one virtual call per row per operator." 06 §4 estimates vectorised execution at about ten times faster for analysis. **Assessment.** Right for the purpose. The comment that `Next` "does not have to change" for batches is optimistic: every operator would.

## 19.22 Costs in page reads

**Recorded.** ADR-0006, unusually open: which three mistakes the first version had, and which numbers are guesses. On ranges it says: "the planner rarely picks an index for one. That is defensible and it is a guess standing in for a histogram."

**Verified:** not rarely but *never*, at any size (R-21). **Assessment.** Counting pages is right. The ADR's own method, "printing the model's decisions across table sizes", applied to ranges, would have shown it.

## 19.23 Two-phase locking on whole tables

**What.** S or X on a table until the end. **Problem.** Isolation.

**Recorded.** The design wanted the opposite. 06 §4 lists "serializable-only 2PL" as the *rejected* alternative to MVCC, since with MVCC "readers don't block writers; what people actually want". REVIEW-lock-wiring.md says of *scans*: "The table-level lock is the right default: a scan reads everything". For *writes* locking the whole table there is no recorded reason. *Original design rationale not recoverable from the available source.* Inferred: CHANGELOG 1.0 reports that "two connections could overwrite each other's changes. Nothing took table locks", and locking the table was the quickest complete repair. Evidence: row locks, intention locks and the adapter exist, complete with tests, and are not connected. Alternative explanation: phantoms, which row locks alone do not prevent.

| | Whole table | Row locks | MVCC |
|---|---|---|---|
| Writers per table | 1 | many | many |
| Readers wait for writers | yes | for some rows | no |
| Phantoms | impossible | need range locks | prevented by snapshot |
| Code | little | + ~1,000 lines (my estimate) | + several thousand |

**Assessment.** A good choice for correctness, and the greatest limit in practice. A writer keeps the table locked during its sync.

## 19.24 Finding deadlocks, not preventing them

**Recorded.** 04 §4.4 and 06 §4: detection against wait-die and wound-wait; detection aborts only when there really is a circle. The timeout is "a backstop, not the primary mechanism". **Assessment.** Right. The graph must follow the granting rule (R-6). With so few locks per transaction, one could search at once when starting to wait, instead of every 100 ms.

## 19.25 Write-ahead log with ARIES

**Recorded.** 04 §6–7 and 06 §4, against shadow paging. **Reasons.** Large transactions, small writes, classical. **Alternatives.** [Section 13.10](13_write_ahead_logging.md). **Assessment.** Right, and implemented cleanly. Two deviations hurt: no checkpoint beside running transactions (R-22), no page images (R-5).

## 19.26 The LSN is a place in the file

**Recorded.** ADR-0004: "seeking to an LSN is a `pread`, comparing LSNs is comparing positions". It describes three mistakes that arose from mixing up beginning and end of a record. **Alternative.** A running number, with a table from number to place. **Assessment.** Right. I would go one step further than the ADR and make beginning and end two *types*, so that the compiler finds the mix-up.

## 19.27 Full syncs on macOS, one file for both systems

**Recorded.** ADR-0001, 0005, 0007: three decisions in a row, each correcting the last. First macOS only; then Linux only, as the macOS code had never been compiled; then one file with branches. **Assessment.** The final state is right. The way there is worth telling: "A file that never breaks the build is a file nobody is building." And yet CI has no macOS to this day.

## 19.28 `Status` instead of exceptions

**Recorded.** status.h and 01 §8: what the user can cause is no exception; the API must let none escape. **Alternatives.** [Section 3.1](03_cpp_foundations.md). **Assessment.** Right in a system where every path has to be thought through. The second half of the rule was not implemented (R-38).

## 19.29 Smaller decisions

| Decision | Reason | Assessment |
|---|---|---|
| Arena for syntax trees | Recorded, 03 §2.2: speed, all die together | Good; use `std::pmr` today |
| `std::deque` for the texts of a row | Recorded, executor.h: addresses must not move | Right; one buffer with offsets would be faster |
| `std::map` in joins and groupings | *Original design rationale not recoverable from the available source.* Inferred: results in a fixed order make tests simple | Replace by a hash table |
| Right side of a join is stored | *Original design rationale not recoverable from the available source.* Inferred: a `LEFT JOIN` is simplest that way | Choose by size |
| Scans copy the page | Recorded, README: "copies each page once and reads its rows from the copy" | Very good |
| Leaf split at 90% when appending | Recorded, measured in the notes | Very good |
| Views stored as text | *Original design rationale not recoverable from the available source.* Inferred: the parser exists already | Good; needs care when renaming |
| `EXPLAIN` as an S-expression | *Original design rationale not recoverable from the available source.* Inferred: easy to compare in tests | Fine for tests, hard to read for people |
| `flock` on the database | Recorded in the comments | Right |
| Every statement is bound anew | *Original design rationale not recoverable from the available source.* Inferred: no plan can become outdated | A plan cache would save most of a short statement's time |
| Only the standard library in the engine | *Original design rationale not recoverable from the available source.* (For the parser alone it is recorded, 03 §2: "no build-step dependency".) Inferred: learning, and an easy build | Right for the purpose |

## 19.30 Planned and built

| Planned in `docs/design/` | Built |
|---|---|
| MVCC, snapshot isolation | No |
| Row locks in use | Written, not connected |
| B-link tree | No; counter instead |
| Free space map | No (R-8, R-32) |
| Background writer | No |
| Fuzzy checkpoints | Record types only |
| Statistics, histograms | Number of rows |
| Rewriting rules, join orders | No |
| Values larger than a page | No |
| Vectorised execution | No |
| Fuzzing | No |
| Script that checks the layers | No |
| Server | No |
| No merging in the tree on deletion | Built all the same |

**Assessment.** To leave things out is no fault. The kernel, storage, log, recovery and transactions, was completed and tested instead of beginning everything. In an interview, know this table: "what did you decide *not* to build, and why" is a favourite question.

## 19.31 Three decisions to defend

If there is time for only three, take those with a recorded reason, a measured result, *and* a known limit:

1. **LRU-K with the cold list** (19.12): question, measurement, idea, measurement.
2. **Splits on copies with one log record** (19.17): simplicity as a means to correctness.
3. **The catalog in tables** (19.18): one decision that gave three properties for nothing.

And one to criticise yourself: **the binder that plans** (19.20).
