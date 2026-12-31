# 13. Write-ahead logging

How a commit can be safe and fast. **Files:** [`log_manager.h`](reference/src/recovery/log_manager.h.md), [`log_record.h`](reference/src/recovery/log_record.h.md). **After this:** [recovery](14_crash_recovery_and_aries.md).

## 13.1 The problem

A transaction has changed 20 pages. `COMMIT` promises: this remains, even if the power fails now.

**Simple solution:** write the 20 pages and sync. Two faults. It is slow: 20 places on the disk. And it is *wrong*: if the power fails after the tenth, half a transaction is on the disk and nobody knows which half.

**Intuition.** A ship's log. You do not rebuild the ship after each event; you write down in one line what happened, at the end of the book. After an accident you can reconstruct everything from the book.

## 13.2 The two rules

> **1. Log first.** A changed page may go to the disk only when the log record of the change is there.
>
> **2. Log at commit.** A transaction is committed when all its records, up to COMMIT, are on the disk.

The first makes it possible to *undo*: whatever is on the disk, there is a note of how it was. The second makes it possible to *repeat*.

Data pages may be written at any time, before the commit (*steal*) or long after (*no force*). [Chapter 2](02_architecture.md) has the table.

**Why is this fast?** A log is written only at its end, one place, and it is small. And one sync serves many transactions.

## 13.3 The LSN

Every record has a number, the *log sequence number*. In Slate it is the **place of the record in the log**, in bytes, counted from the beginning of time. So it

- grows,
- is unique,
- leads to the record without searching.

| Where | Which LSN |
|---|---|
| in each page | the last record that changed it |
| in each record | `prev_lsn`: the previous one of the same transaction |
| in the log manager | `flushed_lsn`: up to where everything is durable |

Rule 1 thus becomes one comparison: page LSN < `flushed_lsn`, or else flush first.

When the log is emptied, LSNs go on counting. If they began again at 0, every page on the disk would seem to come from the future, and recovery would skip all changes. A number in the file's header, `origin`, holds the difference.

**A trap with a history.** A record has a beginning *and* an end. "Durable up to here" is an *end*; a page's LSN is a *beginning*. ADR-0004 reports three faults from mixing them up:

1. `lsn <= flushed_lsn` declared a record durable that begins exactly where the durable part ends, so a `COMMIT` that was not yet written counted as done.
2. The repair with `>=` in another place made flushing everything loop for ever.
3. Flushing everything by calling the function for a single record, plus one, waited for bytes that never came.

Since then there is one function for ends, `FlushToOffset(end)`, and the one for a record calls it with `start + 1`. The cause was found by printing five numbers, after three wrong theories. Hence the ADR's advice: "instrument before theorising".

## 13.4 What a record contains

```text
0     4     12        20      28    30    32                 62
|size |lsn  |prev_lsn |txn_id |type |flags| fixed part (30)  | before | after | CRC |
```

For an `UPDATE`: the address, the row *before* (for undo) and *after* (for redo). At least 66 bytes.

**Which language does the log speak?**

| | "In page 7 …" | Problem |
|---|---|---|
| Physical | bytes 7,842 to 7,891 are now … | long; false as soon as rows are moved within the page |
| Logical | insert this row into table t | cannot be repeated on a half-written state |
| **Physiological** (Slate) | slot 5 of the page is now this row | page exact, contents free |

*Physical to a page, logical within a page.* That is why compacting a page need not be logged: slot 5 remains slot 5.

## 13.5 The path of a record

`COMMIT` of transaction 5 from the trace in the next chapter:

