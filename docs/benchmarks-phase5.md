# B+ tree benchmarks

### Rightmost-split heuristic, 300000 ascending keys

| split policy | leaf fill | leaf pages | height |
|---|---|---|---|
| 50/50 (midpoint)   | **50%** | 1407 | 3 |
| 90/10 (rightmost)  | **90%** | 782 | 3 |

### Point lookup, 300000 random BIGINT keys (index fully resident)

| path | build | lookup |
|---|---|---|
| slate B+ tree, pre-encoded key | 1681 ns/insert | **1356 ns** |
| slate B+ tree, encoding per lookup | - | 1310 ns |
| std::map<int64_t> | 742 ns/insert | 893 ns |

_Height 3, so each B+ tree probe is 3 page fetches: hash lookup, mutex, pin, binary search, unpin. std::map is a bare pointer chase with no paging, no encoding and no latching -- the comparison is a floor, not a rival._

### Full ordered scan via the leaf sibling chain

| entries | ns/entry | M entries/s |
|---|---|---|
| 300000 | 96 | **10.47** |
