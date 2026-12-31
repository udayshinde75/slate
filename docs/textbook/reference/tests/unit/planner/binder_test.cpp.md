# `tests/unit/planner/binder_test.cpp`

**What it checks.** Binder. [Source](../../../../../../tests/unit/planner/binder_test.cpp)

**How.** Compares the printed plan; every statement the parser accepts must be bound or refused.

**What it does not catch.** Nested scalar subqueries, as to time (R-16).

**Fixtures and helpers.** `BinderTest`.

35 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [88](../../../../../../tests/unit/planner/binder_test.cpp#L88) | `BinderTest` | `ColumnsResolveToPositions` |  |
| [97](../../../../../../tests/unit/planner/binder_test.cpp#L97) | `BinderTest` | `StarExpandsInSchemaOrder` |  |
| [102](../../../../../../tests/unit/planner/binder_test.cpp#L102) | `BinderTest` | `AliasesResolve` |  |
| [110](../../../../../../tests/unit/planner/binder_test.cpp#L110) | `BinderTest` | `OutputNamesComeFromAliasesThenColumns` |  |
| [125](../../../../../../tests/unit/planner/binder_test.cpp#L125) | `BinderTest` | `RejectsUnknownTable` |  |
| [133](../../../../../../tests/unit/planner/binder_test.cpp#L133) | `BinderTest` | `RejectsUnknownColumn` |  |
| [142](../../../../../../tests/unit/planner/binder_test.cpp#L142) | `BinderTest` | `DistinguishesUnknownTableFromUnknownColumnInQualifiedRefs` | "no such column" and "no table by that name in this query" are different problems and a user needs to be told which one they have. |
| [157](../../../../../../tests/unit/planner/binder_test.cpp#L157) | `BinderTest` | `RejectsDuplicateTableNameWithoutAnAlias` | Joins bind now. The duplicate-name check that was previously unreachable is live: two tables under the same visible name make every unqualified reference ambiguous and every qualified one arbitrary. |
| [170](../../../../../../tests/unit/planner/binder_test.cpp#L170) | `BinderTest` | `JoinColumnsResolveToFlatOffsets` | Columns resolve to FLAT offsets across a join: the second table's columns start where the first table's end, so the executor never asks which table a column came from. |
| [178](../../../../../../tests/unit/planner/binder_test.cpp#L178) | `BinderTest` | `WhereMustBeBoolean` |  |
| [185](../../../../../../tests/unit/planner/binder_test.cpp#L185) | `BinderTest` | `RejectsComparingStringsWithNumbers` |  |
| [196](../../../../../../tests/unit/planner/binder_test.cpp#L196) | `BinderTest` | `NumericTypesPromote` |  |
| [202](../../../../../../tests/unit/planner/binder_test.cpp#L202) | `BinderTest` | `RejectsArithmeticOnStrings` |  |
| [208](../../../../../../tests/unit/planner/binder_test.cpp#L208) | `BinderTest` | `LogicalOperatorsRequireBooleans` |  |
| [215](../../../../../../tests/unit/planner/binder_test.cpp#L215) | `BinderTest` | `NullAndParametersAreCompatibleWithAnything` |  |
| [223](../../../../../../tests/unit/planner/binder_test.cpp#L223) | `BinderTest` | `IsNullAcceptsAnyType` |  |
| [229](../../../../../../tests/unit/planner/binder_test.cpp#L229) | `BinderTest` | `BetweenAndInCheckTypes` |  |
| [236](../../../../../../tests/unit/planner/binder_test.cpp#L236) | `BinderTest` | `CaseBranchesMustAgreeOnType` |  |
| [244](../../../../../../tests/unit/planner/binder_test.cpp#L244) | `BinderTest` | `PlanPipelineFollowsSqlEvaluationOrder` |  |
| [264](../../../../../../tests/unit/planner/binder_test.cpp#L264) | `BinderTest` | `LimitMustBeAConstantNonNegativeInteger` |  |
| [272](../../../../../../tests/unit/planner/binder_test.cpp#L272) | `BinderTest` | `SelectWithoutFrom` |  |
| [280](../../../../../../tests/unit/planner/binder_test.cpp#L280) | `BinderTest` | `InsertReordersValuesIntoSchemaOrder` |  |
| [289](../../../../../../tests/unit/planner/binder_test.cpp#L289) | `BinderTest` | `InsertFillsOmittedColumnsWithNull` |  |
| [293](../../../../../../tests/unit/planner/binder_test.cpp#L293) | `BinderTest` | `InsertRejectsNullForNotNullColumn` |  |
| [300](../../../../../../tests/unit/planner/binder_test.cpp#L300) | `BinderTest` | `InsertChecksArityAndTypes` |  |
| [312](../../../../../../tests/unit/planner/binder_test.cpp#L312) | `BinderTest` | `MultiRowInsert` |  |
| [319](../../../../../../tests/unit/planner/binder_test.cpp#L319) | `BinderTest` | `UpdateResolvesColumnsAndKeepsTheFilter` |  |
| [326](../../../../../../tests/unit/planner/binder_test.cpp#L326) | `BinderTest` | `UpdateRejectsBadAssignments` |  |
| [334](../../../../../../tests/unit/planner/binder_test.cpp#L334) | `BinderTest` | `Delete` |  |
| [343](../../../../../../tests/unit/planner/binder_test.cpp#L343) | `BinderTest` | `CreateTable` |  |
| [351](../../../../../../tests/unit/planner/binder_test.cpp#L351) | `BinderTest` | `TableLevelPrimaryKeyImpliesNotNull` |  |
| [357](../../../../../../tests/unit/planner/binder_test.cpp#L357) | `BinderTest` | `DropAndCreateIndex` |  |
| [366](../../../../../../tests/unit/planner/binder_test.cpp#L366) | `BinderTest` | `Transactions` |  |
| [372](../../../../../../tests/unit/planner/binder_test.cpp#L372) | `BinderTest` | `ExplainBindsItsInnerStatement` |  |
| [381](../../../../../../tests/unit/planner/binder_test.cpp#L381) | `BinderTest` | `NeverCrashesOnAnythingThatParses` | Every statement the parser accepts must either bind or produce a clean bind error -- never a crash. The binder is the first layer that dereferences catalog pointers, so this is where a missing null check would show. |
