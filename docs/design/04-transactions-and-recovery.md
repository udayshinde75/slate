# 04 — Transactions, Concurrency, Recovery, Threading

This is the hardest part of the project and the part that most distinguishes a real engine from a toy.
It is also where bugs are silent: a broken optimizer returns wrong rows loudly, a broken recovery manager
works perfectly for six months and then loses your data once.

---

## 1. ACID, and who provides each letter

| Property | Provided by | Mechanism |
|---|---|---|
| **Atomicity** | Recovery manager | UNDO — logged before-images let an aborted or crashed transaction be rolled back completely |
| **Consistency** | Constraint enforcement + the other three | your job is not to violate the other three; the *application's* invariants are its own |
| **Isolation** | Concurrency control | 2PL and/or MVCC |
| **Durability** | Recovery manager | REDO — logged after-images, forced to stable storage at commit |

Worth internalising: **atomicity and durability are the same subsystem** (the log), and they're in tension —
durability wants writes forced early, atomicity wants them undoable. ARIES resolves this, which is why it's
the design everyone uses.

---

## 2. Durability primitives — get this right first

Everything in this document is worthless if the bytes don't actually reach the platter. On your M2 this is a
real trap:

**`fsync()` on macOS returns after the data reaches the drive, but before the drive flushes its own volatile
write cache.** On power loss, the last several seconds of "durable" writes can vanish. The correct call is:

```cpp
Status FileHandle::Sync(SyncMode mode) {
#if defined(__APPLE__)
  switch (mode) {
    case SyncMode::kFull:                                   // real durability
      if (::fcntl(fd_, F_FULLFSYNC, 0) == 0) return Status::Ok();
      // F_FULLFSYNC is unsupported on some filesystems; fall back and RECORD IT
      break;
    case SyncMode::kBarrier:                                // ordering only, ~10x cheaper
      if (::fcntl(fd_, F_BARRIERFSYNC, 0) == 0) return Status::Ok();
      break;
    case SyncMode::kNone: return Status::Ok();              // tests/benchmarks only
  }
  return ::fsync(fd_) == 0 ? Status::Ok() : IoError(errno);
#elif defined(__linux__)
  return ::fdatasync(fd_) == 0 ? Status::Ok() : IoError(errno);   // fdatasync skips metadata: faster
#elif defined(_WIN32)
  return ::FlushFileBuffers(handle_) ? Status::Ok() : IoError(GetLastError());
#endif
}
```

Notes worth writing into the ADR:
- `F_FULLFSYNC` is genuinely slow (it's a full drive cache flush — can be 10 ms+). This is precisely why
  **group commit** exists (§ 6.3), and why the sync cost per transaction is the number to benchmark.
- SQLite exposes this as `PRAGMA fullfsync`; PostgreSQL as `wal_sync_method`. You expose it as
  `Options::sync_mode`. Defaulting to anything other than `kFull` is a correctness compromise and must be
  documented as such.
- Also `fsync()` the **directory** after creating the WAL file, or the file's directory entry may not survive
  a crash even though its contents did. Classic, easy to miss.
- On Linux, be aware of the "fsync error is reported once and the page is marked clean" behaviour (the
  PostgreSQL "fsyncgate" issue): **an `fsync` failure must be treated as fatal and unrecoverable**, not
  retried. Set the database to a poisoned state and refuse further writes.

Test it with a real fault injector, not by hoping (see 05).

---

## 3. Transaction manager

```cpp
enum class IsolationLevel { kReadUncommitted, kReadCommitted, kRepeatableRead, kSnapshot, kSerializable };
enum class TxnState { kGrowing, kShrinking, kCommitted, kAborted };

class Transaction {
 public:
  txn_id_t id() const; IsolationLevel isolation() const; TxnState state() const;
  lsn_t prev_lsn() const;                     // tail of this txn's log chain — for UNDO
  Snapshot& snapshot();                        // MVCC read view
  // undo bookkeeping
  std::deque<TableWriteRecord>& table_writes();
  std::deque<IndexWriteRecord>& index_writes();
  // lock bookkeeping (for release at commit/abort)
  std::unordered_set<RID>& exclusive_row_locks();
  std::unordered_set<RID>& shared_row_locks();
  std::unordered_set<table_oid_t>& table_locks();
};

class TransactionManager {
 public:
  Transaction* Begin(IsolationLevel = kDefault);
  Status Commit(Transaction*);
  Status Abort(Transaction*);
  Snapshot TakeSnapshot();                     // {xmin, xmax, active_txn_ids}
 private:
  std::atomic<txn_id_t> next_txn_id_;
  std::shared_mutex txn_map_latch_;
  std::unordered_map<txn_id_t, std::unique_ptr<Transaction>> active_;
  LockManager* lock_mgr_; LogManager* log_mgr_;
};
```

**Commit path** (order is mandatory):
1. Validate (SSI-style read-set check, if serializable).
2. Append `COMMIT` log record.
3. **Flush the log up to that record's LSN** (this is the durability point — the transaction is committed
   the instant this returns, whatever happens to memory next).
