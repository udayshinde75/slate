# ADR-0003: Store the catalog in ordinary system tables

## Status
Accepted (2026-07-29).

## Context
Table and column metadata has to live somewhere durable. The obvious approach is a bespoke
serialized structure — a blob of schema descriptors in a reserved page range, with its own encoder,
its own crash-safety story, and its own recovery path.

## Decision
Store the catalog in **system tables**: real heaps of real tuples on real pages, using the same
`TableHeap`, `SlottedPage` and `Tuple` code paths as user data.

- `slate_tables` — one row per table, **including itself and the other system tables**
- `slate_columns` — one row per column
- `slate_indexes` — defined now, populated in phase 5

**The bootstrap cycle** (reading the catalog requires knowing the catalog's schema and location) is
broken in two steps, with no recursion:

1. The three system schemas are hard-coded C++ constants, so they are never read from disk.
2. `slate_tables` describes itself, and the database header records where it starts. One header field
   therefore bootstraps everything: open `slate_tables` with the built-in schema, scan it, and every
   other table — system or user — is discoverable.

Column rows for the system tables *are* written to `slate_columns`, so `SELECT * FROM slate_columns`
will be complete once there is a SELECT. Loading never depends on them.

## Consequences
**Gained, at no cost:**
- Durability, page checksums, and (from phase 7) crash recovery — machinery already written and
  already tested against a fault injector.
- Queryability. `SELECT * FROM slate_tables` needs no special-case executor.
- **Transactional DDL, almost by accident.** Once phase 8 wraps heap writes in transactions,
  `CREATE TABLE` inside a rolled-back transaction rolls back, because creating a table *is* inserting
  rows. MySQL lacked this for years precisely because its data dictionary was not a set of ordinary
  tables.
- Dogfooding: the catalog is the first real user of the heap, and it found bugs in it.

**Costs and current gaps:**
- Column order is semantic (it determines physical layout) but heap order is arbitrary, so columns
  carry an explicit `ordinal` and are sorted on load. There is a test for a 30-column table.
- **DDL is not yet atomic.** No log (phase 6), no transactions (phase 8). Ordering is chosen so the
  failure mode is a leak rather than corruption: bootstrap publishes the header's catalog root
  *last*, and `DropTable` removes metadata *before* freeing pages. A crash leaks pages, recoverable
  by a future VACUUM; it never leaves the catalog pointing at freed space.
- A wrong `catalog_root_page_id` that happens to point at a valid empty heap passes every
  page-level check. Only the catalog's own invariant — that `slate_tables` must describe itself —
  catches it, and it does: there is a test using another system table's page as the decoy.

## Alternatives considered
- **Serialized schema blob in a reserved page.** Simpler to write, but needs its own encoder,
  versioning, crash-safety and recovery, and is not queryable. Every one of those is work already
  done for tuples.
- **Fixed header fields for each system table root.** Would avoid the self-describing scan, but adds
  a header field per system table and makes the format less extensible. The self-reference costs one
  scan of a table that has as many rows as the database has tables.
