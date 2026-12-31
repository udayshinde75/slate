# `tests/unit/api/window_test.cpp`

**What it checks.** Window functions. [Source](../../../../../../tests/unit/api/window_test.cpp)

**How.** Numbering, frames, `LAG`/`LEAD`, refusals. Random tests against SQLite are in `scripts/checks/compare_windows.py`.

**What it does not catch.** Window functions inside an expression such as `-ROW_NUMBER()` (R-15).

**Fixtures and helpers.** `WindowTest`.

7 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [16](../../../../../../tests/unit/api/window_test.cpp#L16) | `WindowTest` | `NumbersRows` |  |
| [28](../../../../../../tests/unit/api/window_test.cpp#L28) | `WindowTest` | `AggregatesOverPartitionsAndFrames` |  |
| [48](../../../../../../tests/unit/api/window_test.cpp#L48) | `WindowTest` | `ReachesOtherRows` |  |
| [63](../../../../../../tests/unit/api/window_test.cpp#L63) | `WindowTest` | `StringsOutliveTheirRows` | A row's string can come from a row that has already been handed out. |
| [79](../../../../../../tests/unit/api/window_test.cpp#L79) | `WindowTest` | `FitsIntoTheRestOfAQuery` |  |
| [110](../../../../../../tests/unit/api/window_test.cpp#L110) | `WindowTest` | `RefusesWhatMakesNoSense` |  |
| [137](../../../../../../tests/unit/api/window_test.cpp#L137) | `WindowTest` | `SumsOnlyHaveToFitAtTheEnd` |  |