4. Release all locks (strict 2PL releases only here).
5. Append `TXN-END`, mark committed, remove from the active set.

**Abort path:**
1. Walk the transaction's log records backwards via the `prev_lsn` chain.
2. For each, apply the inverse and write a **CLR** (compensation log record) recording it.
3. Release locks, mark aborted.

The `prev_lsn` chain — each log record pointing to the previous record *of the same transaction* — is what
makes rollback O(records written) rather than O(log size). Put it in the record header from day one.

---

## 4. Lock manager (pessimistic path)

### 4.1 Modes and the lock matrix

```
Compatibility (row is held, column is requested):
          │ IS   IX   S    SIX  X
      ────┼─────────────────────────
      IS  │  ✓    ✓    ✓    ✓    ✗
      IX  │  ✓    ✓    ✗    ✗    ✗
      S   │  ✓    ✗    ✓    ✗    ✗
      SIX │  ✓    ✗    ✗    ✗    ✗
      X   │  ✗    ✗    ✗    ✗    ✗
```

**Hierarchical (multi-granularity) locking** is the reason for the intention modes: to lock one row exclusively
you take `IX` on the table and `X` on the row. Then a transaction wanting to lock the *whole table* `S` sees
the `IX` and knows to wait — without inspecting a million row locks. Without intention locks, table-level and
row-level locking can't coexist safely, and you'd be forced to choose one granularity for everything.

### 4.2 Structure

```cpp
class LockManager {
 public:
  Status LockTable(Transaction*, LockMode, table_oid_t);
  Status LockRow  (Transaction*, LockMode, table_oid_t, const RID&);
  Status UnlockTable(Transaction*, table_oid_t);
  Status UnlockRow  (Transaction*, table_oid_t, const RID&, bool force = false);
 private:
  struct LockRequest { txn_id_t txn; LockMode mode; bool granted; };
  struct LockRequestQueue {
    std::list<LockRequest> queue;      // FIFO — prevents starvation
    std::condition_variable cv;
    std::mutex latch;
    txn_id_t upgrading = kInvalidTxn;  // at most ONE upgrade pending — see below
  };
  std::shared_mutex table_map_latch_;  std::unordered_map<table_oid_t, LockRequestQueue> table_locks_;
  std::shared_mutex row_map_latch_;    std::unordered_map<RID, LockRequestQueue, RidHash> row_locks_;
};
```

**FIFO with grant-when-compatible-with-all-granted-and-all-earlier-waiters.** Granting purely on compatibility
starves writers: a steady stream of readers means an `X` waiter never runs. Respecting queue order fixes it.

