# `tests/unit/recovery/log_manager_test.cpp`

**What it checks.** Log records and log. [Source](../../../../../../tests/unit/recovery/log_manager_test.cpp)

**How.** Encoding, damaged ends, failing writes, many threads, and that the pool never writes a page ahead of the log.

**What it does not catch.** Damage inside the last MiB (R-23).

**Fixtures and helpers.** `LogManagerTest`, `WalRuleDiskManager`.

20 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [32](../../../../../../tests/unit/recovery/log_manager_test.cpp#L32) | `LogRecord` | `RoundTripsEveryType` |  |
| [64](../../../../../../tests/unit/recovery/log_manager_test.cpp#L64) | `LogRecord` | `DetectsCorruptionAndTruncation` |  |
| [82](../../../../../../tests/unit/recovery/log_manager_test.cpp#L82) | `LogRecord` | `DecoderSurvivesRandomBytes` |  |
| [97](../../../../../../tests/unit/recovery/log_manager_test.cpp#L97) | `LogRecord` | `RejectsImplausibleSizes` | A corrupt size field must not be used to size an allocation. |
| [134](../../../../../../tests/unit/recovery/log_manager_test.cpp#L134) | `LogManagerTest` | `LsnIsTheByteOffset` | LSN == byte offset is the invariant everything else leans on. |
| [154](../../../../../../tests/unit/recovery/log_manager_test.cpp#L154) | `LogManagerTest` | `AppendMakesProgressAgainstABusyWriter` | Regression guard. The writer thread must never starve appenders. |
| [164](../../../../../../tests/unit/recovery/log_manager_test.cpp#L164) | `LogManagerTest` | `ClosesPromptly` |  |
| [175](../../../../../../tests/unit/recovery/log_manager_test.cpp#L175) | `LogManagerTest` | `FlushMakesRecordsDurableAndReadable` |  |
| [195](../../../../../../tests/unit/recovery/log_manager_test.cpp#L195) | `LogManagerTest` | `FlushedLsnNeverGoesBackwards` |  |
| [208](../../../../../../tests/unit/recovery/log_manager_test.cpp#L208) | `LogManagerTest` | `FlushIsIdempotentAndCheapWhenAlreadyDurable` |  |
| [218](../../../../../../tests/unit/recovery/log_manager_test.cpp#L218) | `LogManagerTest` | `SurvivesReopenAndAppendsAfterExistingRecords` |  |
| [241](../../../../../../tests/unit/recovery/log_manager_test.cpp#L241) | `LogManagerTest` | `RejectsAForeignWalFile` |  |
| [258](../../../../../../tests/unit/recovery/log_manager_test.cpp#L258) | `LogManagerTest` | `StopsCleanlyAtATornTail` | A crash leaves a partially written record. Reading must stop cleanly at it rather than replaying garbage or failing outright: everything before the tear is intact, and the torn record was never acknowledged. |
| [288](../../../../../../tests/unit/recovery/log_manager_test.cpp#L288) | `LogManagerTest` | `RecordsAppendedAfterATornTailAreReadable` | What is appended AFTER a torn tail has to be readable too. Reading stops at the damage, so appending past it writes records nothing will ever see again. |
| [326](../../../../../../tests/unit/recovery/log_manager_test.cpp#L326) | `LogManagerTest` | `RefusesToCutMoreThanACrashCanTear` | A crash can only tear the one buffer being written. More unreadable log than that is damage of another kind, and cutting it off would destroy the evidence along with whatever could still be salvaged. |
| [350](../../../../../../tests/unit/recovery/log_manager_test.cpp#L350) | `LogManagerTest` | `NothingIsDurableAfterAFailedFlush` | A failed write leaves a hole. A later flush that succeeds beyond the hole would report a commit durable when recovery, which stops at the hole, cannot see it. |
| [388](../../../../../../tests/unit/recovery/log_manager_test.cpp#L388) | `LogManagerTest` | `PrevLsnFormsAPerTransactionChain` |  |
| [421](../../../../../../tests/unit/recovery/log_manager_test.cpp#L421) | `LogManagerTest` | `ConcurrentAppendsProduceUniqueOrderedLsns` |  |
| [459](../../../../../../tests/unit/recovery/log_manager_test.cpp#L459) | `LogManagerTest` | `GroupCommitBatchesManyRecordsPerSync` | The reason group commit exists: many records per physical sync. |
| [498](../../../../../../tests/unit/recovery/log_manager_test.cpp#L498) | `LogManagerTest` | `BufferPoolNeverWritesAPageAheadOfTheLog` |  |