| Step | Where | State |
|---|---|---|
| 1 | [`LogManager::Append`](../../src/recovery/log_manager.cpp#L133): latch; LSN = 1810; encode into the active buffer; release | in memory |
| 2 | [`LogManager::Flush`](../../src/recovery/log_manager.cpp#L247)(1810): `flushed_lsn` is 1810 or less, so not durable yet | |
| 3 | Is somebody writing? No. So I do it | |
| 4 | Exchange the buffers; release the latch | new records go into the other |
| 5 | `pwrite` | in the kernel |
| 6 | `F_FULLFSYNC` or `fdatasync` | **on the disk** |
| 7 | Latch, `flushed_lsn` = 1876, wake all | durable |
| 8 | Release the locks, return to the caller | "done" |

**Step 2 contains a trap.** "Durable up to 1810" means that the bytes *before* 1810 are there. The record *begins* at 1810. So the comparison must be `flushed > lsn`, not `>=`. One character; with the wrong one, a commit would be reported of which not a single byte is on the disk.

**Two buffers,** so that others can append while one is being written.

## 13.6 Group commit

A sync takes some 3 ms, whether for 100 bytes or 100 KB. Alone: about 350 commits per second. While one thread syncs, others append their COMMIT and wait. The next one writes for all of them.

**Timeline** with sync = 3 ms:

| ms | T1 | T2 | T3 | On disk |
|---|---|---|---|---|
| 0 | append, sync … | | | |
| 1 | | append, wait | | |
| 2 | | | append, wait | |
| 3 | done | sync for 2 *and* 3 … | | T1 |
| 6 | | done | done | T1, T2, T3 |

**Measured** (Apple M2, `F_FULLFSYNC`, each thread its own table, three runs):

| Threads | Commits/s | Commits per sync |
|---|---|---|
| 1 | 281–351 | 1.0 |
| 2 | 358–399 | 1.1 |
| 8 | 1,221–1,538 | 4.2 |
| 16 | 2,784–3,006 | 8.2 |

Syncs per second stay at about 350 throughout. The number per sync is about *half* the threads: whoever has just been woken arrives too late for the sync that starts at that moment. Without any sync it is some 100,000 commits per second; that is the price of durability, a factor of 300.

**Nobody waits on purpose.** Some systems delay a commit a little so that more join in. Slate does so only for the background thread, which nobody waits for.

## 13.7 When writing fails

The disk is full, or defective. [`LogManager::FlushLocked`](../../src/recovery/log_manager.cpp#L165) keeps the *first* error for ever; every later commit gets it, and the engine stops.

**Why not try again?** After a failed write there may be a gap in the log. Recovery reads until the first broken record and stops there. A later commit, written behind the gap, would be reported as durable and never be found.

**Case study: closing for ever.** If the write fails, the buffer is empty and "durable" has not moved. A loop "wait until it is durable" then waits for someone who does not exist. That is how `Close` once hung. The loop now asks: *is there anyone at all who could wake me?*

## 13.8 The end of the log

After a crash, the last record is usually incomplete. Each has a length and a CRC, so one reads until one is wrong, and cuts there.

**But is a wrong CRC always the end?** It might be a defective place in the *middle*, with committed transactions behind it. Slate says: if more follows than fits in one buffer (1 MiB), it is damage, and refuses to open. Less than that is cut off, *silently* (R-23). A better criterion: is there another valid record behind it, whose LSN fits its place?

## 13.9 Emptying the log

The log only grows. To be allowed to throw it away, one must be sure that nobody needs it any more:

- **for redo:** all changed pages are on the disk;
- **for undo:** no transaction is open.

[`Engine::TrimLog`](../../src/engine/engine.cpp#L179) waits for a moment without transactions, flushes everything, writes the header, and *replaces* the log by an empty one: new file, sync, `rename`, sync of the directory. `rename` is atomic: afterwards there is the old one or the new one.

**The weakness.** If transactions always overlap, that moment never comes. The log grows without limit, and recovery with it (R-22). The remedy is a **fuzzy checkpoint**: write down, while everything goes on, which transactions are open and which pages are dirty since when. The record types for it exist, unused.

## 13.10 Alternatives

| | Idea | Used by |
|---|---|---|
| Rollback journal | save the *old* page first, then overwrite | SQLite, by default |
| Shadow pages | never overwrite; at the end exchange the root pointer | LMDB |
| Log only (LSM) | the log *is* the data | RocksDB |
| **WAL + ARIES** | | Slate, PostgreSQL (no undo needed), InnoDB, Db2 |

PostgreSQL needs no undo from the log: with MVCC the old versions still lie in the table.

## 13.11 Common mistakes

1. *"The log record must be written before the page is changed."* Before the page is changed *on the disk*. In memory Slate changes first.
2. *"WAL makes every write twice, so it is slower."* It turns many random writes into one at the end, and page writes are saved up.
3. *"`fsync` after each record."* Only at commit.
4. *"With an SSD, sync costs nothing."* Here 3 ms. Server SSDs with a capacitor: some 20 µs.

## 13.12 Exercises

1. Write a log with `Append`, `Flush`, `ReadAll` and CRC. Test: cut the file at *every* byte, and read what is left. No cut may give a wrong record.
2. Add group commit. Measure with 1, 4, 16 threads.
3. T1 has changed page 7, not committed. The pool must evict page 7. What happens, in which order? *(Flush the log up to the page's LSN, write the page.)*
4. Is TXN-END needed? What if it is lost? *(No: recovery finds COMMIT and does nothing. It saves work.)*

## 13.13 Questions

1. *What is the smallest thing that must be written at commit?* The log up to COMMIT.
2. *Does a transaction that only reads write to the log?* No. Its commit costs no sync.
3. *Why does Slate not overlap syncs?* One after another is simple. With several log streams order would become a problem of its own.
4. *Is `COMMIT` really safe on macOS?* With `F_FULLFSYNC`, yes, if the drive is honest. If the file system does not support it, Slate falls back to `fsync` without telling anyone.