**Upgrades (`S` → `X`) are the deadlock factory.** If two transactions both hold `S` and both request `X`,
neither can proceed — a guaranteed deadlock with no cycle through distinct resources. Mitigations, in order of
preference:
1. Allow **at most one** pending upgrade per queue; a second upgrade request aborts immediately with
   `kUpgradeConflict`. Cheap, correct, and what BusTub prescribes.
2. Better: have the executor take `X` upfront when it knows it will write (the optimizer knows whether the
   statement is a read or a write — pass that down). Avoids the upgrade entirely for the common case.

### 4.3 Two-phase locking

**Growing phase:** acquire only. **Shrinking phase:** release only. Once a transaction releases any lock it may
never acquire another. This guarantees serializability.

- **Strict 2PL (S2PL):** hold all *exclusive* locks until commit/abort. Prevents cascading aborts (nobody can
  read your uncommitted writes, so nobody must be rolled back when you abort).
- **Rigorous 2PL:** hold *all* locks until commit. Simplest to reason about and to implement.

**Use rigorous 2PL.** The performance cost over S2PL is modest, and the reasoning simplification is large —
"locks are released exactly once, at end of transaction, in one place" removes a whole class of bugs.

Isolation levels then map onto lock disciplines:

| Level | Reads | Writes | Anomalies still possible |
|---|---|---|---|
| Read Uncommitted | no S locks | X locks | dirty read, non-repeatable read, phantom |
| Read Committed | S lock taken and **released immediately** | X to commit | non-repeatable read, phantom |
| Repeatable Read | S locks held to commit | X to commit | **phantom** |
| Serializable | + predicate/gap locks or SSI | X to commit | none |

**The phantom problem** is the interesting one: `SELECT COUNT(*) WHERE age > 30` twice in one transaction can
return different counts, because another transaction inserted a qualifying row — and row locks can't prevent
that, since the row didn't exist to be locked. Solutions: predicate locks (elegant, impractical), **index gap
locks / next-key locking** (lock the *range* in the B+ tree between existing keys — what InnoDB does), or SSI
(what PostgreSQL does). Under MVCC + snapshot isolation the problem largely evaporates for reads, which is one
more reason to go there.

### 4.4 Deadlock handling

**Detection, not prevention.** Prevention schemes (wait-die, wound-wait) abort transactions that would not
actually have deadlocked, and the abort rate hurts. Detection costs a background thread.

```cpp
class DeadlockDetector {                       // runs every Options::deadlock_detect_ms (default 100)
  // Build waits-for graph: edge t1 → t2 if t1 waits for a lock t2 holds.
  // DFS for cycles, exploring lower txn_ids first for DETERMINISM (crucial for reproducible tests).
  // Victim = youngest transaction in the cycle (highest txn_id) — it has done the least work.
  // Abort victim: set txn->state = kAborted, notify_all() on every queue it waits in.
};
```

Deterministic exploration order is not a detail: a non-deterministic detector makes deadlock tests flaky, and
flaky concurrency tests get disabled, and disabled tests are where the bugs live.

Also keep a **lock timeout** (`Options::lock_timeout_ms`) as a backstop. If the detector has a bug, a timeout
turns a hang into an error, and a hang in production is worse than an abort.

---

## 5. MVCC

### 5.1 The model

Under MVCC, **writers don't block readers and readers don't block writers**. Each row has multiple versions;
each transaction reads the version consistent with its snapshot.

```
Tuple header (already reserved in Phase 3 — see 02 § 3.3):
  xmin      : txn that created this version
  xmax      : txn that deleted/superseded it (0 = still live)
  next_ver  : pointer (RID) to the next version in the chain

Visibility of a version V to a snapshot S = {xmin_s, xmax_s, active[]}:
  visible(V) =  Committed(V.xmin) ∧ V.xmin < xmax_s ∧ V.xmin ∉ active
              ∧ ( V.xmax == 0 ∨ ¬Committed(V.xmax) ∨ V.xmax ≥ xmax_s ∨ V.xmax ∈ active )
```

