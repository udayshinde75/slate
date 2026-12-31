# `src/engine/engine.cpp`

**Why it exists.** Opening, recovering, closing.

### `Engine::Open`

<!--facts-->**Where** [engine.cpp:11–126](../../../../../src/engine/engine.cpp#L11) · **Called by** `Database::Open`, `Fixture::Fixture` · **Calls** `BPlusTree::RedoIndexRecord`, `BufferPoolManager::Create`, `BufferPoolManager::FlushAll`, `BufferPoolManager::set_log`, `Catalog::AddMissingSystemTables`, `Catalog::AttachLog`, `Catalog::Open`, `DatabaseHeader::clean_shutdown`, `DatabaseHeader::set_clean_shutdown` and 18 more · **Runs in the tests** 284<!--/facts-->

1. **Disk file.** Before anything in it is used, the log is opened too: a database whose log cannot be opened must not be touched.
2. **Does the log fit?** Its end must not lie before the last checkpoint. If it does, the log was lost or exchanged: an error if the database was not closed properly; otherwise a new log begins at the right LSN.
3. **Closed properly?** Then nothing to recover.
4. **Mark as "not closed properly"** from now on.
5. Pool, connected to the log.
6. **Recovery**, if needed: analysis, redo, flush, forget the free list, undo, flush, checkpoint.
7. Catalog: create or load. Connect it to the log.
8. **Next transaction number:** the greater of header and log. A number used twice would connect the records of two transactions.
9. After recovery, begin a fresh log.
10. An old file format gets the missing system tables, *then* the new version number, so an interruption repeats the step.

**Crash during opening:** recovery begins again from the same log; each step can be repeated.

**Why forget the free list?** Allocation of pages is not logged. After a crash, a page can be on the list and in use as well. Losing some pages for ever is the smaller evil; it is a leak and not damage.

### `Engine::UndoIndexRecord`

<!--facts-->**Where** [engine.cpp:128–159](../../../../../src/engine/engine.cpp#L128) · **Called by** `Database::Open`, `Engine::Open` · **Calls** `BPlusTree::Insert`, `BPlusTree::Lookup`, `BPlusTree::Open`, `BPlusTree::Remove`, `BPlusTree::set_log`, `BufferPoolManager::FetchPageRead`, `PageHeader::Decode`, `RID::operator==`, `ReadPageGuard::data` and 2 more · **Runs in the tests** 98,139<!--/facts-->

Undoes an index change *through the tree*: the key may have moved to another leaf since, so the page in the record says nothing.

Deleting checks that the key still belongs to the same row: in a unique index, another row may have it by now. Inserting accepts that the key is already there. So doing it twice is harmless.

The tree gets the log but no transaction: the change must be repeated by redo and never undone. The caller's CLR notes that it happened. **A crash between the two** repeats the undoing, harmless as shown.

### `Engine::FreeStorage`

<!--facts-->**Where** [engine.cpp:161–177](../../../../../src/engine/engine.cpp#L161) · **Called by** `Connection::CommitTransaction`, `Connection::UndoTo` · **Calls** `BPlusTree::Open`, `BPlusTree::PageIds`, `BufferPoolManager::DeletePageAfter`, `BufferPoolManager::FetchPageRead`, `ConstSlottedPage::next_page`, `ReadPageGuard::data` · **Runs in the tests** 10,722<!--/facts-->

The pages of a dropped table or index are collected first and then queued for freeing, which waits until the commit is durable. Both steps read the whole chain or tree.

### `Engine::TrimLog`

<!--facts-->**Where** [engine.cpp:179–189](../../../../../src/engine/engine.cpp#L179) · **Called by** `Connection::CommitTransaction`, `Engine::Close`, `Engine::Open` · **Calls** `BufferPoolManager::FlushAll`, `BufferPoolManager::ReclaimDeletedPages`, `DiskManager::Checkpoint`, `DiskManager::mutable_header`, `LogManager::FlushAll`, `LogManager::Reset`, `LogManager::next_lsn`, `LogManager::size_bytes` · **Runs in the tests** 420<!--/facts-->

1. Flush the log. 2. Free pages. 3. Flush the pool: every change is now in the data file. 4. Write the header with the LSN. 5. Empty the log.

**The order.** If the log were emptied before the pages are durable, a crash would lose them. If a crash comes between 4 and 5, the log is longer than needed, and the page LSNs show redo that nothing is to be done.

**Precondition:** no transaction is open, since the log is also needed for rolling back.

### `Engine::Fail`

<!--facts-->**Where** [engine.cpp:191–195](../../../../../src/engine/engine.cpp#L191) · **Called by** `Connection::AbortTransaction`, `Connection::CommitTransaction`, `Connection::UndoTo` · **Calls** `Status::operator=` · **Runs in the tests** 1<!--/facts-->

Remembers the *first* error; later ones are mostly its consequences. The flag is set last with release, so `failure()` normally needs only one atomic read.

### `Engine::Close`

<!--facts-->**Where** [engine.cpp:217–229](../../../../../src/engine/engine.cpp#L217) · **Called by** `Database::Close`, `Engine::~Engine` · **Calls** `DiskManager::Close`, `DiskManager::set_clean_on_close`, `Engine::TrimLog`, `Engine::failure` · **Runs in the tests** 284<!--/facts-->

A second call does nothing. After an error the database is *not* marked as closed properly, so that the next opening recovers. Otherwise: trim the log, set the mark, close log and disk.

| Function | Defined | What it does |
|---|---|---|
| `Engine::~Engine` | [engine.cpp:206–215](../../../../../src/engine/engine.cpp#L206) | Closes, ignoring errors, then destroys catalog, pool, log, disk explicitly. |
| `Engine::failure` | [engine.cpp:197–204](../../../../../src/engine/engine.cpp#L197) | The error that stopped the engine, or success. |

## Tests

No unit tests of its own. `tests/recovery/auto_recovery_test.cpp` and `tests/unit/api/*` go through it.
