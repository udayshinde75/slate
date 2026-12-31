# `tests/recovery/index_crash_test.cpp`

**What it checks.** Table and index agree after a crash. [Source](../../../../../tests/recovery/index_crash_test.cpp)

**How.** Written before the index was logged, as a failing test. The comment at the first test still says it is disabled; it is not.

**Fixtures and helpers.** `IndexCrashTest`.

5 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [84](../../../../../tests/recovery/index_crash_test.cpp#L84) | `IndexCrashTest` | `HeapAndIndexAgreeAfterASigkill` | DISABLED_ so the suite stays green while this documents a known gap. Remove the prefix once the B+ tree logs; it should then pass without other changes. |
| [207](../../../../../tests/recovery/index_crash_test.cpp#L207) | `IndexCrashTest` | `RootSplitSurvivesACrash` | The case that motivates persisting the root at all. 200 rows fit in a single leaf, so the earlier test never splits the root and would pass even if the root pointer were never written down. This one inserts enough to split it repeatedly, then crashes. |
| [295](../../../../../tests/recovery/index_crash_test.cpp#L295) | `IndexCrashTest` | `CreatedTableSurvivesACrash` | DDL must survive a crash too. The catalog lives in ordinary tables, so recovering it is the same problem as recovering user data -- but only if its writes are logged. |
| [348](../../../../../tests/recovery/index_crash_test.cpp#L348) | `IndexCrashTest` | `IndexesCreatedThroughSqlSurviveACrash` | CREATE INDEX itself, crashing before anything is checkpointed. The tests above create their index and then CLOSE the database, which writes the root page out and hides whether creating it was ever logged. |
| [406](../../../../../tests/recovery/index_crash_test.cpp#L406) | `IndexCrashTest` | `APageFreedAndReusedBeforeACrash` | The index gives a page up and gets it back, all in one session. Taking it back wipes it on disk at once, while the log still holds changes from its first life. |