In prose: *the version was created by a transaction that had committed when my snapshot was taken, and was not
deleted by a transaction that had committed when my snapshot was taken.*

### 5.2 Version storage: which way to chain

| Scheme | Newest version location | Reads | Writes | Used by |
|---|---|---|---|---|
| **Append-only, N2O** (new-to-old) | in the main table; chain points backward to older | fast (newest first) | must update index? no — the head RID stays put | recommended |
| Append-only, O2N | old version stays at head, walk forward | slow reads | no index update | rarely right |
| **Delta store** | main table holds newest; deltas in a separate undo area | fast | compact | Oracle, MySQL |

**Recommendation: append-only, newest-to-oldest, versions stored in the same heap.** The head of the chain
keeps its RID, so secondary indexes never need updating for a non-key update — which is the whole ballgame
for update-heavy workloads. Combined with your existing one-hop forwarding machinery, the migration from
Phase 3's design is natural.

### 5.3 Snapshot isolation and its one flaw

Snapshot isolation gives you: no dirty reads, no non-repeatable reads, no phantoms, and read-only transactions
that never block and never abort. It is what most people actually want.

It permits exactly one anomaly, **write skew**:

```
  Invariant: at least one doctor must be on call.  Currently: Alice=on, Bob=on.
  T1: reads (Alice on, Bob on) → "Bob is on, safe" → sets Alice = off
  T2: reads (Alice on, Bob on) → "Alice is on, safe" → sets Bob  = off
  Both commit. No write-write conflict (disjoint writes). Invariant violated.
```

Detecting it requires **SSI (serializable snapshot isolation)**: track read/write dependencies and abort when a
"dangerous structure" (two consecutive rw-antidependencies) appears. This is PostgreSQL's approach and it's
publishable-paper territory (Cahill et al., Ports & Grittner). **Plan: ship snapshot isolation as the default
in Phase 12; implement SSI in Phase 16 as a stretch goal, or offer `SELECT ... FOR UPDATE` as the practical
escape hatch.** Documenting that you know SI permits write skew, can construct the example, and chose your
mitigation deliberately is worth more in an interview than a half-working SSI.

### 5.4 Garbage collection

Versions accumulate forever without a vacuum. A background thread computes the **oldest active snapshot's
`xmin`** across all live transactions and reclaims any version whose `xmax` is committed and older than it —
nobody can ever see it again.

The hazard is the classic one: a single long-running read transaction pins `xmin` and blocks *all* reclamation,
so the table bloats without bound. Every MVCC system has this problem. Mitigations to implement: a
configurable maximum transaction age, monitoring/metrics on the oldest snapshot, and a warning in the log.
It's a good thing to know about and mention.

---

## 6. Write-ahead logging

### 6.1 Log record format

```
LogRecord header (32 bytes, then type-specific payload)
┌────┬───┬────────────────────────────────────────────────────────────┐
│  0 │ 4 │ size        u32   total record length (for forward scan)    │
│  4 │ 8 │ lsn         u64   this record's LSN = its byte offset       │
│ 12 │ 8 │ prev_lsn    u64   previous record OF THIS TXN (undo chain)  │
│ 20 │ 8 │ txn_id      u64                                             │
│ 28 │ 2 │ type        u16                                             │
│ 30 │ 2 │ flags       u16                                             │
└────┴───┴────────────────────────────────────────────────────────────┘
+ payload, + trailing u32 CRC32C over the whole record
```

Making **LSN == byte offset in the WAL file** is the trick that makes everything else easy: seeking to an LSN
is a `pread`, comparing LSNs is comparing positions, and "has this page's change been flushed" is one integer
comparison. Every serious implementation does this.

Record types:

