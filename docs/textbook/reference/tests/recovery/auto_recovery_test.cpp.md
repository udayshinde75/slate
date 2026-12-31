# `tests/recovery/auto_recovery_test.cpp`

**What it checks.** A real process, killed, then opened. [Source](../../../../../tests/recovery/auto_recovery_test.cpp)

**How.** Nobody calls recovery; opening must notice by itself.

**Fixtures and helpers.** `AutoRecoveryTest`.

4 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [71](../../../../../tests/recovery/auto_recovery_test.cpp#L71) | `AutoRecoveryTest` | `CommittedRowsSurviveASigkill` | A real process, killed with SIGKILL, mid-insert. No destructors, no flush. |
| [131](../../../../../tests/recovery/auto_recovery_test.cpp#L131) | `AutoRecoveryTest` | `UncommittedRowsDoNotSurviveASigkill` | The other half of atomicity: work with no COMMIT record must NOT survive. |
| [175](../../../../../tests/recovery/auto_recovery_test.cpp#L175) | `AutoRecoveryTest` | `SurvivesACrashDuringRecovery` | Recovery interrupted by a second crash must still converge. |
| [221](../../../../../tests/recovery/auto_recovery_test.cpp#L221) | `AutoRecoveryTest` | `CleanShutdownSkipsRecovery` | A clean shutdown must skip recovery entirely. |
