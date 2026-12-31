# `tests/unit/parser/parser_test.cpp`

**What it checks.** Parser. [Source](../../../../../../tests/unit/parser/parser_test.cpp)

**How.** Compares the printed tree. Random texts and random sequences of tokens. `BetweenDoesNotSwallowTheFollowingAnd` tests one half of the problem.

**What it does not catch.** The other half: a comparison after `BETWEEN` (R-36); long chains of joins and repeated `EXPLAIN` (R-4).

25 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [27](../../../../../../tests/unit/parser/parser_test.cpp#L27) | `Parser` | `ArithmeticPrecedence` |  |
| [33](../../../../../../tests/unit/parser/parser_test.cpp#L33) | `Parser` | `ArithmeticIsLeftAssociative` |  |
| [40](../../../../../../tests/unit/parser/parser_test.cpp#L40) | `Parser` | `BooleanPrecedence` |  |
| [48](../../../../../../tests/unit/parser/parser_test.cpp#L48) | `Parser` | `ComparisonBindsTighterThanBooleans` |  |
| [56](../../../../../../tests/unit/parser/parser_test.cpp#L56) | `Parser` | `UnaryMinusBindsTighterThanBinaryOperators` |  |
| [62](../../../../../../tests/unit/parser/parser_test.cpp#L62) | `Parser` | `NotBindsLooserThanComparison` |  |
| [71](../../../../../../tests/unit/parser/parser_test.cpp#L71) | `Parser` | `BetweenDoesNotSwallowTheFollowingAnd` | The BETWEEN trap: `a BETWEEN x AND y` contains an AND that belongs to BETWEEN, not to boolean logic. Parsing it as boolean AND silently produces a different, valid-looking expression. |
| [83](../../../../../../tests/unit/parser/parser_test.cpp#L83) | `Parser` | `IsNullIsPostfix` |  |
| [90](../../../../../../tests/unit/parser/parser_test.cpp#L90) | `Parser` | `InList` |  |
| [96](../../../../../../tests/unit/parser/parser_test.cpp#L96) | `Parser` | `CaseExpressions` |  |
| [104](../../../../../../tests/unit/parser/parser_test.cpp#L104) | `Parser` | `LiteralsAndParameters` |  |
| [117](../../../../../../tests/unit/parser/parser_test.cpp#L117) | `Parser` | `QualifiedNamesAndStars` |  |
| [125](../../../../../../tests/unit/parser/parser_test.cpp#L125) | `Parser` | `SelectClauses` |  |
| [136](../../../../../../tests/unit/parser/parser_test.cpp#L136) | `Parser` | `Joins` |  |
| [150](../../../../../../tests/unit/parser/parser_test.cpp#L150) | `Parser` | `Insert` |  |
| [158](../../../../../../tests/unit/parser/parser_test.cpp#L158) | `Parser` | `UpdateAndDelete` |  |
| [166](../../../../../../tests/unit/parser/parser_test.cpp#L166) | `Parser` | `CreateTable` |  |
| [178](../../../../../../tests/unit/parser/parser_test.cpp#L178) | `Parser` | `DropIndexAndTransactions` |  |
| [191](../../../../../../tests/unit/parser/parser_test.cpp#L191) | `Parser` | `ErrorsCarryAPosition` |  |
| [201](../../../../../../tests/unit/parser/parser_test.cpp#L201) | `Parser` | `RejectsTrailingInput` | Quietly dropping "; DROP TABLE t" is how injection stops looking like an error, so trailing input is rejected rather than ignored. |
| [207](../../../../../../tests/unit/parser/parser_test.cpp#L207) | `Parser` | `RejectsIncompleteStatements` |  |
| [222](../../../../../../tests/unit/parser/parser_test.cpp#L222) | `Parser` | `ExpressionsRoundTripThroughTheParser` | Round-trip: printing a parsed tree and reparsing it must give the same tree. A single property covering the whole grammar -- any printer or parser asymmetry shows up as a mismatch. |
| [250](../../../../../../tests/unit/parser/parser_test.cpp#L250) | `Parser` | `SurvivesArbitraryBytes` | Arbitrary bytes must produce a tree or a clean error -- never a crash, never a hang. This is why slate_parser depends on nothing but slate_common. |
| [263](../../../../../../tests/unit/parser/parser_test.cpp#L263) | `Parser` | `SurvivesRandomTokenSequences` | Random token soup gets much deeper into the parser than random bytes, which usually die in the lexer. |
| [281](../../../../../../tests/unit/parser/parser_test.cpp#L281) | `Parser` | `DeeplyNestedExpressionsDoNotBlowTheStack` |  |
