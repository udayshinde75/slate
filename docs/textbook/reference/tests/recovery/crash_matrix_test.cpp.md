# `tests/recovery/crash_matrix_test.cpp`

**What it checks.** Storage without a log, killed at many moments. [Source](../../../../../tests/recovery/crash_matrix_test.cpp)

**How.** Two methods: `SIGKILL` after n operations, and an exit at *exactly* the n-th write (`SLATE_FAULT_INJECTION`). The second is needed since the first almost never hits the short moment within a header write.

**What it does not catch.** The last test documents in its comment that torn pages are detected and not repaired, "when redo lands, tighten this". It was not tightened: R-5.

**Fixtures and helpers.** `SharedProgress`, `CrashMatrixTest`, `WriteFaultMatrixTest`.

4 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [219](../../../../../tests/recovery/crash_matrix_test.cpp#L219) | `CrashMatrixTest` | `StorageStaysCoherentAcrossTheCrashSweep` | Sweeps the crash point across the workload. Each iteration is an independent database, killed at a different moment, then reopened and audited. |
| [243](../../../../../tests/recovery/crash_matrix_test.cpp#L243) | `CrashMatrixTest` | `RepeatedCrashesOnTheSameDatabaseStayCoherent` | Repeatedly crashing the same database must not degrade it: recovery has to be idempotent long before ARIES exists, because reopening already rewrites the header. |
| [344](../../../../../tests/recovery/crash_matrix_test.cpp#L344) | `WriteFaultMatrixTest` | `CoherentWhenKilledAtEveryPhysicalWrite` |  |
| [379](../../../../../tests/recovery/crash_matrix_test.cpp#L379) | `WriteFaultMatrixTest` | `TornWritesAreAlwaysDetectedNeverSilent` | A torn write leaves half a page on disk. THIS TEST DOCUMENTS THE GAP THAT PHASE 7B CLOSES. |
