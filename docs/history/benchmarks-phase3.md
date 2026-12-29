# Table heap throughput

_Full stack: TableHeap -> SlottedPage -> BufferPool -> DiskManager -> file._
_SyncMode::kNone so the numbers reflect CPU and cache cost, not fsync latency._

### 2M rows, table fits in the buffer pool

| metric | value |
|---|---|
| rows | 2000000 |
| pages | 18852 (147.3 MiB) |
| buffer pool | 24000 pages (127% of table) |
| mean row size | 73 bytes |
| insert | **1.22 M rows/s** (85 MiB/s) |
| flush | 0.08 s |
| scan | **10.68 M rows/s** (739 MiB/s) |
| pool hit rate during scan | 99.5% |
| pages read from disk | 18852 |

### 2M rows, buffer pool 10x smaller than the table

| metric | value |
|---|---|
| rows | 2000000 |
| pages | 18852 (147.3 MiB) |
| buffer pool | 1500 pages (8% of table) |
| mean row size | 73 bytes |
| insert | **1.90 M rows/s** (131 MiB/s) |
| flush | 0.01 s |
| scan | **8.35 M rows/s** (578 MiB/s) |
| pool hit rate during scan | 98.6% |
| pages read from disk | 56556 |