| Type | Payload | Undo? | Redo? |
|---|---|---|---|
| `BEGIN` | — | — | — |
| `COMMIT` / `ABORT` / `TXN_END` | — | — | — |
| `INSERT` | rid, tuple after-image | delete rid | insert tuple |
| `MARK_DELETE` / `APPLY_DELETE` | rid, tuple before-image | reinsert | delete |
| `UPDATE` | rid, before-image, after-image | write before | write after |
| `NEW_PAGE` | prev_page_id, new_page_id | dealloc | alloc + init |
| `INDEX_INSERT` / `INDEX_DELETE` | index_oid, key, rid | inverse | apply |
| `BTREE_SMO` | all affected page images | **redo-only** | replay split/merge |
| `CLR` | undone_lsn, **undo_next_lsn**, redo payload | never undone | redo the compensation |
| `CHECKPOINT_BEGIN` | — | — | — |
| `CHECKPOINT_END` | ATT + DPT snapshot | — | — |

**Physiological logging** — logical within a page, physical across pages — is the right default: log "insert
this tuple into slot 7 of page 42" rather than the entire 8 KiB page image. Compact, and idempotent enough for
redo when combined with the page LSN check. The exception is SMOs and page compaction, where a full-page image
is simpler and safer.

### 6.2 Log manager

```cpp
class LogManager {
 public:
  lsn_t AppendRecord(const LogRecord&);        // buffers; returns assigned LSN
  Status Flush(lsn_t up_to);                   // blocks until durable
  lsn_t GetFlushedLsn() const;                 // atomic load — the buffer pool's WAL-rule check
  Status Checkpoint();
  Status TruncateUpTo(lsn_t);                  // after checkpoint, reclaim WAL space
 private:
  alignas(kCacheLineSize) std::atomic<lsn_t> next_lsn_, flushed_lsn_;
  std::mutex append_latch_;
  std::array<Buffer, 2> buffers_;              // double buffering
  std::jthread flush_thread_;
};
```

**Double-buffered log buffer:** appenders write into buffer A while the flush thread writes buffer B to disk.
Swap on flush. Without this, every appender blocks on the flushing thread's I/O.

### 6.3 Group commit

`F_FULLFSYNC` may cost 5–10 ms. One fsync per transaction caps you at ~100–200 TPS, which will look
embarrassing on a benchmark. **Group commit** amortizes it:

```
Committer thread:
  1. append COMMIT record, record my_lsn, register on the commit waiter list
  2. sleep briefly (Options::group_commit_us, e.g. 500µs) OR until buffer is full
  3. one thread performs the single fsync covering ALL records up to the current tail
  4. every waiter with lsn <= flushed_lsn is woken and returns success
```

Throughput goes from `1/fsync_latency` to `batch_size/fsync_latency` with no loss of durability — every
transaction still returns only after *its* record is on stable storage. This is a genuinely great benchmark to
include (TPS vs. `group_commit_us`, showing the latency/throughput knob), and it's the kind of systems
reasoning that reads as senior.

---

## 7. ARIES recovery

Three principles, and they're worth memorising because they're the whole design:

1. **Write-ahead logging** — log the change before writing the page.
2. **Repeating history during redo** — on restart, redo *everything*, including the actions of transactions
   that will subsequently be rolled back. This restores the exact page state at crash time, which is what makes
   undo well-defined.
3. **Logging changes during undo** — CLRs, so that a crash *during* recovery doesn't repeat undo work.

### 7.1 Fuzzy checkpointing

A "sharp" checkpoint (quiesce, flush everything) stalls the database. A **fuzzy checkpoint** doesn't:

```
CHECKPOINT_BEGIN                                   ← record its LSN
  snapshot ATT (active transaction table: txn_id → last_lsn, state)
  snapshot DPT (dirty page table: page_id → recLSN, the LSN of the change that first dirtied it)
CHECKPOINT_END(ATT, DPT)
  persist begin_checkpoint_lsn into the file header (durably)
```

