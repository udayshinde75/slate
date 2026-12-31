# `src/engine/engine.h`

**Why it exists.** Puts disk, log, pool and catalog together in the right order, and takes them apart in the reverse. It is the only place that knows all of them. **Used by** the API. **Implemented in** [`engine.cpp`](engine.cpp.md).

### `EngineOptions`

<!--facts-->**Where** [engine.h:36–41](../../../../../src/engine/engine.h#L36)<!--/facts-->

Pool options, sync mode, and `run_recovery`, switched off only by tests that want to see the raw state.

### `RecoveryReport`

<!--facts-->**Where** [engine.h:43–48](../../../../../src/engine/engine.h#L43)<!--/facts-->

Whether recovery ran and what each phase did.

### `Engine`

<!--facts-->**Where** [engine.h:50–113](../../../../../src/engine/engine.h#L50)<!--/facts-->

| Member | Must live longer than |
|---|---|
| `disk_` | log and pool |
| `log_` | pool, whose destructor flushes and asks the log |
| `pool_` | catalog |
| `catalog_` | |
| `next_txn_id_`, `recovery_` | |
| `failure_`, `failure_latch_`, `failed_` | the first serious error |
| `opened_`, `closed_` | |

Members are destroyed in reverse order of declaration, so the declaration order *is* the rule.

**After a serious error the engine stops.** If the log cannot be written, the truth is unknown. Every further operation gets the first error, until the database is reopened and recovery restores order. PostgreSQL took the same decision in 2018, when it became known that a repeated `fsync` can report success for data that was lost.

**Neither copied nor moved.** Lives behind a `unique_ptr`.

| Function | Defined | What it does |
|---|---|---|
| `Engine::Engine` | [engine.h:56](../../../../../src/engine/engine.h#L56), [engine.h:98](../../../../../src/engine/engine.h#L98) | Private; no copying. |
| `Engine::operator=` | [engine.h:57](../../../../../src/engine/engine.h#L57) | No copying. |
| `Engine::disk`, `Engine::pool`, `Engine::log`, `Engine::catalog` | [engine.h:59](../../../../../src/engine/engine.h#L59), [engine.h:60](../../../../../src/engine/engine.h#L60), [engine.h:61](../../../../../src/engine/engine.h#L61), [engine.h:62](../../../../../src/engine/engine.h#L62) | The parts. |
| `Engine::recovery` | [engine.h:63](../../../../../src/engine/engine.h#L63) | The report. |
| `Engine::next_txn_id`, `Engine::set_next_txn_id` | [engine.h:68](../../../../../src/engine/engine.h#L68), [engine.h:69](../../../../../src/engine/engine.h#L69) | The next transaction number. |
