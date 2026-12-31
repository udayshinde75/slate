# `src/common/value_cast.h`

**Why it exists.** `Value`'s accessors reinterpret a union, so reading a BIGINT as an INTEGER keeps its low 32 bits. Everything that puts a value where another type is expected has to come through here, where a value that does not fit is an error. Before 1.0 it did not always do so: the changelog lists "Numbers out of range were stored as different ones" among the bugs fixed. The implementation is in [`value_cast.cpp`](value_cast.cpp.md).

**Used by** the binder (constant folding, index bounds), the executor (INSERT and UPDATE), the evaluator (`CAST`, mixed arithmetic), the catalog (defaults), and the key codec.

### `IndexBound`

<!--facts-->**Where** [value_cast.h:52–57](../../../../../src/common/value_cast.h#L52)<!--/facts-->

What a bound written in a query becomes on a column of a certain type. `WHERE id < 1.5` on an INTEGER column has no index key 1.5; the bound becomes `id <= 1`. The struct holds the new value and whether it is inclusive.

### `IndexBound::Kind`

<!--facts-->**Where** [value_cast.h:53](../../../../../src/common/value_cast.h#L53)<!--/facts-->

`kValue`: use the value. `kUnbounded`: every stored value satisfies the bound, as in `id < 1e30`. `kNothing`: none does, as in `id > 1e30`, or any comparison with NULL.
