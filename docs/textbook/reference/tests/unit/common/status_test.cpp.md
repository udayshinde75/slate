# `tests/unit/common/status_test.cpp`

**What it checks.** `Status`, `Result`, macros. [Source](../../../../../../tests/unit/common/status_test.cpp)

**How.** Includes a test that a failed `SLATE_CHECK` really ends the program (*death test*).

17 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [13](../../../../../../tests/unit/common/status_test.cpp#L13) | `Status` | `DefaultIsOkAndAllocatesNothing` |  |
| [23](../../../../../../tests/unit/common/status_test.cpp#L23) | `Status` | `CarriesCodeAndMessage` |  |
| [32](../../../../../../tests/unit/common/status_test.cpp#L32) | `Status` | `FatalClassification` |  |
| [41](../../../../../../tests/unit/common/status_test.cpp#L41) | `Status` | `CopyIsDeepAndIndependent` |  |
| [51](../../../../../../tests/unit/common/status_test.cpp#L51) | `Status` | `MoveLeavesSourceUsable` |  |
| [58](../../../../../../tests/unit/common/status_test.cpp#L58) | `Status` | `SelfAssignmentIsSafe` |  |
| [66](../../../../../../tests/unit/common/status_test.cpp#L66) | `Status` | `WithContextPrependsAndKeepsCode` |  |
| [75](../../../../../../tests/unit/common/status_test.cpp#L75) | `Result` | `HoldsValue` |  |
| [83](../../../../../../tests/unit/common/status_test.cpp#L83) | `Result` | `HoldsError` |  |
| [90](../../../../../../tests/unit/common/status_test.cpp#L90) | `Result` | `ConstructedFromOkStatusBecomesInternalError` |  |
| [98](../../../../../../tests/unit/common/status_test.cpp#L98) | `Result` | `SupportsMoveOnlyTypes` |  |
| [105](../../../../../../tests/unit/common/status_test.cpp#L105) | `Result` | `ArrowOperator` |  |
| [121](../../../../../../tests/unit/common/status_test.cpp#L121) | `Macros` | `ReturnIfErrorShortCircuits` |  |
| [137](../../../../../../tests/unit/common/status_test.cpp#L137) | `Macros` | `AssignOrReturnBindsAndPropagates` |  |
| [147](../../../../../../tests/unit/common/status_test.cpp#L147) | `Macros` | `AssignOrReturnNestsWithoutNameCollision` |  |
| [160](../../../../../../tests/unit/common/status_test.cpp#L160) | `Macros` | `CheckAbortsOnFailure` |  |
| [164](../../../../../../tests/unit/common/status_test.cpp#L164) | `StatusCodeNames` | `EveryCodeHasAName` |  |
