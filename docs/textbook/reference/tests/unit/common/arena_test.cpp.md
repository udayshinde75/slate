# `tests/unit/common/arena_test.cpp`

**What it checks.** The arena. [Source](../../../../../../tests/unit/common/arena_test.cpp)

**How.** Alignment, growth, a random test for overlap.

**What it does not catch.** Use after a move (R-9).

**Fixtures and helpers.** `Node`.

12 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [16](../../../../../../tests/unit/common/arena_test.cpp#L16) | `Arena` | `AllocatesAndAdvances` |  |
| [26](../../../../../../tests/unit/common/arena_test.cpp#L26) | `Arena` | `RespectsAlignment` |  |
| [36](../../../../../../tests/unit/common/arena_test.cpp#L36) | `Arena` | `ZeroSizedAllocationStillReturnsUniquePointer` |  |
| [49](../../../../../../tests/unit/common/arena_test.cpp#L49) | `Arena` | `MakeConstructsInPlace` |  |
| [60](../../../../../../tests/unit/common/arena_test.cpp#L60) | `Arena` | `MakeArrayValueInitialises` |  |
| [70](../../../../../../tests/unit/common/arena_test.cpp#L70) | `Arena` | `CopyStringIsIndependentOfSource` |  |
| [82](../../../../../../tests/unit/common/arena_test.cpp#L82) | `Arena` | `GrowsAcrossBlocks` |  |
| [92](../../../../../../tests/unit/common/arena_test.cpp#L92) | `Arena` | `HandlesAllocationLargerThanBlockSize` |  |
| [102](../../../../../../tests/unit/common/arena_test.cpp#L102) | `Arena` | `ResetRetainsFirstBlock` |  |
| [115](../../../../../../tests/unit/common/arena_test.cpp#L115) | `Arena` | `ResetOnEmptyArenaIsSafe` |  |
| [122](../../../../../../tests/unit/common/arena_test.cpp#L122) | `Arena` | `IsMovable` |  |
| [131](../../../../../../tests/unit/common/arena_test.cpp#L131) | `Arena` | `RandomisedNoOverlapNoMisalignment` | Randomised: allocations must never overlap and must always be aligned. |
