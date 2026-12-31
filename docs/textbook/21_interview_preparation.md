# 21. Interview preparation

Questions that come from *this* implementation, at four levels. **How to use it:** cover the answer, speak yours aloud, compare. Then read the code named. An answer you cannot show in the source is one you do not own.

Each question has: what is being **tested**, the **answer** as you might give it, what goes **deeper**, the **code**, what comes **next**, and what people often get **wrong**.

## 21.1 Your two-minute introduction

> "Slate is a relational database engine in C++20, about 26,000 lines, embedded like SQLite. A statement goes through a hand-written Pratt parser, a binder that chooses an index by cost, and a row-at-a-time executor. Underneath are slotted pages, a B+ tree and a sharded buffer pool with LRU-K. Commits go through a write-ahead log with group commit, and recovery follows ARIES. Transactions are serialisable by two-phase locking on whole tables.
>
> What I find most interesting is not a feature but the mistakes. For instance, a page could be in memory twice after a latch was released during I/O. And I know its limits: one writer per table, no statistics, no protection against torn pages."

**Why the last sentence?** It shows judgement, and steers the questions towards ground you know.

**If somebody asks who wrote it,** answer exactly as it was, including which help you had. The project's notes are open about what was taken over and reviewed later. The purpose of this book is that you can explain every line; that is a different claim from having typed each, and an honest one.

---

# Level 1: Junior

### Q1. What happens when I run `SELECT name FROM t WHERE id = 7`?