Nothing is flushed synchronously — the bgwriter flushes lazily. `recLSN` is the key field: it's the earliest
log record that might need to be redone for that page, and `min(recLSN)` over the DPT becomes the redo
starting point.

### 7.2 The three phases

```
                 begin_ckpt        RedoLSN = min(DPT.recLSN)              crash
   log ───────────────┼────────────────┼─────────────────────────────────────┤
                      │                │                                     │
        ANALYSIS  ────┴────────────────────────────────────────────────────► │  scan forward
                      rebuild ATT and DPT to their state at crash             │
                                       │                                     │
        REDO      ─────────────────────┴───────────────────────────────────► │  scan forward
                      repeat history: redo everything, winners AND losers     │
                                                                             │
        UNDO      ◄──────────────────────────────────────────────────────────┘  scan backward
                      roll back losers (uncommitted at crash), writing CLRs
```

**Analysis** — start at `begin_checkpoint_lsn`, scan forward to the end of the log.
- Transaction records update the ATT: `BEGIN` adds, `COMMIT`/`ABORT` marks, `TXN_END` removes.
- Update records add `page_id → recLSN` to the DPT if not already present.
- Output: the set of **losers** (in ATT, not committed) and `RedoLSN = min(recLSN)` over the DPT.

**Redo** — start at `RedoLSN`, scan forward, and for each redoable record:
```
if page_id ∉ DPT:                       skip   (page was flushed before the crash)
if DPT[page_id].recLSN > record.lsn:    skip   (this change is already on the flushed page)
fetch the page;
if page.lsn >= record.lsn:              skip   (the change is already applied)  ← the idempotence check
else: apply the change; page.lsn = record.lsn
```
That third check — comparing the record's LSN with the page's stored LSN — is why redo is **idempotent**, and
therefore why crashing during recovery is safe. It's the single most important line in ARIES.

**Undo** — take all log records of loser transactions, put their `lastLSN`s in a max-heap, and repeatedly
process the highest LSN:
```
rec = read(max_lsn_in_heap)
if rec is a CLR:      push rec.undo_next_lsn        (skip already-undone work)
else:                 apply the inverse of rec
                      write CLR{undone_lsn = rec.lsn, undo_next_lsn = rec.prev_lsn}
                      push rec.prev_lsn
when a transaction's chain reaches 0: write TXN_END
```
Processing in **globally descending LSN order** (not per-transaction) is what makes it a single backward pass.

**CLRs are never undone** — that's their entire purpose. If you crash during undo and restart, redo replays the
CLRs (so the undone work stays undone), and undo resumes at `undo_next_lsn`, skipping what was already
compensated. Without CLRs, repeated crashes during recovery could undo the same action many times, and with
non-idempotent operations that's corruption.

### 7.3 Testing recovery — the part that actually matters

Recovery code that has never been executed under a real crash is decorative. Build this in Phase 7 and run it
in CI forever:

```cpp
class FaultInjectingDiskManager : public DiskManager {
  // Injects: fail after N writes; torn write (write only the first half of a page);
  // reorder writes; succeed the write but drop it on "power loss"; fail fsync.
};
```

The harness:
```
for N in 1 .. (number of writes a workload performs):
    run workload W in a fresh DB, crash at write N
    reopen the DB (triggering recovery)
    assert: (a) every txn that returned "committed" is fully present
            (b) no txn that had not committed is present, even partially
            (c) all structural invariants hold (B-tree Validate(), page checksums, FSM consistency)
            (d) recovering the SAME state twice yields the same result (idempotence)
```

Then run the whole thing again on the recovered database, to prove recovery-of-recovery works. This exhaustive
crash matrix is the strongest correctness evidence in the project and, honestly, is the thing that separates
"I built a database" from "I built a database that works." **Put the crash-matrix results in your README.**

---

## 8. Threading model

### 8.1 Threads

