# 22. Glossary

Short explanations; the number is the chapter that says more. Words in *italics* have their own entry.

| Term | Meaning | Ch. |
|---|---|--:|
| **Abort** | End a transaction and take back its changes. Also: end a program at once (`std::abort`) | 12 |
| **ABA problem** | A value is A, becomes B, becomes A again, and a thread believes that nothing happened | 5 |
| **ACID** | Atomicity, consistency, isolation, durability | 12 |
| **Acquire/release** | Order between threads: what was written before a *release* is visible after the *acquire* that reads it | 5 |
| **ADR** | Architecture decision record: a short text on one decision | 19 |
| **Aggregate** | A function over many rows: `SUM`, `COUNT` | 10 |
| **Alignment** | The rule that an object's address must be a multiple of some number | 3 |
| **Amdahl's law** | The part that cannot run in parallel limits the speed-up | 16 |
| **Analysis** | First phase of *ARIES*: who had committed? | 14 |
| **Arena** | Memory that is handed out piece by piece and released all at once | 4 |
| **ARIES** | The usual recovery algorithm: analysis, *redo*, *undo* | 14 |
| **AST** | Abstract syntax tree: the result of parsing | 9 |
| **Autocommit** | Each statement is its own transaction | 12 |
| **B+ tree** | Balanced tree with all values in chained leaves | 8 |
| **B-link tree** | B+ tree whose nodes also point right, so that a search survives a split | 8 |
| **Binder** | Turns names into objects of the *catalog*, checks types | 11 |
| **Buffer pool** | Pages held in memory, managed by the database itself | 7 |
| **Cardinality** | Number of rows; the *estimate* is what goes wrong | 11 |
| **Catalog** | The tables that describe tables | 2, 19 |
| **Checkpoint** | A point after which older parts of the log are not needed for redo | 14 |
| **Checksum** | Number calculated from bytes, to notice changes. Here CRC32C | 6 |
| **CLOCK** | Replacement policy with one bit per page | 7 |
| **CLR** | *Compensation log record*: "I have undone record X". Is never undone itself | 14 |
| **Clustered index** | The rows themselves are in the index's order. Slate has none | 8 |
| **Compaction** | Moving a page's rows together, to join the gaps | 6 |
| **Condition variable** | Lets a thread sleep until something may have changed | 5 |
| **Conflict** | Two operations of different transactions on the same item, one of them writing | 12 |
| **Correlated subquery** | A subquery that uses the current row outside | 10 |
| **Cost model** | Formula by which plans are compared; here estimated page reads | 11 |
| **Covering index** | Contains all columns the query needs | 11 |
| **CRC32C** | See *checksum*; processors calculate it directly | 6 |
| **Cursor** | A position in a sequence; here the iterators | 8, 10 |
| **Dangling reference** | Points to something that no longer exists | 4 |
| **Data race** | Two threads, same memory, one writes, no order between them: undefined behaviour | 5 |
| **DDL / DML** | Statements that change definitions / data | 1 |
| **Deadlock** | A circle of waiting | 5, 12 |
| **Dekker pattern** | "I write mine, then look at yours", on both sides. Needs `seq_cst` | 5 |
| **Dirty page** | Changed in memory, not yet on disk | 7 |
| **Double buffering** | One buffer is filled while the other is written | 13 |
| **Eviction** | Removing a page from the pool | 7 |
| **False sharing** | Different variables in the same cache line slow each other down | 5 |
| **Fan-out** | Children per node of a tree | 8 |
| **Fence** | A barrier for the order of memory operations | 5 |
| **FIFO** | First in, first out | 12 |
| **Fill factor** | How full pages are | 8 |
| **Force / no-force** | Must changed pages be on disk at commit? Slate: no | 13 |
| **Forward pointer** | Left in place of a row that moved to another page | 6 |
| **Frame** | A place in the pool for one page | 7 |
| **Free list** | Chain of released pages | 6 |
| **Free space map** | Tells which page has how much room. Slate has none | 6 |
| **`fsync`, `F_FULLFSYNC`** | "Make this durable"; the second also empties the drive's cache on macOS | 6 |
| **Fuzzing** | Testing with random, mutated input | 15 |
| **Fuzzy checkpoint** | A checkpoint while transactions run | 14 |
| **Granularity** | How large a thing one lock protects | 12 |
| **Group commit** | One sync for several commits | 13 |
| **Hash join** | Store one side by key, look up the other | 10 |
| **Hazard pointer** | "I am reading this, do not release it" | 5 |
| **Heap** | A table's pages, without order. (Not the memory heap.) | 6 |
| **High key** | Upper bound stored in a node | 8 |
| **Hit rate** | Share of page accesses found in memory | 7 |
| **Idempotent** | Doing it twice equals doing it once | 14 |
| **Index** | Ordered copy of some columns with the rows' addresses | 8 |
| **Intention lock** | "I am going to lock something *inside*" | 12 |
| **Invariant** | Something that is true at every moment one may look | 4 |
| **Isolation level** | Which effects of others a transaction may see | 12 |
| **Iterator model** | See *Volcano* | 10 |
| **Latch** | Short lock on a structure in memory. *Lock*: on data, until the transaction ends | 5 |
| **Latch coupling** | Hold the parent until one has the child | 8 |
| **Lexer** | Cuts text into words | 9 |
| **Little-endian** | The lowest byte comes first | 3 |
| **Log record** | One entry of the log | 13 |
| **Loser** | A transaction without COMMIT in the log | 14 |
| **Lost update** | Two read, both write, one change disappears | 12 |
| **LRU, LRU-K** | Replacement by the last use, by the last but *K*−1 | 7 |
| **LSM tree** | Collect writes in memory, write sorted files, merge them | 8 |
| **LSN** | *Log sequence number*: a record's place in the log | 13 |
| **Materialise** | Calculate fully and store, instead of passing on | 10 |
| **MVCC** | Several versions of each row, so readers and writers do not wait for each other. Slate has none | 12 |
| **Nested loop** | For each row on the left, go through the right | 10 |
| **Page** | Block of 8 KiB | 6 |
| **PageLSN** | The LSN of the last change to a page | 13 |
| **Phantom** | A row that appears when one looks a second time | 12 |
| **Physiological** | Log records that are physical by page, logical inside it | 13 |
| **Pin** | "I use this page; do not evict it" | 7 |
| **Pipeline breaker** | Operator that must see everything first, such as sorting | 10 |
| **Plan** | Tree of operators for a query | 11 |
| **Pratt parser** | Parser for expressions, driven by a table of binding strengths | 9 |
| **Predicate pushdown** | Filter as early as possible. Slate hardly does | 11 |
| **Prefix scan** | All index entries whose key begins like this | 8 |
| **RAII** | A resource belongs to an object and is released by its destructor | 4 |
| **Record** | See *tuple* | 6 |
| **Redo** | Repeat changes from the log | 14 |
| **RID** | Address of a row: page and slot | 6 |
| **Rollback** | Take back a transaction | 12 |
| **Sanitizer** | Compiler option that checks for faults while running | 15 |
| **Selectivity** | Share of rows that a condition keeps | 11 |
| **Separator** | Key in an inner node that divides two children | 8 |
| **`seq_cst`** | The strictest memory order: one order that all threads agree on | 5 |
| **Serialisable** | As if the transactions had run one after another | 12 |
| **Shadow paging** | Never overwrite; write new pages and switch a pointer | 13 |
| **Shard** | One of several independent parts of the pool | 7 |
| **Slot** | Entry in a page's directory: where a row lies | 6 |
| **Slotted page** | Page with a directory at the front and rows at the back | 6 |
| **Snapshot isolation** | Everyone sees the state at their own beginning | 12 |
| **Split / merge** | Divide a full node / join two empty ones | 8 |
| **Starvation** | Somebody waits for ever, though no deadlock exists | 5 |
| **Statistics** | What the optimiser knows about the data | 11 |
| **Steal / no-steal** | May unfinished changes reach the disk? Slate: yes | 13 |
| **Strict 2PL** | All write locks until the end; *rigorous*: all locks | 12 |
| **System R** | IBM's prototype of the 1970s, source of many of these ideas | 11 |
| **Tombstone** | Mark in place of something deleted | 6 |
| **Torn page** | Page written only in part | 6, 13 |
| **Tuple** | A row as bytes, with a header | 6 |
| **Two-phase locking (2PL)** | First only take locks, then only release them | 12 |
| **UB, undefined behaviour** | The C++ standard promises nothing | 3 |
| **Undo** | Take back changes with the log | 14 |
| **Upgrade** | From a shared to an exclusive lock | 12 |
| **Vectorised** | Operators pass on batches of values instead of rows | 10 |
| **Victim** | The page to evict; the transaction to abort | 7, 12 |
| **View** | A stored query. In C++: a reference to memory owned by others | 4, 11 |
| **Volcano** | Operators with `Next()`, one row at a time | 10 |
| **Wait-for graph** | Who waits for whom; a circle is a deadlock | 12 |
| **WAL** | *Write-ahead log*: the log must be durable first | 13 |
| **Window function** | Value over neighbouring rows, without grouping them | 10 |
| **Write skew** | Two transactions read the same and write different things, and together break a rule | 12 |
| **Zipf distribution** | Few are used very often, most rarely | 7, 16 |

## Names in Slate that are easily confused

| | |
|---|---|
| `Frame` / `Page` | the place / the content |
| `Row` / `Tuple` / `TupleRef` | values during execution / a row's bytes, owned / the same, borrowed |
| `Expr` / `BoundExpr` | as written / with types and positions |
| `lock` / `latch` | the transaction's / the thread's |
| `flushed_lsn` / `next_lsn` | durable up to here / the next record begins here |
| `Commit` / `Close` | a transaction / a connection |
| `kIndexInsert` / `kInsert` | log record for a tree / for the heap |