**Tested:** an overview of the whole.
**Answer.** The lexer cuts words, the parser builds a tree. The binder looks up `t`, `name` and `id`, checks types and compares the cost of the index with a table scan. The table is locked, shared. The index gives the row's address, the heap fetches the page through the buffer pool, the filter checks once more, the projection takes `name`.
**Deeper.** Why check again? The index only narrows; correctness never rests on it.
**Code.** [`Connection::ExecuteLocked`](../../src/api/database.cpp#L256), [`Connection::RunStatement`](../../src/api/database.cpp#L211).
**Next.** "When is the lock released?" At the end of the transaction; here, at once.
**Wrong.** "The parser checks whether the table exists."

### Q2. What is a page, and why not read single rows?

**Tested:** understanding of storage.
**Answer.** A block of 8 KiB, the unit of reading and writing. A drive needs about as long for 100 bytes as for 4 KiB, so one takes the neighbours along.
**Deeper.** Larger pages make trees flatter, but increase what is written for a small change and the risk of torn pages.
**Code.** [`PageHeader`](../../src/storage/page/page_layout.h#L81), [`DiskManager::ReadPage`](../../src/storage/disk/disk_manager.cpp#L182).
**Wrong.** "Because the operating system requires it."

### Q3. Why does a row have an address that survives moving it?

**Tested:** indirection as an idea.
**Answer.** Indexes store the address (page, slot). The slot contains the position. When the row moves within the page, only the slot changes. If it moves to another page, the slot holds the new address.
**Deeper.** Never more than one hop, since the *original* slot is corrected.
**Code.** [`SlottedPage::Compact`](../../src/storage/page/slotted_page.cpp#L427), [`TableHeap::UpdateTuple`](../../src/storage/table/table_heap.cpp#L256).
**Next.** "Why not reuse slots of deleted rows?" An old index entry could lead to a stranger.

### Q4. What is RAII? Show it in your project.

**Tested:** basic C++.
**Answer.** An object takes a resource in its constructor and gives it back in its destructor, so on every path. [`PageGuard`](../../src/buffer/page_guard.h#L26) releases the pin, [`ReadPageGuard`](../../src/buffer/page_guard.h#L78) the latch and then the pin.
**Deeper.** The order: latch first, or the frame could be reused while latched.
**Next.** "What if releasing fails?" A destructor cannot report. So `Database` also has `Close()`.
**Wrong.** "RAII is about memory."

### Q5. `unique_ptr`, `shared_ptr`, plain pointer: when which?

**Answer.** `unique_ptr`: one owner. Plain: I use it, someone else keeps it alive. `shared_ptr`: when really nobody knows who will be last. In Slate ownership is a tree; `shared_ptr` appears in two places: the state shared by `Database` and its `Connection`s, and the plan of a subquery inside an expression.
**Code.** [`Engine`](../../src/engine/engine.h#L50): the order of members is the order of destruction, reversed.

### Q6. What does an index cost?

**Answer.** Space, and time at every write: each insert goes into every index, with its own log record. Slate also takes the root of the tree's lock for splits.
**Deeper.** An index that is never used only costs.
**Wrong.** "Nothing, it only makes things faster."

### Q7. `WHERE` or `HAVING`?

**Answer.** `WHERE` filters rows before grouping, `HAVING` groups afterwards. In the plan there are two filters, one below and one above the aggregate.
**Code.** [`Binder::BindPlainSelect`](../../src/planner/binder.cpp#L1733).

### Q8. What is `NULL = NULL`?

**Answer.** Unknown, and `WHERE` keeps only true. So `x NOT IN (1, NULL)` never matches anything.
**Wrong.** "True" or "false".

---

# Level 2: Intermediate

### Q9. Why a B+ tree and not a hash table or a binary tree?

**Tested:** choosing a data structure.
**Answer.** On disk the number of *pages* counts. A binary tree needs 27 steps for 100 million keys, a B+ tree with 600 children three, two of which are in memory. A hash table finds one key even faster, but knows neither ranges nor order.
**Deeper.** The values are only in the leaves, so inner nodes are wide, and the leaves are chained for ranges.
**Code.** [`BPlusTree::FindLeaf`](../../src/index/b_plus_tree.cpp#L310), [`EncodeKey`](../../src/index/key_codec.cpp#L79).
**Next.** "And an LSM tree?" Better for writing, worse for reading.
**Wrong.** "Because it is balanced." So is a red-black tree.

### Q10. Insert into a full leaf. What happens?

**Answer.** Divide the entries including the new one, right half into a new page, its first key goes up as a signpost. If the parent is full, the same there. If the root splits, the tree grows by a level, at the top.
**Deeper.** A leaf *copies* its key up, an inner node *moves* it. Slate splits at 90% when appending, which made 782 leaves instead of 1,407 in the benchmark.
**Code.** [`BPlusTree::SplitLeafAndInsert`](../../src/index/b_plus_tree.cpp#L409), [`BPlusTree::InsertIntoParent`](../../src/index/b_plus_tree.cpp#L490).
**Exercise.** Draw A F M T, insert P.

### Q11. How does LRU-K differ from LRU, and why did you choose it?

**Answer.** LRU looks at the last use, LRU-2 at the last but one. A page used only once goes first. So a table scan cannot evict the hot pages. In the project's benchmark with scans: 31.7% against 23.2% hits at 2,000 frames.
**Deeper.** Uses in quick succession count as one.
**Code.** [`LruKReplacer::Evict`](../../src/buffer/replacer/lru_k_replacer.cpp#L90).
**Next.** "Its cost?" See Q25.
**Wrong.** "It counts accesses." That is LFU, which never forgets.

### Q12. What is the difference between a pin and a latch?

**Answer.** A pin keeps the page in memory, a latch keeps its contents from changing. A pin is a counter, a latch a shared mutex.
**Next.** "One without the other?" Pin without latch yes, latch without pin never.

### Q13. What does write-ahead mean, exactly?

**Answer.** No changed page may reach the *disk* before the log record of the change. In memory, Slate changes the page first and then writes the record. The pool enforces the rule by comparing the page's LSN with how far the log is durable.
**Code.** [`BufferPoolShard::FlushFrameLocked`](../../src/buffer/buffer_pool_manager.cpp#L86), [`TableHeap::LogAndStamp`](../../src/storage/table/table_heap.cpp#L47).
**Wrong.** "The record must be written before the page is changed in memory."

### Q14. How can 16 threads commit 3,000 times per second if the drive does 350 syncs?

**Answer.** Group commit. While one syncs, the others append and wait; the next sync covers all. Measured: eight commits per sync with 16 threads.
**Deeper.** Why eight and not sixteen? Those just woken miss the sync that starts then.
**Next.** "And on one table?" Nothing gained: the table lock is held until after the sync.
**Code.** [`LogManager::FlushLocked`](../../src/recovery/log_manager.cpp#L165).

### Q15. Find the deadlock.

*T1 reads x, T2 reads x, T1 writes x, T2 writes x.*
**Answer.** Both have S and want X; each waits for the other's S. Slate notices the second upgrade and aborts it at once.
**Next.** "How would the user avoid it?" Begin with the `UPDATE`; and always be able to repeat a transaction.
**Code.** [`LockManager::Acquire`](../../src/concurrency/lock_manager.cpp#L128).

### Q16. Explain Pratt parsing in one minute.

**Answer.** Every operator has a number. `Expr(min)` reads an operand and then takes operators as long as they bind at least as strongly as `min`; the right side is read with the operator's number plus one. One function and one table instead of a function per level.
**Deeper.** Plus one makes it left-associative.
**Exercise.** Trace `a - b * c - d`.
**Code.** [`Parser::ParseExpr`](../../src/parser/parse_expression.cpp#L121).

### Q17. Why `memcpy` and not a cast?

**Answer.** Alignment, aliasing rules, and padding. `memcpy` of four bytes compiles to one load.
**Code.** [`LoadU32`](../../src/storage/page/page_layout.h#L32).
**Wrong.** "The cast is faster."

### Q18. A query is slow. What do you do?

**Answer.** `EXPLAIN`, look for `get` where I expect `index-scan`, and for `join:CROSS`. In Slate I know some causes by heart: a range alone never uses an index; a join with a comma is a product; the right side of a join is held in memory.
**Next.** "And if the plan is good?" Hit rate, waiting for locks, a profiler, in this order.

---

# Level 3: Senior

### Q19. An operation fails halfway. Choose one and go through it.

**Tested:** precision about states.
**Answer (split of a leaf).** All pages concerned are latched and *copied*. The work is done on the copies. If something fails, for instance no page can be allocated, the copies are thrown away, new pages given back, and the tree is untouched. If all succeeds, *one* log record with all images is written, then the copies are put in. If the log write fails, still nothing has changed.
**Deeper.** The strong guarantee: everything that can fail comes before the first visible change.
**Code.** [`StructureChange::Install`](../../src/index/b_plus_tree.cpp#L160).
**Next.** "And a statement that fails at row 60 of 100?" The log chain is undone back to the statement's beginning. The transaction goes on.
**Wrong.** "Then we roll back", without saying from where the old state comes.

### Q20. Show me a race you had, and how it is prevented.

**Answer (page in memory twice).** A thread misses page 7, picks a dirty victim, releases the latch to write it. Meanwhile another thread loads page 7. The first comes back, does not look again, and loads it a second time. Changes to one copy are lost. Repair: after taking the latch again, repeat all checks.
**Deeper.** It is no data race; ThreadSanitizer cannot see it. The test stops the writer by a hook.
**Code.** [`BufferPoolShard::FetchPage`](../../src/buffer/buffer_pool_manager.cpp#L144); commit `b9ea0f2`.
**Next.** "Where else do you release a lock and go on?" In the log manager, and in the lock manager while waiting.

### Q21. The power fails exactly here. What is on the disk?

*Between the sync of the COMMIT and the release of the locks.*
**Answer.** The transaction is committed; the locks were only in memory. Its pages may be old. Redo repeats the changes from the log.
*During the sync?* The record is there completely or not. If its checksum is wrong, it does not count. The user had not been told "done".
**Deeper.** I cut a real log at each record and in the middle of each: the result changes at exactly one place, the last byte of COMMIT ([section 14.4](14_crash_recovery_and_aries.md)).
**Code.** [`TransactionManager::Commit`](../../src/concurrency/transaction_manager.cpp#L29), [`RecoveryManager::Analyze`](../../src/recovery/recovery_manager.cpp#L32).
**Next.** "What if the flush *reports an error*?" Then nobody knows. The engine stops and lets recovery decide.

### Q22. Why does ARIES repeat changes that it then undoes?

**Answer.** So that undo finds exactly the state in which the changes were made. If only the winners were repeated, some pages would contain losers' changes and others not.
**Deeper.** Compensation records are repeated too and never undone, so a crash during recovery makes progress.
**Code.** [`RecoveryManager::Redo`](../../src/recovery/recovery_manager.cpp#L174), [`RecoveryManager::Undo`](../../src/recovery/recovery_manager.cpp#L342).
**Wrong.** "Redo the committed, undo the rest."

### Q23. Why is undo of an index insert done through the tree?

**Answer.** The key may have been moved to another page by a split of another transaction. Redo goes by page, as at that moment of history the key *was* there; undo goes by key, as it must find where it is *now*.
**Code.** [`Engine::UndoIndexRecord`](../../src/engine/engine.cpp#L128).

### Q24. What is the most serious bug you know of in your system?

**Tested:** honesty and depth. *Everyone asks this in some form.*
**Answer.** "Opening a file that is not a Slate database damages it. `Open` is a factory that returns an error; the half-built object is destroyed; its destructor closes the file, and closing writes a header. The repair is one line: `closed_` starts as true. The deeper reason is that with factories instead of throwing constructors, destructors must expect half-built objects. The tests checked that opening *fails*, not that the file stays *unchanged*."
**If it has been repaired by then,** say so, and tell it as a story.
**Alternatives:** R-1 (a full leaf with one live entry), R-35 (expressions compared by printed text).
**Code.** [`DiskManager::~DiskManager`](../../src/storage/disk/disk_manager.cpp#L26).

### Q25. Improve an algorithm. What did you do?

**Answer (LRU-K).** The first version searched all frames for the greatest distance, O(n) per eviction. Observation: any page with fewer than two uses comes before all others, and among those the oldest. A linked list of these in order gives the victim in O(1). At 2,000 frames about 28 times faster, hit rates identical to the last digit.
**Deeper.** It grows with *n*: 10 times at 500, 80 at 8,000. And after dividing the pool into shards of 64 frames it matters much less.
**Next.** "How do you know that the results are the same?" Same sequence of accesses, compare hit rates; and a random test against the simple version.
**Wrong.** Giving "28x" without a size.

### Q26. Ten writers on one table. What happens?

**Answer.** They queue up. The table lock is held until the log is synced, so about one commit per sync: some 300 per second here.
**Improvements, by effort:** (1) put several rows in one transaction; (2) release locks before the sync and make dependants wait for it; (3) row locks; (4) MVCC.
**Deeper on (2).** If the machine crashes, all who read the unsynced data were not yet confirmed either, since their COMMIT lies later in the same log.
**Deeper on (3).** Then phantoms return, and one needs range locks; Slate's row lock code exists but has a known defect (R-34).

### Q27. How would you handle several terabytes?

**Answer, in the order in which things break:**
1. The page number holds up to 32 TiB. Fine.
2. *Opening*: the first insert walks the whole table (R-8). A terabyte has 134 million pages: hours. Needs a free space map.
3. *Planning*: the first query counts all rows by a scan. Store the number.
4. *Ranges* scan everything (R-21). Statistics.
5. *Sorting and joining* are done in memory only. External merge sort, partitioned hash join.
6. *Recovery*: log in memory (R-22). Checkpoints and an iterator.
7. `DROP TABLE` syncs per page: 3 ms × 134 million is 4 to 5 days (R-10).
8. Then parallel scans, partitions, compression.
**Tested:** whether you calculate or recite. Give numbers.

### Q28. How do several transactions work on the same row?

**Answer.** Not at the same time: the first writer locks the table until its commit. The second waits, then sees the new value. So no lost update.
**Next.** "Two increments, `UPDATE t SET n = n + 1`?" Second waits, reads 11, writes 12. **"And read, then calculate in the program, then write?"** Both read under S; one is aborted at the upgrade and must repeat.
**Deeper.** Under snapshot isolation the second would be refused or would see an old value, depending on the system.

### Q29. How do you test the buffer pool on its own?

**Answer.** With a disk manager on a temporary file, or a replaced one. (1) Random fetches against a map as a model. (2) A pool of a few frames, so that evictions are the rule. (3) A log interface that writes down calls, to check "log first". (4) Hooks that stop a write, for the races. (5) At the end all pins must be zero.
**Code.** [`buffer_pool_test.cpp`](reference/tests/unit/buffer/buffer_pool_test.cpp.md), [`LogFlushInterface`](../../src/buffer/log_flush_interface.h#L14).

### Q30. What are the limits of your system?

**Answer.** One process. One writer per table. DDL waits for everyone. Joins in the written order, no index in joins. Everything that sorts must fit in memory. No protection against torn pages. The log is emptied only in a quiet moment.
**Then add** which one you would lift first and why: torn pages, since it concerns the promise of durability.

### Q31. Why does your destructor order matter?

**Answer.** The pool writes dirty pages in its destructor and asks the log first. If the log died earlier: use after free, at closing time, blamed on another test. Members die in reverse order of declaration, so the order in [`Engine`](../../src/engine/engine.h#L50) is part of its correctness.

### Q32. `Status` or exceptions?

**Answer.** `Status`: every error path is visible in the signature, and in a database error paths are where data gets lost. Price: noise in the code, helped by a macro.
**Deeper.** `bad_alloc` still exists. The design wanted the API to catch it; the code does not (R-38).
**Wrong.** "Exceptions are slow." If nothing is thrown they are the faster of the two.

---

# Level 4: Advanced systems

### Q33. Why `seq_cst` in your unpinned reads? Would acquire/release do?

**Answer.** No. The reader writes its mark and then reads whether the page is still allowed; the writer forbids and then reads the marks. That is a write followed by a read of *another* place, and release/acquire does not order that. Both could miss each other. On my computer I counted it with a small program: 5 of 400,000 rounds with release/acquire, none with `seq_cst`.
**Deeper.** Even x86 reorders exactly this, since a write waits in the store buffer while a later read overtakes it.
**Code.** [`BufferPoolManager::TryReadUnpinned`](../../src/buffer/buffer_pool_manager.h#L133), [`Frame::StopUnpinnedReads`](../../src/buffer/frame.h#L59).
**Next.** "Which of your accesses may be weaker?" Removing the mark: release. The table of hints: acquire. The counters: relaxed.

### Q34. Compare this with optimistic lock coupling.

**Answer.** There, a node has a version number. The reader notes it, reads, and compares. It never writes, not even a mark of its own; that is faster. But it reads bytes that may be changing at that moment: in C++ a data race unless every read is atomic, and all it computes must survive nonsense. With marks the writer waits until readers are gone, so data is always whole.

### Q35. Prove that strict two-phase locking gives serialisable schedules.

**Answer.** Order transactions by the moment at which each holds all its locks. If Ti comes before Tj in a conflict, Tj took a lock that Ti had released before; so Ti's moment is earlier. A circle in the conflict graph would be a moment earlier than itself.
**Next.** "And phantoms?" The proof speaks of things that can be locked. A row that does not exist yet is none, unless one locks the table or the range.

### Q36. Can your deadlock detector report a deadlock that is none?

**Answer.** It locks the queues one after another, so its graph is not a snapshot. Still, under strict 2PL an edge Ti → Tj disappears only when Tj ends or Ti gives up. In a circle nobody ends. So all edges of the circle exist together at the end of the search.
**And the reverse, can it miss one?** Yes: it draws no edge to those who wait *ahead* in the queue (R-6). The timeout ends those after 30 s.
**Code.** [`LockManager::BuildWaitsForGraph`](../../src/concurrency/lock_manager.cpp#L268).

### Q37. Design a checkpoint that does not stop anyone.

**Answer.** (1) Write CHECKPOINT-BEGIN. (2) Copy the table of open transactions with their last LSN, and that of dirty pages with the first LSN since they became dirty (*recLSN*). (3) Write both in CHECKPOINT-END, sync, put its LSN into the header. Analysis starts there, redo at the smallest recLSN; undo may have to go further back, to the beginning of the oldest open transaction. The log may be cut before the smaller of the two.
**In Slate** one must first: note the recLSN in the frame; take the content latch in `FlushFrameLocked` (R-33); find a way to cut the front of a log whose LSN is a place in the file. `origin` already helps there.
**Next.** "And torn pages?" The first change to each page after a checkpoint logs a full image.

### Q38. How would you add MVCC?

**Answer.** Header: who created, who deleted, pointer to the older version; 24 bytes are reserved. Each transaction receives a snapshot: which numbers were finished when it began. Reading: go along the versions to the first visible one, no locks. Writing: a new version, still with an exclusive lock on the row, "first updater wins". Then cleaning: a version may go when no snapshot can see it.
**What becomes hard.** Indexes contain entries for several versions; index-only scans must ask whether a row is visible. Uniqueness is to be checked against versions of unfinished transactions. Write skew is possible; for serialisability one needs SSI.
**Order.** Snapshot and visibility first, with whole-table write locks as now. Already then readers no longer wait. Row locks later.

### Q39. What does `fsync` guarantee? Where can it fail you?

**Answer.** On return the data should be on stable storage. Exceptions: on macOS the drive's cache is not emptied, one needs `F_FULLFSYNC`; after an error Linux may forget which pages were bad, so a second call "succeeds"; a new file's *name* needs a sync of the directory; and drives may lie.
**In Slate:** first error remembered for ever; directory synced after creating and renaming. Weak spots: a silent fallback to plain `fsync` on some file systems.
**Code.** [`FileHandle::Sync`](../../src/storage/disk/file_handle_posix.cpp#L161), [`LogManager::Reset`](../../src/recovery/log_manager.cpp#L312).

### Q40. How do you test for a missing `fsync`?

**Answer.** `kill -9` cannot show it, since the kernel lives on. A file layer that keeps unsynced writes to itself and drops some of them at the "crash", in any subset; or a virtual machine that is switched off hard; or a real plug, with the confirmations recorded on another computer.

### Q41. The optimiser estimates 2 rows, there are 2 million. What follows, and how does one live with it?

**Answer.** A nested loop with 2 million rounds, or an index scan with 2 million random accesses. Remedies: better statistics; plans that are robust, for instance a hash join even with small estimates; correcting while running (*adaptive execution*).
**In Slate** the opposite happens: a fixed 10% for a range is too much, so indexes are never used.

### Q42. How far does Amdahl let your lookups scale?

**Answer.** Measured: 2.0 to 2.3 times with four threads, so roughly a quarter of the work cannot run in parallel. Upper levels are read without shared writes; what remains is pin and latch on the leaf, and the counters. Next step: read leaves optimistically too.
**Careful.** Four fast and four slow cores: the figure for eight threads says more about the computer.

### Q43. Is your split safe if the process dies between two page writes?

**Answer.** Yes. All images are in one log record. If it is durable, redo puts all pages right. If it is not, none of the pages has been written, since the pool flushes the log up to the page's LSN first.
**Next.** "Undo?" Splits are never undone; other transactions may have used the new page (*nested top action*).

### Q44. Where would you use a new language feature of C++20 or later?

**Answer.** Already there: `std::span`, `std::jthread` with stop tokens, `constinit`, `<bit>`. I would add concepts for callbacks, `std::expected` for `Result`, and coroutines *perhaps* for the executor: they make a `Next` out of a loop, at the price of an allocation per operator.

---

## 21.2 Questions about the project as such

**Why did you build a database?** Because it brings together everything that is otherwise taught apart: data structures, concurrency, languages, operating systems; and because "it works" is not enough there.

**What would you do differently?** Separate binding and planning (19.20). Write a file layer with crash simulation *before* the log. Connect fuzzing to the parser on the first day.

**What was the hardest bug?** Take one from the case studies, and tell it in four steps: symptom, wrong guesses, how it was found, what it taught. The best are the page in memory twice (7.4), the row that no longer fitted (6.8), and closing for ever (13.7), with the lesson from ADR-0004: "On concurrent code, instrument before theorising."

**What did you not build?** The table in 19.30.

## 21.3 Tasks at the whiteboard

Each can be done in 30 to 45 minutes:

1. LRU cache with `Get` and `Put` in O(1). Then: K = 2.
2. Slotted page: `Insert`, `Get`, `Delete`, `Compact`.
3. `lower_bound` in a node with keys of different length.
4. Expression parser with `+ - * / ( )` and minus in front.
5. Lock table with S and X, first come first served. Then: upgrade.
6. Find a circle in a graph.
7. Bounded queue for several threads.
8. A log with checksums: read until the first broken record.
9. Hash join with `LEFT JOIN` and NULL.
10. Sliding minimum over the last *k* values in O(n).

For each, Slate contains a solution to compare with.

## 21.4 Exercises with the source

1. Repair R-31 in a branch, with a test that fails before.
2. Repair R-36. How many lines?
3. Set `kLruK` to `kLru` in `BufferPoolOptions` and run the tests. What fails? What does that say about them?
4. Take the second check out of `FetchPage`. Which test finds it, and how often?
5. Write a `Replacer` for ARC and run the shared tests on it.
6. Print the log of a transaction with an update that moves a row. Explain every record.
7. Run two connections that create the upgrade deadlock. Then change the program so that it never occurs.

## 21.5 The day before

Read again: [chapter 2](02_architecture.md), the traces in 7.5, 8.6, 14.3, the table 14.4, [section 20.1](20_weaknesses_and_future_improvements.md) and 19.31. Say 21.1 aloud three times. Sleep.
