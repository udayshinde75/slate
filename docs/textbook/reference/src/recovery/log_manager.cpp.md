# `src/recovery/log_manager.cpp`

**Why it exists.** The log of [`log_manager.h`](log_manager.h.md). [Chapter 13](../../../13_write_ahead_logging.md) follows a record to the disk.

### `LogManager::Append`

<!--facts-->**Where** [log_manager.cpp:133–162](../../../../../src/recovery/log_manager.cpp#L133) · **Called by** `BPlusTree::LogAndStamp`, `BPlusTree::Remove`, `BPlusTree::SplitLeafAndInsert`, `RecoveryManager::Undo`, `StructureChange::Install`, `TableHeap::Create`, `TableHeap::LogAndStamp`, `TransactionManager::Abort`, `TransactionManager::Commit` and 1 more · **Calls** `LogManager::FlushLocked`, `LogRecord::EncodeInto`, `LogRecord::EncodedSize`, `Status::OutOfRange` · **Runs in the tests** 616,537<!--/facts-->

1. Too large for the buffer: refused.
2. Latch. After an earlier write error: that error.
3. No room: write first, in a loop, since another may fill the buffer meanwhile.
4. The LSN is the place in the buffer plus its beginning. Encode directly into it.
5. Wake the background thread.

**The CRC is computed under the latch.** For a normal record that is some nanoseconds; for an SMO with four pages, 32 KiB, during which nobody else can append. Reserving the space under the latch and encoding outside it would be faster and needs to know when all writers of a buffer are ready.

### `LogManager::FlushLocked`

<!--facts-->**Where** [log_manager.cpp:165–201](../../../../../src/recovery/log_manager.cpp#L165) · **Called by** `LogManager::Append`, `LogManager::FlushToOffset`, `LogManager::WriterLoop` · **Calls** `FileHandle::Sync`, `FileHandle::WriteAt`, `Status::operator=` · **Runs in the tests** 17,156<!--/facts-->

1. Someone is writing already: wait for him.
2. Exchange the buffers. New records go into the empty one.
3. **Release the latch,** write, sync.
4. Latch, note the result, wake all.

**Group commit** arises by itself here. While one thread syncs (4 ms, say), 20 others append their COMMIT and wait. One of them then writes all 20 with a single sync.

**Worked example.** One sync takes 4 ms. Alone: 250 commits per second. With 20 threads: the first sync covers 1, then each about 19; some 19 × 250 ≈ 4,750 per second. No commit waits longer than two syncs.

### `LogManager::FlushToOffset`

<!--facts-->**Where** [log_manager.cpp:206–235](../../../../../src/recovery/log_manager.cpp#L206) · **Called by** `LogManager::Flush`, `LogManager::FlushAll` · **Calls** `LogManager::FlushLocked`, `Status::IoError` · **Runs in the tests** 14,022<!--/facts-->

Waits until everything up to an offset is durable. A loop: durable → done; somebody writes → wait; nothing buffered → an earlier write must have failed, error; else write oneself.

**Case study.** This error was once a further wait, for a thread that no longer existed: closing hung for ever.

### `LogManager::Flush`

<!--facts-->**Where** [log_manager.cpp:247](../../../../../src/recovery/log_manager.cpp#L247) · **Called by** `LogManager::EnsureFlushed`, `TransactionManager::Commit` · **Calls** `LogManager::FlushToOffset` · **Runs in the tests** 12,245<!--/facts-->

"The record *beginning* at this LSN is durable" = more than that many bytes are. With `>=` instead of `>`, a record that begins exactly at the edge would count as durable while not a single byte of it is: a commit reported and lost.

### `LogManager::WriterLoop`

<!--facts-->**Where** [log_manager.cpp:255–285](../../../../../src/recovery/log_manager.cpp#L255) · **Called by** `LogManager::Open` · **Calls** `LogManager::FlushLocked` · **Runs in the tests** 435<!--/facts-->

Waits for work, then 500 µs for more, then writes. For records nobody waits for. It takes the latch anew each round; holding it all the time once starved those who wanted to append.

### `LogManager::TrimTornTail`

<!--facts-->**Where** [log_manager.cpp:113–131](../../../../../src/recovery/log_manager.cpp#L113) · **Called by** `LogManager::Open` · **Calls** `FileHandle::Sync`, `FileHandle::Truncate`, `LogManager::FindEndOfRecords`, `Status::Corruption` · **Runs in the tests** 217<!--/facts-->

After a crash the end can be half-written. It is cut off, or later records would lie behind a gap.

**A safety limit:** if more follows than one buffer holds, a crash cannot be the cause. Then nothing is changed and the opening fails. **R-23:** damage *within* the last MiB cannot be told from a torn end, and committed transactions would be cut off silently.

### `LogManager::FindEndOfRecords`

<!--facts-->**Where** [log_manager.cpp:90–111](../../../../../src/recovery/log_manager.cpp#L90) · **Called by** `LogManager::TrimTornTail` · **Calls** `FileHandle::ReadAt`, `LogRecord::Decode`, `LogRecord::EncodedSize` · **Runs in the tests** 217<!--/facts-->

Reads in windows of 8 MiB. A window holds each record at least once completely.

### `LogManager::ReadFrom`

<!--facts-->**Where** [log_manager.cpp:287–310](../../../../../src/recovery/log_manager.cpp#L287) · **Called by** `RecoveryManager::Analyze`, `RecoveryManager::Redo`, `RecoveryManager::Undo`, `TransactionManager::RollbackChain` · **Calls** `FileHandle::ReadAt`, `LogRecord::Decode`, `LogRecord::EncodedSize` · **Runs in the tests** 1,030<!--/facts-->

All records from an LSN on, in memory. **R-22:** a log of 1 GiB needs more than that much memory, and recovery reads it three times. An iterator would solve both.

### `LogManager::Reset`

<!--facts-->**Where** [log_manager.cpp:312–344](../../../../../src/recovery/log_manager.cpp#L312) · **Called by** `Engine::Open`, `Engine::TrimLog` · **Calls** `FileHandle::Open`, `FileHandle::SyncDirectory`, `FileHandle::operator=`, `LogManager::FlushAll`, `LogManager::WriteWalHeader`, `Status::Internal`, `Status::IoError`, `Status::operator=`, `operator|` · **Runs in the tests** 273<!--/facts-->

Empties the log: a *new* file with an empty log is written, synced and renamed over the old. `rename` is atomic, so after a crash there is either the old or the new log. LSNs go on, since pages remember them: `origin_` takes up the difference.

If syncing the directory fails, a power cut could bring the old file back. So nothing may be written from then on.

| Function | Defined | What it does |
|---|---|---|
| `LogManager::Open` | [log_manager.cpp:13–54](../../../../../src/recovery/log_manager.cpp#L13) | Creates or opens, finds the end, starts the thread. |
| `LogManager::~LogManager` | [log_manager.cpp:56–58](../../../../../src/recovery/log_manager.cpp#L56) | `Close`. |
| `LogManager::WriteWalHeader`, `LogManager::ValidateWalHeader` | [log_manager.cpp:60–70](../../../../../src/recovery/log_manager.cpp#L60), [log_manager.cpp:72–88](../../../../../src/recovery/log_manager.cpp#L72) | 64 bytes: name, version, page size, origin, CRC. The version is written and never checked; nor does the log know which database it belongs to. |
| `LogManager::FlushAll` | [log_manager.cpp:253](../../../../../src/recovery/log_manager.cpp#L253) | Everything appended so far. |
| `LogManager::Close` | [log_manager.cpp:346–358](../../../../../src/recovery/log_manager.cpp#L346) | Writes *first*, then stops the thread. |
| `LogManager::stats` | [log_manager.cpp:360–369](../../../../../src/recovery/log_manager.cpp#L360) | Counters. |

## Tests

`log_manager_test.cpp`: order, group commit, cut ends at every byte, write errors, emptying.
