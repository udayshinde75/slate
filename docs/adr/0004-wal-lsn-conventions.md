# ADR-0004: LSN boundary conventions in the write-ahead log

## Status
Accepted (2026-07-30).

## Context
`LSN == byte offset in the WAL file` is the central simplification of the log: seeking to an LSN is a
`pread`, comparing LSNs is comparing positions, and "is this page's change durable" is one integer
comparison. But it creates two *different* kinds of offset that are both spelled `lsn_t`:

- a **start offset** — where a record begins, which is what `Append` returns
- an **end offset** — one past the last byte, which is what `next_lsn_` and `flushed_lsn_` hold

Mixing them produced three separate bugs in a single phase:

1. `Flush(lsn)` returned success on `lsn <= flushed_lsn_`. A record beginning exactly at the flush
   boundary was reported durable while still unwritten — **a transaction could return committed with
   its COMMIT record not on disk**, precisely what a WAL exists to prevent.
2. Correcting that to `>=` made `FlushAll()` spin forever, because it passes an end offset.
3. After introducing `FlushToOffset`, `FlushAll()` still routed through `Flush()` and inherited its
   `+1`, asking for one byte more than the log contained and waiting for it indefinitely.

Every one of these is a one-character difference with an outage-shaped consequence.

## Decision
**One predicate, stated once.** All waiting goes through:

```cpp
Status FlushToOffset(lsn_t end_offset);   // blocks until end_offset BYTES are durable
```

The two public entry points convert to it explicitly, and each conversion is documented at the point
of conversion:

```cpp
Status Flush(lsn_t start_lsn) { return FlushToOffset(start_lsn + 1); }
Status FlushAll()             { return FlushToOffset(next_lsn()); }
```

`+1` is sufficient — not merely necessary — because a record is never split across flushes: `Append`
guarantees it lands contiguously in one buffer, so if any byte of it is durable, all of it is.

## Consequences
- No caller has to reason about which kind of offset it holds; there is one place where the
  convention lives.
- `FlushToOffset` **returns `kIoError` rather than waiting** when it can prove no progress is
  possible (nothing buffered, no flush running, target still short). Waiting for work nobody can
  perform is a deadlock, not caution — and that is exactly what hung `Close()`, which joins the
  writer thread before draining.
- `Close()` drains *before* stopping the writer, so `FlushAll()` still has a thread able to act.

## What actually found the bug
Not inspection — four rounds of reasoning about the code produced three wrong diagnoses in a row.
What settled it in one run was printing five numbers at the point of failure:

```
end=3115  flushed=3114  next=3114  base=3114  active=0  pending=0  last_flush=OK
```

Everything was flushed; the caller was asking for a byte past the end of the log. On concurrent code,
instrument before theorising.

## Process note
The hang was made much harder to find by changing the flush predicates and the writer loop in the
same edit, which made it impossible to attribute. One behavioural change per test run on concurrent
code.
