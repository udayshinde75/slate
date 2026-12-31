# `tests/`

37 test programs in GoogleTest and one check of the command line's version. Each file has a page below this folder; [chapter 15](../../15_testing_and_correctness.md) judges them as a whole.

## `CMakeLists.txt`

Fetches GoogleTest 1.15.2 and defines one program per file, so that a failure stays contained. `gtest_discover_tests` registers every single test with `ctest`. Warnings are fewer than for the engine.

## `unit/api/sql_fixture.h`

`SqlTest`: a new database in a directory of its own, removed afterwards. `Ok(sql)` must succeed, `Fails(sql, part)` must fail with this text, `Run(sql)` gives the rows as `a|b;c|d`. So a test is one line:

```cpp
EXPECT_EQ(Run("SELECT 1 + 1"), "2");
```

`synchronous = false` makes the tests fast; that `true` really syncs is checked by no test here.

## `data/format-version-2.db`

A database written by version 1.0, opened by `ForeignKeyTest.OpensFilesFromVersion1`.
