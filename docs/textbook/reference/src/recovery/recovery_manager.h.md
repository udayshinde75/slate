# `src/recovery/recovery_manager.h`

**Why it exists.** After a crash, brings the database to the state "all committed, nothing else". By the method *ARIES* (Mohan and others, 1992). **Used by** the engine; `UndoHeapRecord` also by the transaction manager. **Implemented in** [`recovery_manager.cpp`](recovery_manager.cpp.md); [chapter 14](../../../14_crash_recovery_and_aries.md) traces an example.

| Phase | Question | Direction |
|---|---|---|
| Analysis | Who was running, which pages were affected? | forwards |
| Redo | Repeat everything, including what will be undone | forwards |
| Undo | Take back what was not committed | backwards |

**Out of date:** the comments at lines 14–16 speak of parts to come that are finished (R-25).

### `TxnOutcome`, `TxnTableEntry`

<!--facts-->**Where** [recovery_manager.h:56–60](../../../../../src/recovery/recovery_manager.h#L56)<!--/facts-->

<!--facts-->**Where** [recovery_manager.h:65–69](../../../../../src/recovery/recovery_manager.h#L65)<!--/facts-->

How a transaction stood at the crash, and its last LSN.

### `AnalysisResult`

<!--facts-->**Where** [recovery_manager.h:71–95](../../../../../src/recovery/recovery_manager.h#L71)<!--/facts-->

Transactions, affected pages with the *first* LSN that touched them (*recLSN*), where redo begins, who loses, the highest transaction number.

### `RedoStats`, `UndoStats`

<!--facts-->**Where** [recovery_manager.h:97–106](../../../../../src/recovery/recovery_manager.h#L97)<!--/facts-->

<!--facts-->**Where** [recovery_manager.h:108–115](../../../../../src/recovery/recovery_manager.h#L108)<!--/facts-->

Counters: how often each reason for skipping applied.

### `RecoveryManager`

<!--facts-->**Where** [recovery_manager.h:125–180](../../../../../src/recovery/recovery_manager.h#L125)<!--/facts-->

**Members:** log, pool, disk (not owned), and two functions for index records, supplied by the engine. So this module need not know the tree, which itself builds on the log: *dependency inversion*.

| Function | Defined | What it does |
|---|---|---|
| `RecoveryManager::RecoveryManager` | [recovery_manager.h:127–128](../../../../../src/recovery/recovery_manager.h#L127) | Remembers its helpers. |
| `RecoveryManager::set_index_redo`, `RecoveryManager::set_index_undo` | [recovery_manager.h:137](../../../../../src/recovery/recovery_manager.h#L137), [recovery_manager.h:146](../../../../../src/recovery/recovery_manager.h#L146) | The two functions. |

## Tests

`analysis_test.cpp` (12), `redo_test.cpp` (8), `undo_test.cpp` (7), `recovery_e2e_test.cpp` (3), and the crash tests in `tests/recovery/`.
