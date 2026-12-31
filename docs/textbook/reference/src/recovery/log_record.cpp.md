# `src/recovery/log_record.cpp`

**Why it exists.** Makes records, writes them as bytes, reads them.

### `LogRecord::EncodeInto`

<!--facts-->**Where** [log_record.cpp:248–287](../../../../../src/recovery/log_record.cpp#L248) · **Called by** `LogManager::Append` · **Calls** `Crc32c`, `LogRecord::EncodedSize`, `Status::InvalidArgument`, `Status::OutOfRange`, `StoreU16`, `StoreU32`, `StoreU64` · **Runs in the tests** 616,549<!--/facts-->

Header, fixed part, images, then a CRC32C over everything before it. The numbers are little-endian whatever the machine.

### `LogRecord::Decode`

<!--facts-->**Where** [log_record.cpp:300–345](../../../../../src/recovery/log_record.cpp#L300) · **Called by** `LogManager::FindEndOfRecords`, `LogManager::ReadFrom` · **Calls** `Crc32c`, `IsValidLogRecordType`, `LoadU16`, `LoadU32`, `LoadU64`, `LogRecord::PeekSize`, `Status::Corruption` · **Runs in the tests** 1,588,707<!--/facts-->

1. Fewer bytes than a header: error.
2. Size below the least or above 4 MiB: error. **Before** anything is allocated, since the size may be garbage.
3. CRC over the whole record. Wrong: `kCorruption`.
4. Kind and lengths must fit the size.

The end of the log is recognised by a record that fails here. A record is accepted only if all of it has arrived: the property a commit rests on.

**R-24.** The LSN *in* the record is not compared with the place it was read from. Old bytes that happen to be a valid record in the right place would be accepted. The log is replaced and not overwritten, so this is improbable; the check would cost one comparison.

### `LogRecord::Clr`

<!--facts-->**Where** [log_record.cpp:218–226](../../../../../src/recovery/log_record.cpp#L218) · **Called by** `RecoveryManager::Undo`, `TransactionManager::RollbackChain`, `UndoHeapRecord` · **Calls** `Basic` · **Runs in the tests** 152,575<!--/facts-->

*Compensation log record*: "I have undone something". Its `after_image` is the state restored, so that redo can repeat the undoing. `undo_next_lsn` names the next record to be undone, *skipping* the one just done. So a crash during a rollback, however often, undoes nothing twice.

### `LogRecord::BTreeSmo`, `LogRecord::AddPageImage`

<!--facts-->**Where** [log_record.cpp:181–183](../../../../../src/recovery/log_record.cpp#L181) · **Called by** `StructureChange::Install` · **Calls** `Basic` · **Runs in the tests** 1,272<!--/facts-->

<!--facts-->**Where** [log_record.cpp:189–195](../../../../../src/recovery/log_record.cpp#L189) · **Called by** `StructureChange::Install` · **Calls** `StoreU32` · **Runs in the tests** 3,397<!--/facts-->

A record with any number of whole pages: 4 bytes page number and 8,192 bytes each.

| Function | Defined | What it does |
|---|---|---|
| `Basic` | [log_record.cpp:113–119](../../../../../src/recovery/log_record.cpp#L113) | A record with kind, transaction, previous LSN. |
| `LogRecordTypeName` | [log_record.cpp:37–56](../../../../../src/recovery/log_record.cpp#L37) | Name. |
| `IsValidLogRecordType` | [log_record.cpp:58–79](../../../../../src/recovery/log_record.cpp#L58) | For decoding. |
| `IsRedoable`, `IsUndoable` | [log_record.cpp:81–95](../../../../../src/recovery/log_record.cpp#L81), [log_record.cpp:97–109](../../../../../src/recovery/log_record.cpp#L97) | The table in the header page. |
| `LogRecord::Begin`, `LogRecord::Commit`, `LogRecord::Abort`, `LogRecord::TxnEnd` | [log_record.cpp:122–124](../../../../../src/recovery/log_record.cpp#L122), [log_record.cpp:125–127](../../../../../src/recovery/log_record.cpp#L125), [log_record.cpp:128–130](../../../../../src/recovery/log_record.cpp#L128), [log_record.cpp:131–133](../../../../../src/recovery/log_record.cpp#L131) | Records without content. |
| `LogRecord::Insert`, `LogRecord::Update`, `LogRecord::Delete` | [log_record.cpp:135–141](../../../../../src/recovery/log_record.cpp#L135), [log_record.cpp:143–151](../../../../../src/recovery/log_record.cpp#L143), [log_record.cpp:153–159](../../../../../src/recovery/log_record.cpp#L153) | Rows. |
| `LogRecord::LinkPage`, `LogRecord::FormatPage` | [log_record.cpp:228–235](../../../../../src/recovery/log_record.cpp#L228), [log_record.cpp:237–241](../../../../../src/recovery/log_record.cpp#L237) | Pages of a heap. |
| `LogRecord::IndexInsert`, `LogRecord::IndexDelete` | [log_record.cpp:161–169](../../../../../src/recovery/log_record.cpp#L161), [log_record.cpp:171–179](../../../../../src/recovery/log_record.cpp#L171) | Entries in an index. |
| `LogRecord::PageImageCount`, `LogRecord::PageImageId`, `LogRecord::PageImage` | [log_record.cpp:197–200](../../../../../src/recovery/log_record.cpp#L197), [log_record.cpp:202–204](../../../../../src/recovery/log_record.cpp#L202), [log_record.cpp:206–208](../../../../../src/recovery/log_record.cpp#L206) | Reading an SMO record. |
| `LogRecord::RedoPages` | [log_record.cpp:210–216](../../../../../src/recovery/log_record.cpp#L210) | Which pages redo must look at; a new vector each time. |
| `LogRecord::EncodedSize` | [log_record.cpp:244–246](../../../../../src/recovery/log_record.cpp#L244) | Size in bytes. |
| `LogRecord::PeekSize` | [log_record.cpp:289–298](../../../../../src/recovery/log_record.cpp#L289) | Reads the size only. |
| `LogRecord::ToString` | [log_record.cpp:347–356](../../../../../src/recovery/log_record.cpp#L347) | One line for people and debugging. No program in the repository calls it. |
