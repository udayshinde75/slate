# `tests/stress/btree_concurrency_test.cpp`

**What it checks.** Many threads on one tree. [Source](../../../../../tests/stress/btree_concurrency_test.cpp)

**How.** Written to fail first, and did: "1 of 2000 successfully inserted keys cannot be found".

**Fixtures and helpers.** `BTreeConcurrencyTest`.

3 tests. The remark is taken from the comment in the source, where there is one.

| Line | Suite | Test | Remark |
|---|---|---|---|
| [75](../../../../../tests/stress/btree_concurrency_test.cpp#L75) | `BTreeConcurrencyTest` | `ConcurrentInsertsAreAllRetrievable` | Every key a thread inserted successfully must afterwards be findable, and the tree must still satisfy its structural invariants. |
| [120](../../../../../tests/stress/btree_concurrency_test.cpp#L120) | `BTreeConcurrencyTest` | `ReadersSeeConsistentStateWhileWritersSplit` | Readers running alongside writers must never observe a malformed page. |
| [162](../../../../../tests/stress/btree_concurrency_test.cpp#L162) | `BTreeConcurrencyTest` | `ValidateRunsAlongsideWriters` | Validate used to latch a page while still holding its parent, the opposite order to a split, so the two could wait for each other for ever. |
