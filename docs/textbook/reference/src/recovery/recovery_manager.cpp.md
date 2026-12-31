# `src/recovery/recovery_manager.cpp`

**Why it exists.** The three phases of [`recovery_manager.h`](recovery_manager.h.md).

### `RecoveryManager::Analyze`

<!--facts-->**Where** [recovery_manager.cpp:32–134](../../../../../src/recovery/recovery_manager.cpp#L32) · **Called by** `Engine::Open`, `RecoveryManager::Recover` · **Calls** `LogManager::GetFlushedLsn`, `LogManager::ReadFrom`, `LogRecord::RedoPages` · **Runs in the tests** 281<!--/facts-->

Reads the log once and keeps two tables.

- **Transactions:** COMMIT → committed. ABORT → aborted. TXN-END → removed. Any other record → last LSN moves on.
- **Pages:** the first record that touches a page is noted.

**Losers** are all not committed. Records of the catalog's transaction count as committed; those without a transaction are only repeated.

**In Slate there are no checkpoint records,** so analysis begins at the start of the log, and the page table holds *every* page the log mentions. Two of redo's three filters therefore never skip anything. The work saved by checkpoints is saved by emptying the log.

### `RecoveryManager::Redo`

<!--facts-->**Where** [recovery_manager.cpp:174–334](../../../../../src/recovery/recovery_manager.cpp#L174) · **Called by** `Engine::Open`, `RecoveryManager::Recover` · **Calls** `BufferPoolManager::FetchPageWrite`, `ConstSlottedPage::free_ptr`, `DiskManager::EnsurePageCount`, `LoadU32`, `LogManager::ReadFrom`, `LogRecord::NeedsRedo`, `LogRecord::PageImage`, `LogRecord::RedoPages`, `LogRecordTypeName` and 12 more · **Runs in the tests** 138<!--/facts-->

For each record and each page it changes:

1. Is the page in the table? (always)
2. Is its recLSN not later? (always)
3. **Is the page's LSN smaller than the record's?** Only then is the change missing.
4. Apply, write the LSN into the page.

**The third makes redo repeatable.** A crash during recovery, and the next one skips what is done.

**Why repeat the losers' changes too?** *Repeating history*: afterwards the pages are exactly as at the crash, and undo can rely on what the log says about them.

Pages that did not exist are made; a page without layout is laid out first. A page with a wrong checksum ends recovery with an error (**R-5**), though in some cases the log could rebuild it.

**Case study, commit `f2fb2a2`.** A row fitted during operation because the page had been compacted first. During redo it did not fit, since compaction is not logged. `RedoPlaceAt` now compacts when needed.

### `RecoveryManager::Undo`

<!--facts-->**Where** [recovery_manager.cpp:342–460](../../../../../src/recovery/recovery_manager.cpp#L342) · **Called by** `Engine::Open`, `RecoveryManager::Recover` · **Calls** `BufferPoolManager::FetchPageWrite`, `IsUndoable`, `LogManager::Append`, `LogManager::FlushAll`, `LogManager::ReadFrom`, `LogRecord::Clr`, `LogRecord::TxnEnd`, `PageHeader::Decode`, `PageHeader::Encode` and 4 more · **Runs in the tests** 133<!--/facts-->

1. Put the last LSN of each loser into a heap, the greatest on top.
2. Take the greatest. A CLR: go to its `undo_next_lsn`. Not undoable: to the previous. Otherwise undo, write a CLR, go to the previous.
3. A transaction with nothing left gets TXN-END.

**One pass for all** instead of one per transaction, always backwards through the log.

**Difference from the live rollback.** If a record is missing from the log, this version silently goes on to the next transaction, while `RollbackChain` reports damage. The comment there says the two "must not be able to diverge"; here they do. An error would be safer.

### `UndoHeapRecord`

<!--facts-->**Where** [recovery_manager.cpp:156–172](../../../../../src/recovery/recovery_manager.cpp#L156) · **Called by** `RecoveryManager::Undo`, `TransactionManager::RollbackChain` · **Calls** `LogRecord::Clr`, `LogRecordTypeName`, `PlaceSlotImage`, `Status::Internal` · **Runs in the tests** 54,435<!--/facts-->

Restores the before-image of a slot and returns the CLR for it. Used by recovery *and* rollback, so both behave alike.

### `PlaceSlotImage`

<!--facts-->**Where** [recovery_manager.cpp:149–153](../../../../../src/recovery/recovery_manager.cpp#L149) · **Called by** `RecoveryManager::Redo`, `UndoHeapRecord` · **Calls** `SlottedPage::RedoDeleteAt`, `SlottedPage::RedoForwardAt`, `SlottedPage::RedoPlaceAt` · **Runs in the tests** 146,468<!--/facts-->

Puts a row, a forward pointer or nothing into a slot. "Nothing" had to be a case of its own: an empty image placed as a row would be a row of zero bytes, at which the next scan would fail.

| Function | Defined | What it does |
|---|---|---|
| `TxnOutcomeName` | [recovery_manager.cpp:14–21](../../../../../src/recovery/recovery_manager.cpp#L14) | Name. |
| `AnalysisResult::ToString`, `RedoStats::ToString`, `UndoStats::ToString` | [recovery_manager.cpp:23–30](../../../../../src/recovery/recovery_manager.cpp#L23), [recovery_manager.cpp:136–142](../../../../../src/recovery/recovery_manager.cpp#L136), [recovery_manager.cpp:336–340](../../../../../src/recovery/recovery_manager.cpp#L336) | One line each. |
| `RecoveryManager::Recover` | [recovery_manager.cpp:462–467](../../../../../src/recovery/recovery_manager.cpp#L462) | All three in a row; the engine calls them singly, as it has work between them. |

## Tests

See the header page. The most important are in `tests/recovery/crash_matrix_test.cpp`: the process is killed at every single write.
