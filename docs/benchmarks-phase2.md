# Buffer pool replacement policy comparison

_2000000 references per trace, page size 8192 bytes._

### Uniform random  (2000000 refs over 20000 distinct pages)

| pool (% of working set) | LRU | CLOCK | LRU-K |
|---|---|---|---|
| 500 (2%) | 2.490% | 2.491% | **2.500%** |
| 1000 (5%) | 4.990% | 4.989% | **4.996%** |
| 2000 (10%) | 9.983% | 9.968% | **9.984%** |
| 4000 (20%) | 19.92% | 19.92% | **19.93%** |
| 8000 (40%) | 39.84% | **39.89%** | 39.88% |

### Zipfian (theta = 0.99)  (2000000 refs over 20000 distinct pages)

| pool (% of working set) | LRU | CLOCK | LRU-K |
|---|---|---|---|
| 500 (2%) | 51.90% | 50.75% | **60.55%** |
| 1000 (5%) | 60.02% | 58.93% | **67.10%** |
| 2000 (10%) | 68.48% | 67.52% | **74.19%** |
| 4000 (20%) | 77.38% | 76.57% | **81.26%** |
| 8000 (40%) | 86.71% | 86.19% | **88.60%** |

### Hot working set with interleaved sequential scan  (2000000 refs over 42000 distinct pages)

| pool (% of working set) | LRU | CLOCK | LRU-K |
|---|---|---|---|
| 250 (1%) | 13.42% | 13.58% | **23.57%** |
| 500 (1%) | 16.53% | 18.56% | **26.53%** |
| 1000 (2%) | 20.10% | 21.87% | **29.42%** |
| 2000 (5%) | 23.18% | 24.83% | **31.67%** |
| 4000 (10%) | 25.97% | 27.62% | **32.76%** |

### Policy cost per reference (pool = 2000 frames)

| policy | ns / reference |
|---|---|
| LRU   | 39.1 |
| CLOCK | 38.9 |
| LRU-K | 32.8 |
