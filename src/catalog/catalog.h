// Catalog: table and column metadata.
//
// ===========================================================================
// WHY THE CATALOG LIVES IN ORDINARY TABLES
//
// Metadata is stored in *system tables* -- real heaps of real tuples on real
// pages -- rather than in a bespoke serialized format. That buys, from
// machinery that already exists and is already tested:
//
//   * durability and crash recovery (phases 1-3, 6-7) with no new code
//   * queryability: `SELECT * FROM slate_tables` will just work once there is
//     a SELECT, with no special-case executor
//   * transactional DDL almost by accident once phase 8 lands -- CREATE TABLE
//     inside a rolled-back transaction will roll back. MySQL lacked that for
//     years precisely because its dictionary was not a set of ordinary tables.
//
// THE BOOTSTRAP PROBLEM: reading the catalog requires knowing the catalog's own
// schema and location. Resolved in two steps, no recursion:
//
//   1. The system tables' schemas are hard-coded C++ constants (below), so
//      they are never read from disk.
//   2. `slate_tables` contains a row for every table INCLUDING itself and the
//      other system tables, and the database header records where
//      `slate_tables` starts. So one header field bootstraps everything: open
//      slate_tables with the built-in schema, scan it, and every other table --
//      system or user -- is discoverable from there.
//
// Column rows for the system tables are written to `slate_columns` too, so the
// picture is complete for anyone querying it, but loading never depends on
// them.
// ===========================================================================
#pragma once

#include <slate/config.h>
#include <slate/status.h>

#include "../buffer/buffer_pool_manager.h"
#include "../recovery/recovery_manager.h"
#include "../storage/table/table_heap.h"
#include "schema.h"

#include <atomic>
#include <memory>
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace slate {

// Reserved OIDs. User tables start above kFirstUserOid so system OIDs stay
// stable across format revisions.
inline constexpr table_oid_t kSysTablesOid = 1;
inline constexpr table_oid_t kSysColumnsOid = 2;
inline constexpr table_oid_t kSysIndexesOid = 3;
inline constexpr table_oid_t kFirstUserOid = 100;

inline constexpr std::string_view kSysTablesName = "slate_tables";
inline constexpr std::string_view kSysColumnsName = "slate_columns";
inline constexpr std::string_view kSysIndexesName = "slate_indexes";

// The hard-coded schemas that break the bootstrap cycle.
const Schema& SysTablesSchema();
const Schema& SysColumnsSchema();
const Schema& SysIndexesSchema();

bool IsSystemTable(std::string_view name);

struct IndexInfo {
  index_oid_t oid = kInvalidTableOid;
  table_oid_t table_oid = kInvalidTableOid;
  std::string name;
  page_id_t root_page_id = kInvalidPageId;
  bool is_unique = true;
  bool is_primary = false;
  std::vector<column_id_t> key_columns;
};

struct TableInfo {
  table_oid_t oid = kInvalidTableOid;
  std::string name;  // as declared, case preserved
  Schema schema;
  page_id_t first_page_id = kInvalidPageId;
  std::unique_ptr<TableHeap> heap;
};

class Catalog {
 public:
  // Bootstraps a fresh database or loads an existing one, deciding by whether
  // the header already records a catalog root.
  static Result<std::unique_ptr<Catalog>> Open(BufferPoolManager* pool, DiskManager* disk);

  Catalog(const Catalog&) = delete;
  Catalog& operator=(const Catalog&) = delete;

  Result<TableInfo*> CreateTable(std::string_view name, const Schema& schema);

  // --- indexes ------------------------------------------------------------
  Result<IndexInfo*> CreateIndex(std::string_view name, table_oid_t table,
                                 page_id_t root_page_id,
                                 std::vector<column_id_t> key_columns,
                                 bool is_unique = true, bool is_primary = false);

  [[nodiscard]] IndexInfo* GetIndex(std::string_view name);
  [[nodiscard]] IndexInfo* GetIndex(index_oid_t oid);
  [[nodiscard]] std::vector<IndexInfo*> GetTableIndexes(table_oid_t table);

  // Records a new root after a root split.
  //
  // THIS IS NOT BOOKKEEPING. The root moves when it splits, and that lives in
  // memory only unless it is written down. Reopening a tree at a stale root
  // descends into what is now an interior subtree, so lookups silently see only
  // part of the index -- wrong answers that look like correct ones. Every root
  // split must call this.
  Status UpdateIndexRoot(index_oid_t index, page_id_t new_root);
  Status DropTable(std::string_view name);

  // nullptr when absent. Lookup is case-insensitive, matching SQL identifiers.
  [[nodiscard]] TableInfo* GetTable(std::string_view name);
  [[nodiscard]] TableInfo* GetTable(table_oid_t oid);

  [[nodiscard]] std::vector<std::string> TableNames() const;
  [[nodiscard]] size_t table_count() const;

  // Bumped by every DDL statement.
  //
  // This is the mechanism for prepared-statement invalidation (phase 14): a
  // cached physical plan records the version it was compiled against, and is
  // rebuilt when the version moves. Without it, ALTER TABLE plus a cached plan
  // means reading the wrong bytes.
  [[nodiscard]] uint64_t version() const noexcept {
    return version_.load(std::memory_order_acquire);
  }

  // Persist header changes. DDL is not yet atomic -- see the note in the .cpp.
  // Route catalog writes through the log, so DDL and index metadata are
  // recovered like user data. Until this is called the catalog writes
  // unlogged, which is what the bootstrap needs (it runs before a log exists).
  void AttachLog(LogManager* log);

  Status Checkpoint();

 private:
  Catalog(BufferPoolManager* pool, DiskManager* disk) : pool_(pool), disk_(disk) {}

  Status Bootstrap();
  Status Load();
  // The context every catalog write logs under, or null before AttachLog.
  TxnContext* CatalogTxn();

  Status WriteTableRow(table_oid_t oid, std::string_view name, page_id_t first_page);
  Status WriteIndexRow(const IndexInfo& info);
  Status LoadIndexes();
  Status WriteColumnRows(table_oid_t oid, const Schema& schema);
  Status DeleteRowsFor(table_oid_t oid);
  Status FreeTablePages(page_id_t first_page);
  [[nodiscard]] TableInfo* FindLocked(std::string_view name) const;

  BufferPoolManager* pool_ = nullptr;
  DiskManager* disk_ = nullptr;

  mutable std::shared_mutex latch_;  // read-mostly: DDL is rare, lookups are not
  std::unordered_map<std::string, table_oid_t> name_index_;  // key is lowercased
  std::unordered_map<table_oid_t, std::unique_ptr<TableInfo>> tables_;
  std::unordered_map<std::string, index_oid_t> index_name_index_;   // key is lowercased
  std::unordered_map<index_oid_t, std::unique_ptr<IndexInfo>> indexes_;
  index_oid_t next_index_oid_ = kFirstUserOid;
  LogManager* log_ = nullptr;
  // txn_id is kCatalogTxnId, which analysis treats as permanently committed.
  TxnContext catalog_txn_{kCatalogTxnId, kInvalidLsn, nullptr};
  table_oid_t next_oid_ = kFirstUserOid;
  std::atomic<uint64_t> version_{1};
};

}  // namespace slate
