# 2. Architecture

This chapter shows the whole before the parts: which modules there are, what runs through them, and in which order things must happen. The diagrams use the real names. Later chapters go into each box.

## 2.1 The complete system

```mermaid
flowchart TD
  App["Your program / slate-cli"] --> Conn["Connection<br/>one per thread"]
  Conn --> DB["Database"]
  subgraph SQL["Per statement"]
    Parser["Parser<br/>text to tree"] --> Binder["Binder<br/>names, types, access path"]
    Binder --> Exec["Executors<br/>one row at a time"]
  end
  Conn --> Parser
  Conn --> TM["TransactionManager"]
  Conn --> LM["LockManager"]
  Exec --> Heap["TableHeap"]
  Exec --> Tree["BPlusTree"]
  Binder --> Cat["Catalog"]
  Cat --> Heap
  Heap --> Pool["BufferPoolManager"]
  Tree --> Pool
  Pool --> Disk["DiskManager<br/>shop.slate"]
  Heap --> Log["LogManager<br/>shop.slate.wal"]
  Tree --> Log
  TM --> Log
  Pool -. "log first" .-> Log
  DB --> Eng["Engine<br/>opens, recovers, closes"]
  Eng --> Rec["RecoveryManager"]
  Rec --> Pool
  Rec --> Log
```

Read it from top to bottom as "uses". The dotted arrow is the most important one in the picture: before the pool writes a changed page, it makes sure that the log describing the change is on the disk.

| Layer | Knows about | Does not know about |
|---|---|---|
| `api` | sessions, transactions | pages |
| `parser` | text | which tables exist |
| `planner` | tables, columns, types, costs | how rows are fetched |
| `execution` | rows, operators | SQL text |
| `storage/table`, `index` | rows and keys in pages | which statement wants them |
| `concurrency` | table numbers and modes | what is in the tables |
| `recovery` | pages, slots, log records | SQL, types |
| `buffer` | pages as 8 KiB of bytes, and their LSN | what the bytes mean |
| `storage/disk` | page numbers and files | why a page is wanted |

**Why layers?** Each can be tested without those above it. The buffer pool's tests need no SQL; the parser's need no file. And a change stays in one place: another page layout does not concern the planner.

