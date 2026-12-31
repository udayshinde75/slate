# `src/buffer/log_flush_interface.h`

**Why it exists.** The buffer pool must not write a page before the log is safe up to that page's last change. For that it needs two functions of the log manager and not the whole class; and the log manager's module already depends on the pool's, so the reverse would be a circle. The pool owns this small interface, and `LogManager` implements it.

### `LogFlushInterface`

<!--facts-->**Where** [log_flush_interface.h:14–24](../../../../../src/buffer/log_flush_interface.h#L14)<!--/facts-->

| Function | Defined | What it does |
|---|---|---|
| `LogFlushInterface::~LogFlushInterface` | [log_flush_interface.h:16](../../../../../src/buffer/log_flush_interface.h#L16) | Virtual, so that deleting through the base is correct. |
| `LogFlushInterface::GetFlushedLsn` | [log_flush_interface.h:19](../../../../../src/buffer/log_flush_interface.h#L19) | Up to where the log is durable. The comment says "highest LSN known to be durable"; in fact the implementation returns the offset just *after* the last durable byte. |
| `LogFlushInterface::EnsureFlushed` | [log_flush_interface.h:23](../../../../../src/buffer/log_flush_interface.h#L23) | Returns when the record at this LSN is durable. |

## Tests

`LogManagerTest.BufferPoolNeverWritesAPageAheadOfTheLog`.
