# `tests/unit/recovery/recovery_e2e_test.cpp`

**What it checks.** The three phases on a real heap. [Source](../../../../../../tests/unit/recovery/recovery_e2e_test.cpp)

**How.** Rows that never reached the disk come back; recovery twice gives the same.

**Fixtures and helpers.** `RecoveryE2ETest`.

3 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [126](../../../../../../tests/unit/recovery/recovery_e2e_test.cpp#L126) | `RecoveryE2ETest` | `RedoRecoversRowsThatNeverReachedDisk` | The whole point of phases 6 and 7: rows that never reached disk come back. |
| [174](../../../../../../tests/unit/recovery/recovery_e2e_test.cpp#L174) | `RecoveryE2ETest` | `RecoveryIsRepeatable` | Recovery interrupted and restarted must converge on the same state. |
| [205](../../../../../../tests/unit/recovery/recovery_e2e_test.cpp#L205) | `RecoveryE2ETest` | `CleanShutdownNeedsNoRedo` | A clean shutdown leaves nothing for redo to do. |
