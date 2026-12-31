# `tests/unit/api/constraints_test.cpp`

**What it checks.** Constraints and views through SQL. [Source](../../../../../../tests/unit/api/constraints_test.cpp)

**How.** `CHECK`, foreign keys with all actions, chains and circles, composite keys, and views, each also with `ALTER TABLE` and rollback. One test opens a file written by version 1.0 (`tests/data/format-version-2.db`), the only check of the file format over time.

**What it does not catch.** A view or `CHECK` with a subquery inside an aggregate (R-35).

**Fixtures and helpers.** `CheckTest`, `ForeignKeyTest`, `ViewTest`.

24 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [21](../../../../../../tests/unit/api/constraints_test.cpp#L21) | `CheckTest` | `HoldsForInsertAndUpdate` |  |
| [43](../../../../../../tests/unit/api/constraints_test.cpp#L43) | `CheckTest` | `RefusesWhatItCannotJudge` |  |
| [57](../../../../../../tests/unit/api/constraints_test.cpp#L57) | `CheckTest` | `FollowsAlterTable` |  |
| [88](../../../../../../tests/unit/api/constraints_test.cpp#L88) | `CheckTest` | `ComesAndGoesWithItsTransaction` |  |
| [104](../../../../../../tests/unit/api/constraints_test.cpp#L104) | `CheckTest` | `KeysCanBeNamed` |  |
| [116](../../../../../../tests/unit/api/constraints_test.cpp#L116) | `ForeignKeyTest` | `RefusesRowsThatReferToNothing` |  |
| [137](../../../../../../tests/unit/api/constraints_test.cpp#L137) | `ForeignKeyTest` | `JudgesTheWholeStatement` |  |
| [152](../../../../../../tests/unit/api/constraints_test.cpp#L152) | `ForeignKeyTest` | `CarriesChangesOver` |  |
| [175](../../../../../../tests/unit/api/constraints_test.cpp#L175) | `ForeignKeyTest` | `RestrictIsJudgedBeforeAnythingCascades` | One row held by two keys: what CASCADE would remove still stands in the way. |
| [188](../../../../../../tests/unit/api/constraints_test.cpp#L188) | `ForeignKeyTest` | `CascadesObeyTheOtherConstraints` |  |
| [202](../../../../../../tests/unit/api/constraints_test.cpp#L202) | `ForeignKeyTest` | `LongChainsAndCircles` |  |
| [215](../../../../../../tests/unit/api/constraints_test.cpp#L215) | `ForeignKeyTest` | `CompositeKeysInAnyOrder` |  |
| [229](../../../../../../tests/unit/api/constraints_test.cpp#L229) | `ForeignKeyTest` | `RefusesKeysThatCannotWork` |  |
| [244](../../../../../../tests/unit/api/constraints_test.cpp#L244) | `ForeignKeyTest` | `ProtectsAndFollowsWhatItRefersTo` |  |
| [280](../../../../../../tests/unit/api/constraints_test.cpp#L280) | `ForeignKeyTest` | `ATableThatRefersToItselfCanBeAltered` |  |
| [293](../../../../../../tests/unit/api/constraints_test.cpp#L293) | `ForeignKeyTest` | `UndoneWithItsTransaction` |  |
| [310](../../../../../../tests/unit/api/constraints_test.cpp#L310) | `ForeignKeyTest` | `HoldsBetweenSessions` | Two sessions, one taking away the row the other is about to refer to. |
| [327](../../../../../../tests/unit/api/constraints_test.cpp#L327) | `ForeignKeyTest` | `NumbersOfDifferentTypesRefer` |  |
| [350](../../../../../../tests/unit/api/constraints_test.cpp#L350) | `ForeignKeyTest` | `OpensFilesFromVersion1` | The file is one that version 1.0 wrote, before there were constraints or views. |
| [373](../../../../../../tests/unit/api/constraints_test.cpp#L373) | `ViewTest` | `NestOnlySoFar` |  |
| [387](../../../../../../tests/unit/api/constraints_test.cpp#L387) | `ViewTest` | `StandsForItsQuery` |  |
| [409](../../../../../../tests/unit/api/constraints_test.cpp#L409) | `ViewTest` | `RefusesWhatItCannotBe` |  |
| [435](../../../../../../tests/unit/api/constraints_test.cpp#L435) | `ViewTest` | `NothingIsTakenFromUnderIt` |  |
| [459](../../../../../../tests/unit/api/constraints_test.cpp#L459) | `ViewTest` | `ComesAndGoesWithItsTransaction` |  |
