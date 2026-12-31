# `src/common/foreign_key_action.h`

One enumeration, `ForeignKeyAction`, with `kNoAction`, `kRestrict`, `kCascade`, `kSetNull` and `kSetDefault`: what happens to the rows that refer to one that is deleted or renumbered.

**Why a file of its own?** The parser, the catalog and the planner all need it, and the parser may depend only on `common`. Putting it in the catalog would have given the parser a dependency it must not have.

**On disk.** The numbers are stored in `slate_constraints`, so their order must never change, and new actions go at the end.

`kNoAction` and `kRestrict` both refuse, at different times: `RESTRICT` as soon as the row is touched, `NO ACTION` at the end of the statement, when other rows of the same statement may have put things right. See `ForeignKeys` in [`executor.cpp`](../execution/executor.cpp.md).