**Where the layering leaks.** Three places are worth knowing. The lock manager is *called* by the API, but the heap could also call it, through [`lock_interface.h`](reference/src/storage/table/lock_interface.h.md). The buffer pool needs the log, but the log belongs to a higher module; the interface [`log_flush_interface.h`](reference/src/buffer/log_flush_interface.h.md) turns the dependency round. And undoing an index change needs the tree, which recovery must not know; it receives a *function* instead ([`Engine::UndoIndexRecord`](../../src/engine/engine.cpp#L128)).

## 2.2 Module dependencies

```mermaid
flowchart BT
  common --> storage["storage<br/>disk, page, tuple"]
  storage --> buffer
  buffer --> recovery
  recovery --> table["table<br/>heap, catalog"]
  table --> index
  table --> concurrency
  common --> parser
  parser --> planner
  table --> planner
  planner --> execution
  concurrency --> execution
  index --> engine
  concurrency --> engine
  execution --> api
  engine --> api
```

An arrow means "is used by". The build files enforce that there are no cycles, since a static library cannot be linked in a circle. They do not enforce more: every header can be included from everywhere (R-28).

## 2.3 The journey of a query

`SELECT name FROM customers WHERE id = 2`

```mermaid
sequenceDiagram
  participant A as Program
  participant C as Connection
  participant P as Parser
  participant B as Binder
  participant L as LockManager
  participant E as Executors
  participant T as BPlusTree
  participant H as TableHeap
  A->>C: Execute(text)
  C->>C: Begin (autocommit)
  C->>P: text
  P-->>C: tree of statements and expressions
  C->>L: catalog table: S
  C->>B: tree
  B-->>C: plan: Project, IndexScan(id = 2)
  C->>L: customers: S
  C->>E: run the plan
  E->>T: entries for key 2
  T-->>E: RID (5, 1)
  E->>H: row at (5, 1)
  H-->>E: bytes
  E->>E: check id = 2 again, compute name
  E-->>C: all rows
  C->>C: Commit, release the locks
  C-->>A: QueryResult
```

The picture assumes a table of at least a few pages. For a table that fits in one page, the planner rightly prefers to read it whole.

Three details that people get wrong:

- **Table locks are taken after binding,** since only then is it known which tables are needed. That the tables are still the same is ensured by the catalog lock, taken before.
- **The condition is checked again** on the row, although the index has answered it. Usually unnecessary, always safe.
- **The whole result is collected** before `Execute` returns. There is no cursor, so a result must fit in memory.

[`Connection::ExecuteLocked`](../../src/api/database.cpp#L256) and [`Connection::RunStatement`](../../src/api/database.cpp#L211) contain this course.

## 2.4 An insertion

`INSERT INTO customers VALUES (4, 'Alan')`, with a primary key:

```mermaid
sequenceDiagram
  participant C as Connection
  participant E as InsertExecutor
  participant H as TableHeap
  participant T as BPlusTree
  participant W as LogManager
  participant P as BufferPool
  C->>C: lock customers: X
  C->>E: run
  E->>E: types, defaults, NOT NULL, CHECK
  E->>T: is key 4 there already?
  T-->>E: no
  E->>H: InsertTuple(bytes)
  H->>P: page for writing
  H->>H: put the row in a slot
  H->>W: Append(INSERT, rid, bytes)
  W-->>H: LSN 9120
  H->>H: page LSN = 9120
  E->>T: Insert(key 4, rid)
  T->>W: Append(INDEX-INSERT)
  C->>W: Append(COMMIT), Flush
  W-->>C: durable
  C->>C: release the lock
```

At the end **no data page has been written**. Only the log has. The pages go to the disk later, when the pool needs their place or the log is emptied. One sync of a few hundred bytes in place of three random page writes: that is the reason for having a log at all, besides safety.

## 2.5 Reading a row

```mermaid
flowchart TD
  Want["row at (5, 1)"] --> Hash["shard = hash(5)"]
  Hash --> In{"page 5 in<br/>page_table_?"}
  In -- yes --> Pin["pin, tell the replacer"]
  In -- no --> Free{"free frame?"}
  Free -- yes --> Read
  Free -- no --> Victim["ask the replacer for a victim"]
  Victim --> Dirty{"dirty?"}
  Dirty -- yes --> Flush["log up to its LSN,<br/>then write the page"]
  Flush --> Again["look again:<br/>has anything changed?"]
  Again --> Read["pread 8 KiB, check CRC and number"]
  Dirty -- no --> Read
  Read --> Pin
  Pin --> Latch["shared latch"]
  Latch --> Slot["slot 1: position and length"]
  Slot --> State{"state"}
  State -- normal --> Bytes["TupleRef on the bytes"]
  State -- forwarded --> Hop["once more, with the new address"]
  State -- tombstone --> None["not found"]
```

[Chapter 7](07_buffer_pool.md) explains the upper half, [chapter 6](06_storage_engine.md) the lower.

## 2.6 The tree: lookup and insertion

```mermaid
flowchart TD
  K["key"] --> R["root: FindChildIndex"]
  R --> I["inner node"]
  I --> L["leaf: LowerBound"]
  L --> Q{"lookup or insert?"}
  Q -- lookup --> Out["RID or NotFound"]
  Q -- insert --> Room{"room?"}
  Room -- yes --> Slot["insert slot, log INDEX-INSERT"]
  Room -- no --> SMO["structure latch,<br/>copy the pages, split in the copies,<br/>one BTREE-SMO record, install"]
  SMO --> Up{"parent full?"}
  Up -- yes --> SMO
  Up -- no --> Done["done"]
```

## 2.7 The life of a page in memory

```mermaid
stateDiagram-v2
  [*] --> Free: frame never used
  Free --> Loading: FetchPage, miss
  Loading --> Pinned: read and checked
  Loading --> Free: error
  Pinned --> Dirty: mutable_data
  Dirty --> DirtyUnpinned: last guard gone
  Pinned --> Clean: last guard gone
  Clean --> Pinned: hit
  DirtyUnpinned --> Dirty: hit
  Clean --> Loading: chosen as victim, new page read
  DirtyUnpinned --> Writing: chosen, or flushed
  Writing --> Clean: log flushed, page written
```

In the code there are only three states, `kFree`, `kLoading` and `kValid`, plus a pin count and a dirty flag. `kLoading` serves for reading *and* writing.

## 2.8 The life of a transaction

```mermaid
stateDiagram-v2
  [*] --> Growing: Begin
  Growing --> Growing: lock, read, write, log
  Growing --> Committing: COMMIT appended
  Committing --> Committed: log flushed
  Committed --> [*]: locks released, TXN-END
  Growing --> Aborting: ROLLBACK, deadlock, timeout
  Aborting --> Aborting: undo newest change, write CLR
  Aborting --> Aborted: ABORT appended
  Aborted --> [*]: locks released, TXN-END
  Committing --> Unknown: flush failed
  Unknown --> [*]: engine stops, recovery decides
```

The state on the right, "unknown", is one that many designs forget. If the flush reports an error, the COMMIT record may or may not be on the disk. Any claim would be a guess. Slate stops, and at the next opening the log itself decides.

## 2.9 Taking and releasing a lock

```mermaid
flowchart TD
  Req["LockTable(txn, table, mode)"] --> Held{"held already,<br/>same or stronger?"}
  Held -- yes --> OK["granted"]
  Held -- no --> S{"mode = S and<br/>no strong lock around?"}
  S -- yes --> SlotT["take a reader slot<br/>one atomic exchange"]
  SlotT --> OK
  S -- no --> Queue["latch the table's queue,<br/>move readers from slots into it"]
  Queue --> Can{"compatible with all granted,<br/>nobody incompatible ahead?"}
  Can -- yes --> OK
  Can -- no --> Wait["wait"]
  Wait -- "woken" --> Can
  Wait -- "chosen by DeadlockDetector" --> Abort["kDeadlock: roll back all"]
  Wait -- "timeout" --> Abort2["kLockTimeout: roll back all"]
  OK --> End["held until the transaction ends"]
  End --> Rel["ReleaseAll: remove, wake the queue"]
```

## 2.10 A log record on its way to the disk

```mermaid
sequenceDiagram
  participant T1 as Thread 1
  participant T2 as Thread 2
  participant B as active buffer
  participant F as wal file
  T1->>B: COMMIT of txn 7 (LSN 4000)
  T1->>T1: Flush(4000): nobody is writing, I do it
  T1->>B: exchange the buffers
  T1->>F: write, sync (about 3 ms)
  T2->>B: COMMIT of txn 8 (LSN 4066), into the other buffer
  T2->>T2: Flush(4066): somebody is writing, wait
  F-->>T1: done, durable up to 4066
  T1-->>T2: wake
  T2->>F: write, sync: covers txn 8 and all that came meanwhile
```

That is *group commit*. Nobody plans it; it follows from the rule "wait for the one who is writing, then write everything there is". Measured: with 16 threads, 8 commits share a sync ([chapter 16](16_performance_engineering.md)).

## 2.11 Recovery after a crash

```mermaid
sequenceDiagram
  participant E as Engine
  participant D as DiskManager
  participant W as LogManager
  participant R as RecoveryManager
  participant P as BufferPool
  participant C as Catalog
  E->>D: open, newest valid header
  E->>W: open, cut off the torn end
  E->>E: clean flag missing: recover
  E->>R: Analyze
  R->>W: read all
  R-->>E: losers, pages touched
  E->>R: Redo
  R->>P: every change newer than its page
  E->>P: flush all
  E->>D: forget the free list
  E->>R: Undo
  R->>W: a CLR for each step back
  E->>P: flush all
  E->>D: write the header
  E->>C: load the tables' definitions
  E->>W: empty the log
```

**Why is the catalog loaded last?** It is stored in ordinary tables. Before recovery its pages may be old, or contain half a `CREATE TABLE`.

## 2.12 Threads

Slate starts two threads of its own. All others are yours.

```mermaid
flowchart LR
  subgraph yours["Your threads"]
    U1["thread 1<br/>Connection A"]
    U2["thread 2<br/>Connection B"]
  end
  subgraph slate["Slate's threads"]
    WL["LogManager::WriterLoop<br/>writes what nobody waits for"]
    DD["DeadlockDetector<br/>every 100 ms"]
  end
  U1 --> Shared
  U2 --> Shared
  WL --> LogB["log buffers"]
  DD --> LockQ["lock queues"]
  subgraph Shared["Shared state, each with its own protection"]
    LockQ
    LogB
    Shards["pool shards"]
    TT["transaction table,<br/>16 parts"]
  end
```

| State | Protected by | Held for |
|---|---|---|
| A connection | its own mutex | the whole statement |
| Contents of a table | table lock | until the transaction ends |
| Contents of a page | the frame's `shared_mutex` | one operation on the page |
| Bookkeeping of a shard | the shard's mutex | nanoseconds |
| Shape of a tree | one mutex per tree | one split or merge |
| Log buffers | the log's mutex | copying a record |
| Queue of a table | the queue's mutex | a look at the queue |

**Locks and latches.** The two words mean different things, and interviewers like to ask.

| | Lock | Latch |
|---|---|---|
| Protects | logical contents: rows, tables | memory structures: a page, a list |
| Held by | a transaction | a thread |
| How long | until the transaction ends | nanoseconds to microseconds |
| Deadlock | found and broken | must be impossible by design |
| In Slate | `LockManager` | `std::mutex`, `std::shared_mutex` |

**The order in which latches are taken:** connection → structure latch of the tree → page → shard of the pool → log. No thread goes the other way. A *lock* is never waited for while a page is latched: the history notes tell that an early version did, and the whole engine stood still.

## 2.13 What happens when something fails

| What fails | Who notices | What follows |
|---|---|---|
| Statement: syntax, unknown name, broken constraint | parser, binder, executor | Only this statement is undone |
| Deadlock, timeout | lock manager | The transaction is rolled back |
| Reading a page: wrong checksum | disk manager | `kCorruption` for the statement |
| Writing the log | log manager | The error stays for ever, the engine stops: [`Engine::Fail`](../../src/engine/engine.cpp#L191) |
| Commit: outcome unknown | transaction manager | The engine stops; recovery decides |
| The process is killed | nobody | Recovery at the next opening |
| A bug: an impossible state | `SLATE_CHECK` | `abort()`, the process ends at once, recovery at the next opening |

**Why stop the engine instead of carrying on?** After a failed log write, memory contains changes that will never be recoverable. Every further commit would build on them.

## 2.14 Decisions that shape everything

Each is discussed in [chapter 19](19_architecture_and_design_decisions.md); here only what follows from it.

| Decision | Consequence |
|---|---|
| Embedded, one process | No network, no protocol; a crash of your program is a crash of the database |
| *Steal*: changed pages may be written before commit | Transactions can be larger than memory; undo is needed |
| *No force*: commit does not write pages | Fast commits; redo is needed |
| Whole-table locks | Simple and correct, no phantoms; one writer per table |
| The catalog is stored in tables | `CREATE TABLE` is transactional for nothing |
| Binder produces the plan directly | Little code; hardly a place for real optimisation |
| Rows one by one | Easy to understand, slow for analysis |

*Steal* and *no force* are the two words behind ARIES. If you remember one table from this chapter, take this one:

| | Force | No force |
|---|---|---|
| **No steal** | neither undo nor redo | redo |
| **Steal** | undo | **undo and redo** (Slate, and most databases) |

## 2.15 Questions

1. *Where would you add a second storage format for tables?* Behind `TableHeap`; but the executor and recovery both know slots, so the interface would first have to be widened.
2. *What is the smallest piece that must survive for a committed insert to survive?* Its log records up to and including COMMIT. The data file may be as old as the last time the log was emptied.
3. *Why does a read-only transaction take locks?* So that nobody changes the tables between two of its statements. With MVCC it would need none.
4. *What limits write throughput with ten writers?* On one table: its exclusive lock, held until the sync has finished, so about one commit per sync. On ten tables: the sync, shared by them.
