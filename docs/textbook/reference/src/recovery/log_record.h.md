# `src/recovery/log_record.h`

**Why it exists.** What one entry in the log says, and what it looks like in bytes. **Used by** the log manager, recovery, heap, tree and transaction manager. **Implemented in** [`log_record.cpp`](log_record.cpp.md).

### `LogRecordType`

<!--facts-->**Where** [log_record.h:35–69](../../../../../src/recovery/log_record.h#L35)<!--/facts-->

| Kind | Written by | Redo | Undo |
|---|---|---|---|
| `kBegin` | versions up to 1.1; no longer | – | – |
| `kCommit`, `kAbort`, `kTxnEnd` | transaction manager | – | – |
| `kInsert`, `kUpdate`, `kDelete` | heap | yes | yes |
| `kNewPage` | heap: a page linked or laid out | yes | – |
| `kIndexInsert`, `kIndexDelete` | tree | yes | yes, through the tree |
| `kBTreeSmo` | tree: whole images of all pages changed by a split or merge | yes | – |
| `kClr` | rollback | yes | never |
| `kCheckpointBegin`, `kCheckpointEnd` | nobody; prepared for a checkpoint beside running transactions | – | – |

### `LogRecord`

<!--facts-->**Where** [log_record.h:76–193](../../../../../src/recovery/log_record.h#L76)<!--/facts-->

**In bytes:**

```text
0     4     12        20      28    30    32                 62
|size |lsn  |prev_lsn |txn_id |type |flags| fixed part (30)  | before | after | CRC |
```

| Field | Purpose |
|---|---|
| `lsn` | Where it lies in the log |
| `prev_lsn` | The previous record of the *same transaction*: a chain for undoing |
| `txn_id` | 0 = outside any transaction |
| `rid`, `page_id` | What it changes |
| `before_image`, `after_image` | For undo and redo |
| `index_root` | Which index; undo goes through the tree |
| `undo_next_lsn` | In a CLR: what to undo next |
| `flags` | see below |

| Flag | Meaning |
|---|---|
| `kUndoOnly` | Redo passes it over, since page images carry the change |
| `kBeforeIsForward`, `kAfterIsForward` | The image is a forward pointer and not a row |
| `kFormatPage` | Lay the page out anew first |

**Physiological logging.** "Put this row in slot 5 of page 17": *physical* as to the page, *logical* inside it. Purely physical (bytes at offsets) would be longer and break when rows move inside the page. Purely logical ("insert this row into table t") could not be repeated on a half-written state.

**Size.** At least 66 bytes. An `INSERT` of a 50-byte row needs 116.

**A single class for all kinds,** with unused fields, instead of one per kind. Simple, but nothing prevents a wrong combination.

| Function | Defined | What it does |
|---|---|---|
| `LogRecord::NeedsRedo` | [log_record.h:175–177](../../../../../src/recovery/log_record.h#L175) | Redoable kind and not `kUndoOnly`. |

## Tests

`log_manager_test.cpp`: encoding and decoding, damaged bytes.