```
┌─────────────────────────────────────────────────────────────────────────┐
│  Foreground                                                              │
│    Phase 1–11: thread-per-connection (simple, fine to ~100 connections)  │
│    Phase 15+ : fixed worker pool + task queue, connections are tasks     │
├─────────────────────────────────────────────────────────────────────────┤
│  Background (all std::jthread, all stop_token-aware)                     │
│    log_writer     — drains the log buffer, performs group-commit fsync   │
│    bgwriter       — flushes dirty pages ahead of eviction demand         │
│    checkpointer   — periodic fuzzy checkpoint + WAL truncation           │
│    deadlock_detector — waits-for cycle detection every 100 ms            │
│    vacuum         — MVCC version GC + FSM rebuild (Phase 12+)            │
│    stats_collector— periodic ANALYZE on tables with churn (Phase 14+)    │
└─────────────────────────────────────────────────────────────────────────┘
```

**`std::jthread` + `std::stop_token` is exactly right here** and is one of the best C++20 features for this
project. Background threads that block on a condition variable must use `std::condition_variable_any::wait`
with a stop token, so shutdown is immediate rather than "wait up to one poll interval." The classic embarrassing
bug in database projects is a `Close()` that takes 5 seconds because the checkpointer is sleeping; this fixes
it structurally.

Shutdown order matters and should be explicit in `Database::~Database()`:
```
stop accepting new connections → drain/abort active txns → stop vacuum, stats, deadlock detector
→ final checkpoint → stop bgwriter (flush all) → stop log writer (final fsync)
→ mark clean_shutdown in the header → close files
```
Setting `clean_shutdown` lets a subsequent open skip recovery entirely — and lets your tests assert that an
*unclean* open actually ran recovery.

### 8.2 Latch ordering

The global partial order, to be documented and never violated:

```
catalog_latch  →  table_latch  →  buffer_pool_shard_latch  →  page_latch  →  replacer_latch
lock_manager map latch → lock_request_queue latch
log_manager append_latch : LEAF — acquire nothing while holding it
```

Additional hard rules:
- **Never hold a buffer-pool shard latch across a syscall.** (Enforced by the `Loading` frame state.)
- **Never acquire a transaction lock while holding a latch.** Latches are not deadlock-detected; a lock wait
  under a latch is an undetectable hang.
- B+ tree descents acquire page latches strictly **top-down** (root → leaf), never bottom-up. This ordering
  *is* what makes latch crabbing deadlock-free.
- Enforce it in debug builds: a thread-local latch stack with a `SLATE_ASSERT` on push that the new latch's
  rank exceeds the top of stack. ~40 lines, catches ordering violations the instant they happen instead of
  as a 1-in-10,000 hang.

### 8.3 Concurrency primitives

- `std::shared_mutex` for page latches and read-mostly maps (catalog). Note it's not upgradable — an
  R→W upgrade must release and re-acquire, and you must re-validate state afterward. This bites in the
  B+ tree; it's another argument for the optimistic-descent-with-restart pattern.
- `std::atomic<T>` with **explicit memory orders**. On AArch64 (your M2) the default `seq_cst` costs real
  barriers, and — more importantly — sloppy relaxed orderings that "work" on x86 will genuinely break here.
  Treat your dev machine as a free race detector. Use `acquire`/`release` deliberately and comment *why*
  at each use; `relaxed` only for statistics counters.
- `std::atomic_ref` for atomically touching fields inside page buffers without making the whole struct atomic.
- **False sharing:** pad hot per-thread/per-frame counters to `kCacheLineSize` (128 on Apple Silicon).
  Two atomics in the same cache line ping-ponging between cores can cost more than the lock you removed.
- Avoid lock-free data structures in v1. A correct mutex-based lock manager beats a subtly broken lock-free
  one, and TSan can't always save you. The one place lock-free pays off — the buffer pool page table — is a
  well-defined Phase 14 optimization with a clear before/after benchmark.
