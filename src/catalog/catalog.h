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
#include "../common/foreign_key_action.h"
#include "../recovery/recovery_manager.h"
#include "../storage/table/table_heap.h"
#include "schema.h"

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace slate {

// Reserved OIDs. User tables start above kFirstUserOid so system OIDs stay
// stable across format revisions.
inline constexpr table_oid_t kSysTablesOid = 1;
inline constexpr table_oid_t kSysColumnsOid = 2;
inline constexpr table_oid_t kSysIndexesOid = 3;
inline constexpr table_oid_t kSysConstraintsOid = 4;   // from format version 3 on
inline constexpr table_oid_t kSysViewsOid = 5;
inline constexpr table_oid_t kFirstUserOid = 100;

inline constexpr std::string_view kSysTablesName = "slate_tables";
inline constexpr std::string_view kSysColumnsName = "slate_columns";
inline constexpr std::string_view kSysIndexesName = "slate_indexes";
inline constexpr std::string_view kSysConstraintsName = "slate_constraints";
inline constexpr std::string_view kSysViewsName = "slate_views";

// The hard-coded schemas that break the bootstrap cycle.
const Schema& SysTablesSchema();
const Schema& SysColumnsSchema();
const Schema& SysIndexesSchema();
const Schema& SysConstraintsSchema();
const Schema& SysViewsSchema();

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

// CHECK (text). Kept as it was written, and parsed again whenever the table is
// written to.
struct CheckInfo {
  std::string name;
  std::string text;
};


struct ForeignKeyInfo {
  std::string name;
  table_oid_t table = kInvalidTableOid;       // the one that refers
  std::vector<column_id_t> columns;
  table_oid_t ref_table = kInvalidTableOid;   // the one referred to
  std::vector<column_id_t> ref_columns;       // together the key of a unique index
  ForeignKeyAction on_delete = ForeignKeyAction::kNoAction;
  ForeignKeyAction on_update = ForeignKeyAction::kNoAction;
};

struct ViewInfo {
  uint32_t oid = 0;
  std::string name;
  std::string definition;   // the whole CREATE VIEW statement
};

struct TableInfo {
  table_oid_t oid = kInvalidTableOid;
  std::string name;  // as declared, case preserved
  Schema schema;
  page_id_t first_page_id = kInvalidPageId;
  std::unique_ptr<TableHeap> heap;
  std::vector<CheckInfo> checks;
  std::vector<ForeignKeyInfo> foreign_keys;

  // Roughly how many rows there are; -1 until somebody has counted. Kept up by
  // INSERT and DELETE but not by rollback, which is good enough for choosing a
  // plan and for nothing else.
  mutable std::atomic<int64_t> row_estimate{-1};
  void AdjustRowEstimate(int64_t by) const {
    if (row_estimate.load(std::memory_order_relaxed) >= 0) {
      row_estimate.fetch_add(by, std::memory_order_relaxed);
    }
  }
};

// Where a table or an index keeps its pages: a heap's first page, or an index's
// root.
struct StorageRef {
  page_id_t first_page = kInvalidPageId;
  bool is_index = false;
};

// The storage one transaction's DDL has made and discarded. Nothing is given back
// while the transaction can still go either way: discarded pages are freed after
// it commits, new ones after it rolls back.
struct DdlChanges {
  std::vector<StorageRef> created;
  std::vector<StorageRef> dropped;
  size_t renames = 0;   // and other changes that move no storage but have to be undone
};

// Any number of threads may look things up at once, and take no lock to do it.
// But nothing may be looked up while something is changed (by DDL, Reload or
// AttachLog), and what a lookup returned must not be used after that either.
//
// Keeping the two apart is up to the caller. A SQL statement locks kSysTablesOid
// until its transaction ends, shared, or exclusively for DDL, and all of the
// catalog with it. Several threads may make changes; those take turns by themselves.
class Catalog {
 public:
  // Bootstraps a fresh database or loads an existing one, deciding by whether
  // the header already records a catalog root.
  static Result<std::unique_ptr<Catalog>> Open(BufferPoolManager* pool, DiskManager* disk);

  Catalog(const Catalog&) = delete;
  Catalog& operator=(const Catalog&) = delete;

  // DDL is transactional. The rows describing a table are written under `txn`, so
  // rolling it back, or crashing before it commits, takes them back like any
  // other rows; the caller must then call Reload(). A null `txn` makes the change
  // permanent at once.
  Result<TableInfo*> CreateTable(std::string_view name, const Schema& schema,
                                 TxnContext* txn = nullptr);

  // --- indexes ------------------------------------------------------------
  Result<IndexInfo*> CreateIndex(std::string_view name, table_oid_t table,
                                 page_id_t root_page_id,
                                 std::vector<column_id_t> key_columns,
                                 bool is_unique = true, bool is_primary = false,
                                 TxnContext* txn = nullptr);

  [[nodiscard]] IndexInfo* GetIndex(std::string_view name);
  [[nodiscard]] IndexInfo* GetIndex(index_oid_t oid);
  [[nodiscard]] std::vector<IndexInfo*> GetTableIndexes(table_oid_t table);

  // Drops the table and every index on it. With a transaction the pages stay
  // allocated, for the caller to free once it commits; without one they are freed
  // here.
  Status DropTable(std::string_view name, TxnContext* txn = nullptr);
  Status DropIndex(std::string_view name, TxnContext* txn = nullptr);

  Status RenameTable(table_oid_t oid, std::string_view name, TxnContext* txn = nullptr);
  // Replaces the names of a table's columns. Their number and types must stay the
  // same: the rows already stored are read with them.
  Status RenameColumns(table_oid_t oid, const Schema& schema, TxnContext* txn = nullptr);

  // --- constraints --------------------------------------------------------
  // Replaces all of a table's CHECKs and foreign keys. Neither looks at the rows.
  Status SetConstraints(table_oid_t table, std::vector<CheckInfo> checks,
                        std::vector<ForeignKeyInfo> foreign_keys, TxnContext* txn = nullptr);
  // The foreign keys, of any table, that refer to this one.
  [[nodiscard]] std::vector<const ForeignKeyInfo*> ReferencesTo(table_oid_t table);
  // The unique index on exactly these columns, in any order, or null.
  [[nodiscard]] IndexInfo* FindUniqueIndex(table_oid_t table, std::vector<column_id_t> columns);

  // --- views --------------------------------------------------------------
  // Tables and views share one set of names.
  Status CreateView(std::string_view name, std::string_view definition,
                    TxnContext* txn = nullptr);
  Status DropView(std::string_view name, TxnContext* txn = nullptr);
  [[nodiscard]] const ViewInfo* GetView(std::string_view name);
  [[nodiscard]] std::vector<const ViewInfo*> Views();   // oldest first

  // Rebuilds everything held in memory from the system tables. Every TableInfo*
  // and IndexInfo* handed out before is invalid afterwards.
  Status Reload();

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

  // Route catalog writes through the log, so DDL and index metadata are
  // recovered like user data. Until this is called the catalog writes
  // unlogged, which is what the bootstrap needs (it runs before a log exists).
  void AttachLog(LogManager* log);

  // Creates the system tables that a file from an older version lacks. True if
  // there were any.
  Result<bool> AddMissingSystemTables();

  Status Checkpoint();

 private:
  Catalog(BufferPoolManager* pool, DiskManager* disk) : pool_(pool), disk_(disk) {}

  Status Bootstrap();
  Status Load();
  // The context every catalog write logs under, or null before AttachLog.
  TxnContext* CatalogTxn();

  Status WriteTableRow(table_oid_t oid, std::string_view name, page_id_t first_page,
                       TxnContext* txn);
  Status WriteIndexRow(const IndexInfo& info, TxnContext* txn);
  Status LoadIndexes();
  Status LoadConstraints();
  Status LoadViews();
  Status WriteColumnRows(table_oid_t oid, const Schema& schema, TxnContext* txn);
  // Deletes the rows of system table `system` whose column `key` holds `oid`.
  Status DeleteRows(table_oid_t system, column_id_t key, uint32_t oid, TxnContext* txn);
  Status DropIndexLocked(index_oid_t oid, TxnContext* txn);
  Status FreeTablePages(page_id_t first_page);

  BufferPoolManager* pool_ = nullptr;
  DiskManager* disk_ = nullptr;

  std::mutex change_latch_;   // held by whoever changes what follows; not by lookups
  std::unordered_map<std::string, table_oid_t> name_index_;  // key is lowercased
  std::unordered_map<table_oid_t, std::unique_ptr<TableInfo>> tables_;
  std::unordered_map<std::string, index_oid_t> index_name_index_;   // key is lowercased
  std::unordered_map<index_oid_t, std::unique_ptr<IndexInfo>> indexes_;
  std::unordered_map<std::string, std::unique_ptr<ViewInfo>> views_;   // key is lowercased
  index_oid_t next_index_oid_ = kFirstUserOid;
  LogManager* log_ = nullptr;
  // txn_id is kCatalogTxnId, which analysis treats as permanently committed.
  TxnContext catalog_txn_{kCatalogTxnId, kInvalidLsn, nullptr};
  table_oid_t next_oid_ = kFirstUserOid;
  std::atomic<uint64_t> version_{1};
};

}  // namespace slate
