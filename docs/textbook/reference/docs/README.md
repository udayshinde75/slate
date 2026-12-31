# `README.md`, `CHANGELOG.md` and `docs/`

Text files of the project, and how far each can be trusted. **Order of trust:** source code, then tests, then `CHANGELOG.md` and `COMPLETENESS.md`, then ADRs, last the design and history documents.

| File | What it is | Reliability |
|---|---|---|
| `README.md` | Overview, build, figures | Mostly right. Figures come from one computer, once |
| `CHANGELOG.md` | What changed between versions | Right as far as checked |
| `docs/COMPLETENESS.md` | What exists and what is missing | The best short summary of the limits |
| `docs/adr/0001-macos-only.md` | First platform decision | Replaced by 0005, then 0007 |
| `docs/adr/0002-lru-k-default-replacement.md` | Why LRU-K, with measurements | Hit rates reproduce exactly; the old version's 924 ns cannot be checked from git |
| `docs/adr/0003-catalog-in-system-tables.md` | Why the catalog is in tables | Valid |
| `docs/adr/0004-wal-lsn-conventions.md` | What an LSN is, the off-by-one trap | Valid |
| `docs/adr/0005-linux-only.md` | Second platform decision | Replaced by 0007 |
| `docs/adr/0006-cost-model.md` | Counting page reads instead of rules | Valid; R-21 shows its price |
| `docs/adr/0007-posix-both-platforms.md` | Linux and macOS | Valid |
| `docs/design/README.md` | Index of the plan | |
| `docs/design/01-architecture.md`, `02-storage-engine.md`, `03-query-engine.md`, `04-transactions-and-recovery.md`, `05-api-testing-performance.md`, `06-roadmap-and-reading.md` | The *plan*, written before the code | The best source for *original reasons*. Not a description: MVCC, B-link tree, statistics, vectorised execution and a background writer were never built |
| `docs/history/README.md` | Says that the following describe the past | |
| `docs/history/PHASE5-PROVENANCE.md`, `SESSION-NOTE.md` | Say openly that parts of tree and lock wiring were taken over without being read line by line at first | Important for judging claims about reviews |
| `docs/history/PHASE7-STATUS.md`, `PHASE8-STATUS.md`, `PHASE8-CONCURRENT-BTREE.md`, `PHASE9-STATUS.md`, `PHASE10-STATUS.md`, `PHASE11-STATUS.md`, `PHASE11-RANGES.md` | State after each phase, mistakes made and what they taught | Good case studies; details out of date |
| `docs/history/REVIEW-btree.md`, `REVIEW-lock-wiring.md`, `REVIEW-transaction-lifetime.md` | Code reviews | The first praises `Validate()` and the split check; it did not find R-1 and R-2 |
| `docs/history/BUG-multirow-varchar.md` | A dangling view, found by experiment | Recommended reading |
| `docs/history/audit-and-fixes.md` | Fixes up to 1.0 | |
| `docs/history/benchmarks-phase2.md`, `benchmarks-phase3.md`, `benchmarks-phase5.md` | Raw results | See [chapter 16](../../16_performance_engineering.md) |
