# Progress and coverage

State of this book for Slate 1.2.1, commit `5093f42`. Last audit: 2026-12-31.

## Summary

| | |
|---|---|
| Chapters | 24 of 24 written |
| Project files with an entry in the reference | **217 of 217 (100.0%)** |
| Functions found by a rough search of `src/`, `include/`, `tools/` that appear in no page | **0** of 1219 |
| Links checked, broken | 5,383, 0 |
| References to a line in a file, all inside the file | 2,209 |
| Diagrams | 20 |
| Findings | 39 |

These figures come from `tools/check_book.py`, which takes the list of files from `git ls-files`, not from memory. **They measure presence, not depth.** For depth, see the next section.

## How thoroughly each part was read

| Area | Read | Described |
|---|---|---|
| `include/`, `src/` | In full, all files | Each file has a page; each function is named; important ones have a section with steps, cost and faults |
| `tools/`, `examples/`, `benchmarks/` | In full | One page per file or folder |
| `CMakeLists.txt`, `cmake/`, `.github/`, presets | In full | Described in the reference |
| `docs/adr/` | In full | Chapter 19 |
| `docs/design/` | 01, 02, 04 in full; 03 and 06 mostly; **05 in parts** | Chapter 19; planned against built |
| `docs/history/` | Conclusions and case studies; **not every paragraph** | Case studies in chapters 4 to 8, 13 |
| `scripts/checks/` | Eight in full, **three in parts** | One entry each |
| `tests/` | **All names and groups; bodies only where a claim depends on them** | One page per file: what it covers, its test names, gaps |

## Not fully analysed

- **Bodies of most tests.** The pages list all 677 tests by name with the subject of each file. Whether each checks what its name says was not verified one by one.
- `tests/stress/crash_connections_test.cpp`: the second half was skimmed.
- `docs/design/05-api-testing-performance.md`.
- The generated hardware variants in `crc32c.cpp` were checked by result, not instruction by instruction. The x86 one could not be run on the computer used.

## Checked by running

Everything on copies outside the repository. Nothing in it was changed except for this folder.

- Complete test suite with coverage: all 37 programs passed; 90.8% of lines, 79.0% of branches.
- All benchmarks, three runs each (chapter 16).
- All 20 diagrams were drawn with Mermaid 12.3; one mistake was found and corrected.
- The examples in chapters 1, 6, 7, 8, 9, 12 and 14 are output of real programs, some lines shortened.
- Findings marked *confirmed* were reproduced, except where the entry says "from reading".

## Could not be checked

| Question | Why |
|---|---|
| The 923.9 ns of the first LRU-K | That version is not in the git history. Reconstructed instead |
| On which computer the recorded benchmarks ran | Not written down |
| Behaviour on real power failure | Needs hardware. `kill -9` does not show it |
| Linux | All runs were on macOS, ARM |
| Many reasons for decisions | Not recorded; marked as such in chapter 19 |
| Literature | Cited from memory; not looked up again |

## Unresolved questions

1. **R-33:** can a writer change a page while a flush writes it? Not reachable today as far as I can see; not proved.
2. **R-23, R-24:** found by reading, not reproduced.
3. One run of the commit benchmark with 4 threads gave 259 per second instead of 800. Unexplained.
4. Why are correlated period (8), frames per shard (64) and shards per core (16) what they are?

## Concepts only touched

Serialisable snapshot isolation, join ordering by dynamic programming, histograms, compiled queries, replication. Slate has none of them; chapters 10 to 12 say what they are and where to read on.

## Next steps

1. Repair R-31 and R-1, with the tests named in 15.10. Then update their entries in chapter 20 and the pages concerned.
2. After any change to the source: run `tools/check_book.py`. It finds missing files and lines beyond the end of a file, but **not** references that now point to a *different* line inside it.
3. Go through the test bodies, starting with `sql_correctness_test.cpp`, and note weak ones in chapter 15.
