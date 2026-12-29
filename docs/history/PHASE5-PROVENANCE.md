# Phase 5 provenance note

This file exists because the honest account of how Phase 5 came together is not the usual one, and
that ought to be written down rather than glossed over.

## What happened

Partway into Phase 5 the working tree was found to already contain a substantially complete B+ tree:

```
src/index/b_plus_tree.h            135 lines
src/index/b_plus_tree.cpp          753 lines
src/index/b_plus_tree_page.h       169 lines
src/index/b_plus_tree_page.cpp     293 lines
tests/unit/index/b_plus_tree_test.cpp   (22 tests)
```

These files were not authored in the session that assembled this phase, and were not read line by
line. They appear to be an earlier attempt within the same project — the prose matches
`docs/design/` closely, including the 90/10 split rationale.

Worse, a rewritten `key_codec.h` had already overwritten the API those files depended on
(`KeySchema`, `SortOrder`, `NullOrder`, `EncodeKey`, `DecodeKey`, `EncodedKey`), so they no longer
compiled. The original codec implementation was gone.

## What was done about it

Deleting 1,350 lines of apparently-working code would have been wasteful; presenting it as
line-by-line reviewed would have been false. So:

1. The required API surface was recovered by inspecting every call site in the surviving tree and its
   test suite.
2. `key_codec.{h,cpp}` was reshaped to exactly that surface, keeping the encoding logic — which has
   its own independent property tests in `tests/unit/index/key_codec_test.cpp`.
3. The tree was then verified **black box**, against its own suite and the independent codec tests.

## What that verification actually covers

The strongest evidence is behavioural, not textual:

- **Two shadow models against `std::map`** (fixed-length and variable-length keys), which assert the
  tree agrees with a reference map after every operation and run `Validate()` throughout —
  8.2 seconds of randomised insert/delete/lookup/scan.
- **`Validate()`** checks, over the whole tree: uniform leaf depth, sortedness within every node,
  every key in `child[i]` inside `[separator[i], separator[i+1])`, the leaf chain visiting every leaf
  exactly once in key order, and no non-root node underfull.
- Multi-level growth (20k keys), composite keys with mixed ASC/DESC, non-unique via RID suffix,
  range scans, `Seek`, reopen after flush, page reclamation on delete.
- Clean under ASan + UBSan; zero warnings under `-Werror` with the full pedantic set.

## What it does not cover

- **No line-by-line review of the 1,350 lines.** Behaviour is verified; style, comment accuracy and
  internal design choices are not vouched for.
- The tree is **single-threaded**. Concurrency is Phase 8.
- Bulk loading and suffix truncation are not implemented.

**Done: see `REVIEW-btree.md`.** The single-threaded tree is well built — copy-up/push-up correct
and documented, splits feasibility-checked, sibling pointers maintained in all three directions,
rebalance structured to make delete/merge tractable. One significant gap found: **the tree writes no
log records, so indexes are not crash-safe and a crash leaves the heap and its indexes
inconsistent.** That must be fixed before the concurrent tree, not after.

## Two real bugs this process surfaced

1. **`Result<T>::value()` on a failed Result returned garbage.** A test called `.value()` on an
   `EncodeKey` that had failed, and proceeded on an empty key — silently. `value()` now aborts with
   the carried status. Silently continuing on a value that was never produced is exactly the failure
   mode a database cannot afford.

2. **Negative zero broke key encoding.** `-0.0` and `+0.0` compare equal in SQL but have different
   bit patterns, so they encoded to different keys — an index would have held them as two distinct
   entries that compare equal, and a lookup for one would miss the other. NaN had the same problem
   across its many bit patterns. Both are now normalised before encoding. Found by the
   order-preservation property test, which is precisely what that test exists for.
