# `src/recovery/log_manager.h`

**Why it exists.** Collects log records in memory and brings them to disk, many at a time. The moment at which a transaction counts as committed lies here. **Used by** all who change something. **Implemented in** [`log_manager.cpp`](log_manager.cpp.md).

### `LogManagerOptions`

<!--facts-->**Where** [log_manager.h:41–50](../../../../../src/recovery/log_manager.h#L41)<!--/facts-->

| Member | Default | |
|---|---|---|
| `buffer_bytes` | 1 MiB, twice | Also the largest record |
| `group_commit_us` | 500 | How long the background thread waits. The comment says "0 disables batching"; commits do not wait for it in any case |
| `sync_mode` | full | |
| `trim_torn_tail` | true | Cut off a half-written end |

### `LogStats`

<!--facts-->**Where** [log_manager.h:52–65](../../../../../src/recovery/log_manager.h#L52)<!--/facts-->

Counters. `records_per_flush` shows whether group commit has any effect.

### `LogManager`

<!--facts-->**Where** [log_manager.h:67–166](../../../../../src/recovery/log_manager.h#L67)<!--/facts-->

| Member | Purpose |
|---|---|
| `active_`, `staging_` | Two buffers: one is being filled while the other is being written |
| `active_base_lsn_` | LSN of the first byte in `active_` |
| `origin_` | LSN minus place in the file |
| `append_latch_` | Protects all of this |
| `flush_done_`, `work_ready_` | For those waiting for the disk, and for the background thread |
| `flush_in_progress_` | At most one writes |
| `last_flush_status_` | An error stays for ever |
| `next_lsn_`, `flushed_lsn_` | Atomic, each on a cache line of its own |
| `writer_` | Background thread |

**An LSN is a place.** The number of the byte at which a record begins, counted as if the log had never been emptied. So it rises, is unique, and leads to the record without searching.

**Invariants.** (1) Everything below `flushed_lsn_` is durable. (2) A record lies in one piece in one buffer. (3) LSNs never go back, not even when the log is emptied.

**Why does an error stay?** After a failed write there is a hole in the log. Recovery stops there. A later record would be written, reported as durable, and never found again.

| Function | Defined | What it does |
|---|---|---|
| `LogStats::records_per_flush` | [log_manager.h:61–64](../../../../../src/recovery/log_manager.h#L61) | Records per sync. |
| `LogManager::LogManager` | [log_manager.h:72](../../../../../src/recovery/log_manager.h#L72), [log_manager.h:116](../../../../../src/recovery/log_manager.h#L116) | Private; no copying. |
| `LogManager::operator=` | [log_manager.h:73](../../../../../src/recovery/log_manager.h#L73) | No copying. |
| `LogManager::GetFlushedLsn` | [log_manager.h:87–89](../../../../../src/recovery/log_manager.h#L87) | End of what is durable. |
| `LogManager::EnsureFlushed` | [log_manager.h:90](../../../../../src/recovery/log_manager.h#L90) | `Flush`, for the pool. |
| `LogManager::next_lsn` | [log_manager.h:92–94](../../../../../src/recovery/log_manager.h#L92) | Where the next record will begin. |
| `LogManager::size_bytes` | [log_manager.h:109](../../../../../src/recovery/log_manager.h#L109) | Size of the file, buffer included. |
| `LogManager::origin` | [log_manager.h:110](../../../../../src/recovery/log_manager.h#L110) | See above. |

## Tests

`tests/unit/recovery/log_manager_test.cpp`, 20 tests.
