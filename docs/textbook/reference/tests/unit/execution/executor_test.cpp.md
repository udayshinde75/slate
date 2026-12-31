# `tests/unit/execution/executor_test.cpp`

**What it checks.** Binder, planner and executor together, below the API. [Source](../../../../../../tests/unit/execution/executor_test.cpp)

**How.** Its fixture builds parser, binder and executor by hand. For ranges it uses `BindForcingIndexes`, since the planner itself would never choose an index for them (R-21): the tests thus prove a path that users never take.

**What it does not catch.** That a normal query uses an index for a range.

**Fixtures and helpers.** `ExecutorTest`, `RangeScanTest`.

134 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [122](../../../../../../tests/unit/execution/executor_test.cpp#L122) | `ExecutorTest` | `SelectReturnsRows` | The payoff: a SQL string produces rows. |
| [128](../../../../../../tests/unit/execution/executor_test.cpp#L128) | `ExecutorTest` | `SelectWithoutFromEvaluatesConstants` |  |
| [134](../../../../../../tests/unit/execution/executor_test.cpp#L134) | `ExecutorTest` | `ProjectionEvaluatesExpressions` |  |
| [139](../../../../../../tests/unit/execution/executor_test.cpp#L139) | `ExecutorTest` | `WhereFiltersOnComparisons` |  |
| [150](../../../../../../tests/unit/execution/executor_test.cpp#L150) | `ExecutorTest` | `NullComparisonsAreUnknownAndUnknownDoesNotPass` | Three-valued logic. This is where most engines quietly get SQL wrong. |
| [161](../../../../../../tests/unit/execution/executor_test.cpp#L161) | `ExecutorTest` | `UnknownIsNotFalseUnderNegation` |  |
| [174](../../../../../../tests/unit/execution/executor_test.cpp#L174) | `ExecutorTest` | `AndOrShortCircuitCorrectlyWithUnknown` |  |
| [183](../../../../../../tests/unit/execution/executor_test.cpp#L183) | `ExecutorTest` | `InListWithNullIsUnknownNotFalse` |  |
| [191](../../../../../../tests/unit/execution/executor_test.cpp#L191) | `ExecutorTest` | `BetweenIsInclusive` |  |
| [196](../../../../../../tests/unit/execution/executor_test.cpp#L196) | `ExecutorTest` | `CaseTakesTheFirstTrueBranchOnly` |  |
| [206](../../../../../../tests/unit/execution/executor_test.cpp#L206) | `ExecutorTest` | `OrderBy` |  |
| [214](../../../../../../tests/unit/execution/executor_test.cpp#L214) | `ExecutorTest` | `OrderByPutsNullsFirstAscendingAndLastDescending` |  |
| [220](../../../../../../tests/unit/execution/executor_test.cpp#L220) | `ExecutorTest` | `LimitAndOffset` |  |
| [227](../../../../../../tests/unit/execution/executor_test.cpp#L227) | `ExecutorTest` | `Distinct` |  |
| [235](../../../../../../tests/unit/execution/executor_test.cpp#L235) | `ExecutorTest` | `InsertReportsRowsAffected` |  |
| [243](../../../../../../tests/unit/execution/executor_test.cpp#L243) | `ExecutorTest` | `UpdateModifiesMatchingRowsOnly` |  |
| [255](../../../../../../tests/unit/execution/executor_test.cpp#L255) | `ExecutorTest` | `UpdateDoesNotReprocessRowsItMoved` | The Halloween Problem: a row moved by its own UPDATE must not be updated again by the same scan. Collecting RIDs before mutating is what prevents it. |
| [264](../../../../../../tests/unit/execution/executor_test.cpp#L264) | `ExecutorTest` | `UpdateWithNoWhereTouchesEveryRow` |  |
| [271](../../../../../../tests/unit/execution/executor_test.cpp#L271) | `ExecutorTest` | `Delete` |  |
| [282](../../../../../../tests/unit/execution/executor_test.cpp#L282) | `ExecutorTest` | `ParametersAreSubstituted` |  |
| [290](../../../../../../tests/unit/execution/executor_test.cpp#L290) | `ExecutorTest` | `DivisionByZeroIsAnError` |  |
| [297](../../../../../../tests/unit/execution/executor_test.cpp#L297) | `ExecutorTest` | `CreateAndDropTable` |  |
| [307](../../../../../../tests/unit/execution/executor_test.cpp#L307) | `ExecutorTest` | `LimitDoesNotConsumeTheWholeInput` | A limit stops asking, so the scan below it stops working. This is the property that makes the iterator model worth its virtual calls. |
| [320](../../../../../../tests/unit/execution/executor_test.cpp#L320) | `ExecutorTest` | `CountStarCountsRowsAndCountColumnSkipsNulls` | Aggregates. The rule that catches everyone: every aggregate except COUNT(*) SKIPS NULLs -- which is why COUNT(*) and COUNT(column) differ. |
| [325](../../../../../../tests/unit/execution/executor_test.cpp#L325) | `ExecutorTest` | `SumAvgMinMaxIgnoreNulls` |  |
| [333](../../../../../../tests/unit/execution/executor_test.cpp#L333) | `ExecutorTest` | `AggregatesOverNoRowsAreNullExceptCount` |  |
| [342](../../../../../../tests/unit/execution/executor_test.cpp#L342) | `ExecutorTest` | `GroupByProducesOneRowPerGroup` |  |
| [348](../../../../../../tests/unit/execution/executor_test.cpp#L348) | `ExecutorTest` | `GroupByWithNoRowsProducesNoGroups` |  |
| [354](../../../../../../tests/unit/execution/executor_test.cpp#L354) | `ExecutorTest` | `HavingFiltersGroupsAfterAggregation` |  |
| [363](../../../../../../tests/unit/execution/executor_test.cpp#L363) | `ExecutorTest` | `CountDistinct` |  |
| [368](../../../../../../tests/unit/execution/executor_test.cpp#L368) | `ExecutorTest` | `AggregatesComposeWithExpressions` |  |
| [375](../../../../../../tests/unit/execution/executor_test.cpp#L375) | `ExecutorTest` | `GroupingKeysAppearInTheOutput` |  |
| [385](../../../../../../tests/unit/execution/executor_test.cpp#L385) | `ExecutorTest` | `RejectsBareColumnsInAGroupedQuery` | The grouped-query rule. A bare column that is not a grouping key has many values per output row, so any choice among them is arbitrary -- which is exactly the behaviour that made MySQL's historical default notorious. |
| [393](../../../../../../tests/unit/execution/executor_test.cpp#L393) | `ExecutorTest` | `RejectsAggregatesWhereTheyDoNotBelong` |  |
| [406](../../../../../../tests/unit/execution/executor_test.cpp#L406) | `ExecutorTest` | `InnerJoinKeepsOnlyMatchingPairs` | Joins. The output row is the left row's columns followed by the right's, which is why the binder resolves columns to flat offsets. |
| [412](../../../../../../tests/unit/execution/executor_test.cpp#L412) | `ExecutorTest` | `LeftJoinKeepsUnmatchedLeftRowsPaddedWithNulls` |  |
| [418](../../../../../../tests/unit/execution/executor_test.cpp#L418) | `ExecutorTest` | `RightJoinKeepsUnmatchedRightRows` |  |
| [425](../../../../../../tests/unit/execution/executor_test.cpp#L425) | `ExecutorTest` | `FullJoinKeepsUnmatchedRowsFromBothSides` |  |
| [431](../../../../../../tests/unit/execution/executor_test.cpp#L431) | `ExecutorTest` | `CrossJoinIsTheCartesianProduct` |  |
| [440](../../../../../../tests/unit/execution/executor_test.cpp#L440) | `ExecutorTest` | `NullsDoNotJoin` | An UNKNOWN join condition does not match, exactly as in WHERE. eve's NULL age must not join to anything. |
| [447](../../../../../../tests/unit/execution/executor_test.cpp#L447) | `ExecutorTest` | `JoinsComposeWithWhereAndAggregates` |  |
| [457](../../../../../../tests/unit/execution/executor_test.cpp#L457) | `ExecutorTest` | `JoinsSupportNonEquiConditions` |  |
| [466](../../../../../../tests/unit/execution/executor_test.cpp#L466) | `ExecutorTest` | `AliasesDisambiguateAndSelfJoinsWork` |  |
| [472](../../../../../../tests/unit/execution/executor_test.cpp#L472) | `ExecutorTest` | `RejectsAmbiguousAndMissingColumnsInJoins` |  |
| [488](../../../../../../tests/unit/execution/executor_test.cpp#L488) | `ExecutorTest` | `ThreeWayJoin` |  |
| [502](../../../../../../tests/unit/execution/executor_test.cpp#L502) | `ExecutorTest` | `MultiRowInsertWithTwoVarcharColumns` | Regression: a multi-row INSERT with two VARCHAR columns. Found by typing a realistic statement into slate-cli while 446 tests passed and ASan was clean. |
| [508](../../../../../../tests/unit/execution/executor_test.cpp#L508) | `ExecutorTest` | `MultiRowInsertWithThreeVarcharColumns` |  |
| [515](../../../../../../tests/unit/execution/executor_test.cpp#L515) | `ExecutorTest` | `MultiRowInsertMixingFixedAndVarcharColumns` | Fixed columns interleaved with variable ones, which is the layout the CLI hit. |
| [527](../../../../../../tests/unit/execution/executor_test.cpp#L527) | `ExecutorTest` | `CreateIndexBackfillsExistingRows` | Indexes. An index that is not maintained is WORSE than no index: the planner will choose it and return the wrong answer silently. |
| [534](../../../../../../tests/unit/execution/executor_test.cpp#L534) | `ExecutorTest` | `ThePlannerChoosesAnIndexWhenOneApplies` |  |
| [548](../../../../../../tests/unit/execution/executor_test.cpp#L548) | `ExecutorTest` | `IndexScanKeepsTheFilterAbove` | The Filter stays above the index scan. An index narrows what is examined; it does not prove the predicate. |
| [557](../../../../../../tests/unit/execution/executor_test.cpp#L557) | `ExecutorTest` | `IndexIsMaintainedOnInsert` |  |
| [564](../../../../../../tests/unit/execution/executor_test.cpp#L564) | `ExecutorTest` | `IndexIsMaintainedOnUpdate` |  |
| [572](../../../../../../tests/unit/execution/executor_test.cpp#L572) | `ExecutorTest` | `IndexIsMaintainedOnDelete` |  |
| [580](../../../../../../tests/unit/execution/executor_test.cpp#L580) | `ExecutorTest` | `IndexedAndUnindexedQueriesAgree` | The whole point: the index and a scan must agree on every query. |
| [601](../../../../../../tests/unit/execution/executor_test.cpp#L601) | `ExecutorTest` | `CompositeIndexServesAPrefixOfItsColumns` | A composite index now serves a PREFIX of its columns, not only a full match. (This test previously asserted the opposite -- that a prefix fell back to a scan -- which was true until range scans landed. |
| [621](../../../../../../tests/unit/execution/executor_test.cpp#L621) | `ExecutorTest` | `OrDoesNotUseAnIndex` | OR cannot narrow a lookup: a row satisfying either side could be anywhere in the index. |
| [650](../../../../../../tests/unit/execution/executor_test.cpp#L650) | `RangeScanTest` | `ThePlannerChoosesARangeScan` |  |
| [656](../../../../../../tests/unit/execution/executor_test.cpp#L656) | `RangeScanTest` | `ExclusiveAndInclusiveBoundsDiffer` |  |
| [663](../../../../../../tests/unit/execution/executor_test.cpp#L663) | `RangeScanTest` | `TwoSidedRanges` |  |
| [673](../../../../../../tests/unit/execution/executor_test.cpp#L673) | `RangeScanTest` | `ReversedOperandsFlipTheComparison` | `5 &lt; n` means the same as `n > 5`, and flipping the operands must flip the operator too. |
| [678](../../../../../../tests/unit/execution/executor_test.cpp#L678) | `RangeScanTest` | `EmptyAndFullRanges` |  |
| [687](../../../../../../tests/unit/execution/executor_test.cpp#L687) | `RangeScanTest` | `RangeScanAgreesWithAFullScan` | The strongest check: the same question asked two ways must agree. `n + 0` defeats the index, so one side scans and the other seeks. |
| [699](../../../../../../tests/unit/execution/executor_test.cpp#L699) | `RangeScanTest` | `RangeScanReflectsLaterModifications` |  |
| [706](../../../../../../tests/unit/execution/executor_test.cpp#L706) | `RangeScanTest` | `RangeCombinedWithAnUnindexedPredicate` |  |
| [717](../../../../../../tests/unit/execution/executor_test.cpp#L717) | `ExecutorTest` | `RangeScanUsesTheIndex` | Range scans. A range needs the entries ORDERED, which is exactly what a B+ tree provides and a hash index does not -- the reason the tree was worth building. |
| [726](../../../../../../tests/unit/execution/executor_test.cpp#L726) | `ExecutorTest` | `RangeBoundsRespectInclusivity` | Inclusive versus exclusive is the detail that silently returns one row too many or too few: Seek lands ON the bound, so `>` must skip the exact match. |
| [734](../../../../../../tests/unit/execution/executor_test.cpp#L734) | `ExecutorTest` | `TwoSidedRanges` |  |
| [743](../../../../../../tests/unit/execution/executor_test.cpp#L743) | `ExecutorTest` | `RangesAtAndPastTheEdges` |  |
| [756](../../../../../../tests/unit/execution/executor_test.cpp#L756) | `ExecutorTest` | `CompositeIndexSupportsEqualityPrefixPlusRange` | An index on (a, b) serves `a = 1 AND b > 5` because entries are sorted by the whole key: a range on b is contiguous only once a is pinned. |
| [769](../../../../../../tests/unit/execution/executor_test.cpp#L769) | `ExecutorTest` | `CompositeIndexCannotRangeOnANonLeadingColumn` | A range on the SECOND column alone cannot use the index: those entries are scattered across every value of the first column. |
| [779](../../../../../../tests/unit/execution/executor_test.cpp#L779) | `ExecutorTest` | `RangeScansAgreeWithTableScans` | The strongest check: the same question two ways must agree across ranges too. |
| [802](../../../../../../tests/unit/execution/executor_test.cpp#L802) | `ExecutorTest` | `IndexOrderRemovesTheSort` | ORDER BY served by an index. Sort is a BLOCKING operator -- it buffers every input row before emitting the first -- so removing it turns `ORDER BY id LIMIT 10` from "read and sort the whole table" into "read ten rows". |
| [812](../../../../../../tests/unit/execution/executor_test.cpp#L812) | `ExecutorTest` | `OrderByWithLimitChoosesAnIndex` |  |
| [823](../../../../../../tests/unit/execution/executor_test.cpp#L823) | `ExecutorTest` | `DescendingOrderUsesAReverseIndexScan` | DESC is served by a REVERSE index walk. (This test previously asserted the Sort stayed, which was true until reverse iteration existed.) |
| [834](../../../../../../tests/unit/execution/executor_test.cpp#L834) | `ExecutorTest` | `MixedOrderDirectionsKeepTheSort` | An index walk goes forwards or backwards, not both, so mixed directions cannot be served by one scan. |
| [842](../../../../../../tests/unit/execution/executor_test.cpp#L842) | `ExecutorTest` | `OrderByANonIndexedColumnKeepsTheSort` | Ordering by a column the index does not lead with must keep the Sort. |
| [852](../../../../../../tests/unit/execution/executor_test.cpp#L852) | `ExecutorTest` | `CompositeIndexProvidesPrefixOrder` | A composite index provides the order for a PREFIX of its columns. |
| [865](../../../../../../tests/unit/execution/executor_test.cpp#L865) | `ExecutorTest` | `IndexOrderedAndSortedResultsAgree` | The results must match whether or not the index supplied the order. |
| [881](../../../../../../tests/unit/execution/executor_test.cpp#L881) | `ExecutorTest` | `DescendingRangeScans` | A descending range walks from the upper bound down, mirroring the ascending case rather than reversing its output -- reversing would mean buffering everything, which is the cost this avoids. |
| [893](../../../../../../tests/unit/execution/executor_test.cpp#L893) | `ExecutorTest` | `DescendingAndAscendingResultsAreMirrors` |  |
| [917](../../../../../../tests/unit/execution/executor_test.cpp#L917) | `ExecutorTest` | `Concatenation` | String concatenation. `\|\|` produces a string that exists nowhere else -- not in a page, not in the plan, not in the input row -- so it needs an owner that outlives the returned Value. |
| [926](../../../../../../tests/unit/execution/executor_test.cpp#L926) | `ExecutorTest` | `ConcatenationWithNullIsNull` | NULL \|\| anything is NULL. Treating it as an empty string is a common and wrong shortcut: it silently turns a missing value into a present one. |
| [933](../../../../../../tests/unit/execution/executor_test.cpp#L933) | `ExecutorTest` | `ConcatenatedStringsSurviveAcrossRows` | Every row's result must be its own, not a view onto a buffer the next row overwrites -- the failure mode that corrupted multi-row inserts. |
| [938](../../../../../../tests/unit/execution/executor_test.cpp#L938) | `ExecutorTest` | `ConcatenationInAPredicate` |  |
| [946](../../../../../../tests/unit/execution/executor_test.cpp#L946) | `ExecutorTest` | `LikePatterns` | LIKE. Previously exact-match only, which is worse than unimplemented: a pattern query returned a plausible empty result instead of an error. |
| [956](../../../../../../tests/unit/execution/executor_test.cpp#L956) | `ExecutorTest` | `LikeUnderscoreMatchesExactlyOneCharacter` |  |
| [963](../../../../../../tests/unit/execution/executor_test.cpp#L963) | `ExecutorTest` | `LikeEdgeCases` |  |
| [976](../../../../../../tests/unit/execution/executor_test.cpp#L976) | `ExecutorTest` | `LikeHandlesPathologicalPatterns` | The classic exponential-blowup pattern. Naive recursive matching takes effectively forever here; the iterative single-backtrack version does not. |
| [995](../../../../../../tests/unit/execution/executor_test.cpp#L995) | `ExecutorTest` | `InSubquery` | Subqueries. One that does not read the outer row is evaluated ONCE and its result reused -- running it per row would give the same answer at N times the cost. |
| [1013](../../../../../../tests/unit/execution/executor_test.cpp#L1013) | `ExecutorTest` | `NotInSubqueryWithNullsMatchesNothing` | The NULL rule for NOT IN, which is the most surprising thing about it: a NULL in the subquery's result makes every non-match UNKNOWN rather than FALSE, because the NULL might have been the match. So NOT IN returns NOTHING. |
| [1027](../../../../../../tests/unit/execution/executor_test.cpp#L1027) | `ExecutorTest` | `ExistsSubquery` |  |
| [1035](../../../../../../tests/unit/execution/executor_test.cpp#L1035) | `ExecutorTest` | `ScalarSubquery` |  |
| [1043](../../../../../../tests/unit/execution/executor_test.cpp#L1043) | `ExecutorTest` | `ExplainShowsSubqueries` | A subquery used to print as nothing at all, leaving a filter with no condition. |
| [1059](../../../../../../tests/unit/execution/executor_test.cpp#L1059) | `ExecutorTest` | `SubqueryCardinalityIsChecked` |  |
| [1068](../../../../../../tests/unit/execution/executor_test.cpp#L1068) | `ExecutorTest` | `CorrelatedSubqueriesReadTheOuterRow` | The inner query's names resolve against its OWN from clause first, and only then against the query around it. |
| [1079](../../../../../../tests/unit/execution/executor_test.cpp#L1079) | `ExecutorTest` | `SubqueriesComposeWithOtherClauses` |  |
| [1089](../../../../../../tests/unit/execution/executor_test.cpp#L1089) | `ExecutorTest` | `InsertFromSelect` | INSERT ... SELECT |
| [1099](../../../../../../tests/unit/execution/executor_test.cpp#L1099) | `ExecutorTest` | `InsertFromSelectRespectsTheColumnList` | `INSERT INTO t (b, a) SELECT x, y` maps the query's FIRST column to the table's SECOND -- position in the column list, not in the schema. |
| [1111](../../../../../../tests/unit/execution/executor_test.cpp#L1111) | `ExecutorTest` | `InsertFromSelectOnTheSameTableTerminates` | The Halloween Problem in its INSERT form. `INSERT INTO t SELECT ... FROM t` must read the table AS IT WAS, not as it is becoming -- otherwise each inserted row feeds the scan and the statement never terminates. |
| [1120](../../../../../../tests/unit/execution/executor_test.cpp#L1120) | `ExecutorTest` | `InsertFromSelectChecksArityAndConstraints` |  |
| [1136](../../../../../../tests/unit/execution/executor_test.cpp#L1136) | `ExecutorTest` | `InsertFromSelectResolvesNamesInTheSourceScope` | The source is bound in a fresh scope, so its names resolve against its own FROM clause rather than the target table's. |
| [1143](../../../../../../tests/unit/execution/executor_test.cpp#L1143) | `ExecutorTest` | `InsertFromSelectMaintainsIndexes` |  |
| [1157](../../../../../../tests/unit/execution/executor_test.cpp#L1157) | `ExecutorTest` | `IndexOnlyScanWhenTheIndexCoversTheQuery` | Index-only scans: when the index contains every column the query needs, the heap row is never fetched. |
| [1167](../../../../../../tests/unit/execution/executor_test.cpp#L1167) | `ExecutorTest` | `NotIndexOnlyWhenAColumnIsMissingFromTheIndex` | A column outside the index forces the heap fetch. |
| [1178](../../../../../../tests/unit/execution/executor_test.cpp#L1178) | `ExecutorTest` | `IndexOnlyConsidersWhereAndOrderByColumns` | Covering requires every referenced column, not just the ones in the SELECT list -- WHERE and ORDER BY count too. |
| [1196](../../../../../../tests/unit/execution/executor_test.cpp#L1196) | `ExecutorTest` | `SelectStarIsNotIndexOnly` | `SELECT *` references every column, which is why it is almost never served by an index-only scan. |
| [1206](../../../../../../tests/unit/execution/executor_test.cpp#L1206) | `ExecutorTest` | `CountStarIsIndexOnly` | COUNT(*) references no particular column, so ANY index covers it -- and it is one of the biggest wins index-only scans offer, since counting never needs to touch a row at all. |
| [1220](../../../../../../tests/unit/execution/executor_test.cpp#L1220) | `ExecutorTest` | `AggregateOverANonIndexedColumnIsNotIndexOnly` | The dangerous direction: an aggregate over a column the index does NOT hold must not be index-only. |
| [1236](../../../../../../tests/unit/execution/executor_test.cpp#L1236) | `ExecutorTest` | `GroupByKeysCountTowardsCovering` |  |
| [1253](../../../../../../tests/unit/execution/executor_test.cpp#L1253) | `ExecutorTest` | `IndexOnlyAggregatesMatchHeapAggregates` | Aggregate results computed with and without the heap must agree exactly. |
| [1262](../../../../../../tests/unit/execution/executor_test.cpp#L1262) | `ExecutorTest` | `IndexOnlyResultsMatchHeapResults` | The results must be identical whether or not the heap was touched. |
| [1274](../../../../../../tests/unit/execution/executor_test.cpp#L1274) | `ExecutorTest` | `IndexOnlyStringsSurviveAcrossRows` | Strings decoded from a key must be owned by the row, not by the temporary buffer DecodeKey wrote into. |
| [1292](../../../../../../tests/unit/execution/executor_test.cpp#L1292) | `ExecutorTest` | `HashJoinMatchesNestedLoopForEveryJoinType` | Hash join. Build on the right, probe with the left: |
| [1323](../../../../../../tests/unit/execution/executor_test.cpp#L1323) | `ExecutorTest` | `HashJoinIsActuallySelectedForEquijoins` | Correctness tests cannot tell the two algorithms apart -- both produce identical results by definition, and a mutation forcing nested loops passes every one of them. This is the only test that proves the hash path runs. |
| [1339](../../../../../../tests/unit/execution/executor_test.cpp#L1339) | `ExecutorTest` | `HashJoinProducesTheSameRows` |  |
| [1353](../../../../../../tests/unit/execution/executor_test.cpp#L1353) | `ExecutorTest` | `HashJoinNullKeysMatchNothing` | A NULL key matches nothing, not even another NULL. Those rows are excluded from the hash table entirely and can appear only through outer padding. |
| [1365](../../../../../../tests/unit/execution/executor_test.cpp#L1365) | `ExecutorTest` | `HashJoinEmitsEveryMatchInABucket` | Several rows sharing a key must all be emitted -- the bucket, not just its first entry. |
| [1373](../../../../../../tests/unit/execution/executor_test.cpp#L1373) | `ExecutorTest` | `HashJoinWithCompositeKeys` | A multi-column equijoin hashes on both keys. |
| [1383](../../../../../../tests/unit/execution/executor_test.cpp#L1383) | `ExecutorTest` | `InequalityJoinsStillUseNestedLoops` | An inequality has no key to hash on, so nested loops must still run -- and still be correct. |
| [1392](../../../../../../tests/unit/execution/executor_test.cpp#L1392) | `ExecutorTest` | `SameSideEqualityIsNotAJoinKey` | `a.x = a.y` is a filter on one input, not a join key. Hashing on it would build a table keyed by a value the other side never produces. |
| [1404](../../../../../../tests/unit/execution/executor_test.cpp#L1404) | `ExecutorTest` | `PlainIndexBackfillsDuplicateValues` | Non-unique indexes. `CREATE INDEX` without UNIQUE must accept duplicates. Every earlier index test used a column whose values happened to be distinct, so a plain index that enforced uniqueness passed all of them. |
| [1416](../../../../../../tests/unit/execution/executor_test.cpp#L1416) | `ExecutorTest` | `PlainIndexAcceptsDuplicatesInsertedLater` |  |
| [1423](../../../../../../tests/unit/execution/executor_test.cpp#L1423) | `ExecutorTest` | `ChangingOneDuplicateLeavesTheOthersIndexed` | The entry removed must be the one for THAT row, not whichever shares its key. |
| [1436](../../../../../../tests/unit/execution/executor_test.cpp#L1436) | `ExecutorTest` | `RangeBoundsTreatDuplicatesAsOneValue` | A bound must admit or reject a value's duplicates together. |
| [1447](../../../../../../tests/unit/execution/executor_test.cpp#L1447) | `ExecutorTest` | `InclusiveUpperBoundOnACompositePrefix` | The same rule one level up: a bound on the leading column of a composite index covers every entry sharing that value. |
| [1453](../../../../../../tests/unit/execution/executor_test.cpp#L1453) | `ExecutorTest` | `OrderedWalksEmitEveryDuplicateAndNull` |  |
| [1468](../../../../../../tests/unit/execution/executor_test.cpp#L1468) | `ExecutorTest` | `IndexOnlyScanOverDuplicates` | Index-only rows are decoded from the key, which now carries a RID suffix the decoder must not mistake for data. |
| [1477](../../../../../../tests/unit/execution/executor_test.cpp#L1477) | `ExecutorTest` | `UniqueIndexStillRejectsDuplicates` |  |
| [1488](../../../../../../tests/unit/execution/executor_test.cpp#L1488) | `ExecutorTest` | `FailedCreateUniqueIndexLeavesNothingBehind` | A failed CREATE INDEX used to stay registered half-built, and the planner then used it: ORDER BY ... |
| [1500](../../../../../../tests/unit/execution/executor_test.cpp#L1500) | `ExecutorTest` | `CreateIndexRejectsATakenName` |  |
| [1508](../../../../../../tests/unit/execution/executor_test.cpp#L1508) | `ExecutorTest` | `AStaleEntryDoesNotTruncateTheScan` | An entry whose row is gone is one missing row, not the end of the scan. |
| [1522](../../../../../../tests/unit/execution/executor_test.cpp#L1522) | `ExecutorTest` | `RepeatingAnUndoneUpdateIsNotADuplicate` | If something restores a row without telling the index, the entry the UPDATE wrote is still there when it runs again. That is the row's own entry, not a duplicate. |
| [1540](../../../../../../tests/unit/execution/executor_test.cpp#L1540) | `ExecutorTest` | `HeavilyDuplicatedIndexAgreesWithAScan` | Duplicates spanning many leaves, changed at random, against a full scan. `v + 0` defeats the index, so each question is asked both ways. |
