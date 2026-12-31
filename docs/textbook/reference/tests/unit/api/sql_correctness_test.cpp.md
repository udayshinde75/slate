# `tests/unit/api/sql_correctness_test.cpp`

**What it checks.** SQL answers, from exact numbers to concurrent readers. [Source](../../../../../../tests/unit/api/sql_correctness_test.cpp)

**How.** Compares answers as text, using `SqlTest` from `sql_fixture.h`. `AnIndexNeverChangesAnAnswer` asks each question with and without an index.

**What it does not catch.** Two aggregates in one query that differ only in a subquery or a number's type (R-35); `CASE` with a date and a text (R-14).

**Fixtures and helpers.** `SqlCorrectnessTest`.

49 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [28](../../../../../../tests/unit/api/sql_correctness_test.cpp#L28) | `SqlCorrectnessTest` | `IntegersAreStoredExactlyOrRefused` |  |
| [41](../../../../../../tests/unit/api/sql_correctness_test.cpp#L41) | `SqlCorrectnessTest` | `ArithmeticIsExactAndOverflowIsAnError` |  |
| [52](../../../../../../tests/unit/api/sql_correctness_test.cpp#L52) | `SqlCorrectnessTest` | `LargeIntegersCompareAndSumExactly` |  |
| [62](../../../../../../tests/unit/api/sql_correctness_test.cpp#L62) | `SqlCorrectnessTest` | `NumbersTooLargeToReadAreErrors` |  |
| [72](../../../../../../tests/unit/api/sql_correctness_test.cpp#L72) | `SqlCorrectnessTest` | `DecimalsAreStoredExactlyOrRefused` |  |
| [100](../../../../../../tests/unit/api/sql_correctness_test.cpp#L100) | `SqlCorrectnessTest` | `DecimalArithmeticIsExact` |  |
| [118](../../../../../../tests/unit/api/sql_correctness_test.cpp#L118) | `SqlCorrectnessTest` | `DecimalFunctionsAndCasts` |  |
| [139](../../../../../../tests/unit/api/sql_correctness_test.cpp#L139) | `SqlCorrectnessTest` | `DecimalAggregates` |  |
| [151](../../../../../../tests/unit/api/sql_correctness_test.cpp#L151) | `SqlCorrectnessTest` | `DecimalIndexesAgreeWithScans` | The same answers with an index as without, whatever type the other side has. |
| [194](../../../../../../tests/unit/api/sql_correctness_test.cpp#L194) | `SqlCorrectnessTest` | `SmallFractionsStayDistinct` |  |
| [202](../../../../../../tests/unit/api/sql_correctness_test.cpp#L202) | `SqlCorrectnessTest` | `JoinsMatchAcrossNumericTypes` |  |
| [210](../../../../../../tests/unit/api/sql_correctness_test.cpp#L210) | `SqlCorrectnessTest` | `GroupsDoNotRunTogether` |  |
| [219](../../../../../../tests/unit/api/sql_correctness_test.cpp#L219) | `SqlCorrectnessTest` | `AnIndexNeverChangesAnAnswer` |  |
| [259](../../../../../../tests/unit/api/sql_correctness_test.cpp#L259) | `SqlCorrectnessTest` | `DatesAreWrittenReadAndCompared` |  |
| [277](../../../../../../tests/unit/api/sql_correctness_test.cpp#L277) | `SqlCorrectnessTest` | `BooleansCompare` |  |
| [284](../../../../../../tests/unit/api/sql_correctness_test.cpp#L284) | `SqlCorrectnessTest` | `StringOperatorsNeedStrings` |  |
| [292](../../../../../../tests/unit/api/sql_correctness_test.cpp#L292) | `SqlCorrectnessTest` | `ExplainDoesNotRunTheStatement` |  |
| [302](../../../../../../tests/unit/api/sql_correctness_test.cpp#L302) | `SqlCorrectnessTest` | `OrderByPositionAndAlias` |  |
| [317](../../../../../../tests/unit/api/sql_correctness_test.cpp#L317) | `SqlCorrectnessTest` | `UpdatesMayPassThroughEachOther` |  |
| [329](../../../../../../tests/unit/api/sql_correctness_test.cpp#L329) | `SqlCorrectnessTest` | `SystemTablesAreReadOnly` |  |
| [340](../../../../../../tests/unit/api/sql_correctness_test.cpp#L340) | `SqlCorrectnessTest` | `KeysAreEnforced` |  |
| [363](../../../../../../tests/unit/api/sql_correctness_test.cpp#L363) | `SqlCorrectnessTest` | `DefaultsAreApplied` |  |
| [381](../../../../../../tests/unit/api/sql_correctness_test.cpp#L381) | `SqlCorrectnessTest` | `DroppingAndRecreating` |  |
| [402](../../../../../../tests/unit/api/sql_correctness_test.cpp#L402) | `SqlCorrectnessTest` | `ConnectionsDoNotSeeEachOthersUnfinishedWork` |  |
| [445](../../../../../../tests/unit/api/sql_correctness_test.cpp#L445) | `SqlCorrectnessTest` | `ADeadlockRollsBackOneSideCompletely` |  |
| [469](../../../../../../tests/unit/api/sql_correctness_test.cpp#L469) | `SqlCorrectnessTest` | `StringFunctionsCountCharactersNotBytes` |  |
| [484](../../../../../../tests/unit/api/sql_correctness_test.cpp#L484) | `SqlCorrectnessTest` | `NumberFunctions` |  |
| [492](../../../../../../tests/unit/api/sql_correctness_test.cpp#L492) | `SqlCorrectnessTest` | `FunctionsPassNullThroughExceptTheOnesAboutNull` |  |
| [501](../../../../../../tests/unit/api/sql_correctness_test.cpp#L501) | `SqlCorrectnessTest` | `CastConvertsOrSaysWhyNot` |  |
| [514](../../../../../../tests/unit/api/sql_correctness_test.cpp#L514) | `SqlCorrectnessTest` | `FunctionsWorkEverywhereAnExpressionDoes` |  |
| [531](../../../../../../tests/unit/api/sql_correctness_test.cpp#L531) | `SqlCorrectnessTest` | `OtherNamesForTypes` |  |
| [542](../../../../../../tests/unit/api/sql_correctness_test.cpp#L542) | `SqlCorrectnessTest` | `AJoinAppliesItsWholeCondition` | A hash join finds pairs by their equal keys. It used to stop there, and the rest of the ON condition was never looked at. |
| [557](../../../../../../tests/unit/api/sql_correctness_test.cpp#L557) | `SqlCorrectnessTest` | `AGroupedSubqueryInsideAGroupedQuery` | The inner query's groups used to mix with the outer's. |
| [573](../../../../../../tests/unit/api/sql_correctness_test.cpp#L573) | `SqlCorrectnessTest` | `SubqueriesReadTheRowAroundThem` |  |
| [599](../../../../../../tests/unit/api/sql_correctness_test.cpp#L599) | `SqlCorrectnessTest` | `QueriesAsTables` |  |
| [616](../../../../../../tests/unit/api/sql_correctness_test.cpp#L616) | `SqlCorrectnessTest` | `SetOperations` |  |
| [635](../../../../../../tests/unit/api/sql_correctness_test.cpp#L635) | `SqlCorrectnessTest` | `UpdateAndDeleteFindRowsThroughAnIndex` |  |
| [649](../../../../../../tests/unit/api/sql_correctness_test.cpp#L649) | `SqlCorrectnessTest` | `DeepNestingIsAnErrorOnAnyThread` |  |
| [681](../../../../../../tests/unit/api/sql_correctness_test.cpp#L681) | `SqlCorrectnessTest` | `AlterTableAddsAndDropsColumns` |  |
| [713](../../../../../../tests/unit/api/sql_correctness_test.cpp#L713) | `SqlCorrectnessTest` | `AlterTableRenames` |  |
| [733](../../../../../../tests/unit/api/sql_correctness_test.cpp#L733) | `SqlCorrectnessTest` | `AlterTableRollsBack` |  |
| [755](../../../../../../tests/unit/api/sql_correctness_test.cpp#L755) | `SqlCorrectnessTest` | `RenamesAloneRollBack` | A rename moves no storage, and undoing one used to be forgotten for that reason. |
| [773](../../../../../../tests/unit/api/sql_correctness_test.cpp#L773) | `SqlCorrectnessTest` | `ClosingRollsBackOpenTransactions` | Closing used to keep whatever an open transaction had done so far. |
| [794](../../../../../../tests/unit/api/sql_correctness_test.cpp#L794) | `SqlCorrectnessTest` | `ClosingDoesNotWaitOnItself` | One connection holds a lock, another waits for it, and the database closes. |
| [819](../../../../../../tests/unit/api/sql_correctness_test.cpp#L819) | `SqlCorrectnessTest` | `TheLogDoesNotGrowForever` |  |
| [864](../../../../../../tests/unit/api/sql_correctness_test.cpp#L864) | `SqlCorrectnessTest` | `ReadingDoesNotWriteToTheLog` |  |
| [885](../../../../../../tests/unit/api/sql_correctness_test.cpp#L885) | `SqlCorrectnessTest` | `ConcurrentReadersSeeOnlyWholeTransactions` | Money moves between accounts while others add it all up. A sum that is ever off means a reader was let in beside a writer. |
| [926](../../../../../../tests/unit/api/sql_correctness_test.cpp#L926) | `SqlCorrectnessTest` | `ConcurrentReadersWhileTheCatalogChanges` | Looking a table up takes no lock of its own, so this rests on what a statement locks first. If that ever let a reader in beside DDL, TSan would say so here, and most likely the answers would too. |
| [997](../../../../../../tests/unit/api/sql_correctness_test.cpp#L997) | `ConcurrentSql` | `NoChangeIsLostWhenTheCacheIsTooSmall` | A table that is changed all the time, next to one that keeps pushing it out of a small cache, which is what it takes for two threads to miss the same page while a third page is written out. |
