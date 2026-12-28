#include "catalog.h"

#include "../common/macros.h"

#include <algorithm>
#include <cctype>
#include <utility>

namespace slate {
namespace {

std::string Lower(std::string_view s) {
  std::string out{s};
  std::transform(out.begin(), out.end(), out.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return out;
}

Schema BuildOrDie(std::vector<Column> columns) {
  auto s = Schema::Create(std::move(columns));
  SLATE_CHECK(s.ok(), "a hard-coded system table schema is invalid");
  return std::move(s).value();
}

}  // namespace

// ---------------------------------------------------------------------------
// Hard-coded system schemas. These are the fixed point that makes the catalog
// self-describing without being self-referential.
// ---------------------------------------------------------------------------
const Schema& SysTablesSchema() {
  static const Schema schema = BuildOrDie({
      Column{"table_oid", TypeId::kInteger, 0, false},
      Column{"name", TypeId::kVarchar, 0, false},
      Column{"first_page_id", TypeId::kInteger, 0, false},
  });
  return schema;
}

const Schema& SysColumnsSchema() {
  static const Schema schema = BuildOrDie({
      Column{"table_oid", TypeId::kInteger, 0, false},
      Column{"ordinal", TypeId::kInteger, 0, false},
      Column{"type_id", TypeId::kInteger, 0, false},
      Column{"max_length", TypeId::kInteger, 0, false},
      Column{"nullable", TypeId::kBoolean, 0, false},
      Column{"name", TypeId::kVarchar, 0, false},
      Column{"default_value", TypeId::kVarchar, 0, true},   // NULL when there is none
  });
  return schema;
}

const Schema& SysIndexesSchema() {
  // Populated in phase 5, when there are indexes to record. Defined now so the
  // bootstrap creates its heap once and the format never has to change.
  static const Schema schema = BuildOrDie({
      Column{"index_oid", TypeId::kInteger, 0, false},
      Column{"table_oid", TypeId::kInteger, 0, false},
      Column{"root_page_id", TypeId::kInteger, 0, false},
      Column{"is_unique", TypeId::kBoolean, 0, false},
      Column{"is_primary", TypeId::kBoolean, 0, false},
      Column{"name", TypeId::kVarchar, 0, false},
      Column{"key_columns", TypeId::kVarchar, 0, false},  // comma-separated ordinals
  });
  return schema;
}

bool IsSystemTable(std::string_view name) {
  const std::string lower = Lower(name);
  return lower == kSysTablesName || lower == kSysColumnsName || lower == kSysIndexesName;
}

// ---------------------------------------------------------------------------
// Open
// ---------------------------------------------------------------------------
Result<std::unique_ptr<Catalog>> Catalog::Open(BufferPoolManager* pool, DiskManager* disk) {
  SLATE_CHECK(pool != nullptr && disk != nullptr, "catalog needs a pool and a disk manager");
  auto catalog = std::unique_ptr<Catalog>(new Catalog(pool, disk));

  if (disk->header().catalog_root_page_id == kInvalidPageId) {
    SLATE_RETURN_IF_ERROR(catalog->Bootstrap());
  } else {
    SLATE_RETURN_IF_ERROR(catalog->Load());
  }
  return catalog;
}

// ---------------------------------------------------------------------------
// Bootstrap: a brand new database
//
// Not logged: the log is attached afterwards. The header's catalog root is
// published LAST, so a crash partway through leaves a database that is simply
// "not yet bootstrapped" and is bootstrapped again on the next open, at the cost
// of a few unused pages.
// ---------------------------------------------------------------------------
Status Catalog::Bootstrap() {
  struct Spec {
    table_oid_t oid;
    std::string_view name;
    const Schema& schema;
  };
  const Spec specs[] = {
      {kSysTablesOid, kSysTablesName, SysTablesSchema()},
      {kSysColumnsOid, kSysColumnsName, SysColumnsSchema()},
      {kSysIndexesOid, kSysIndexesName, SysIndexesSchema()},
  };

  for (const Spec& spec : specs) {
    SLATE_ASSIGN_OR_RETURN(auto heap, TableHeap::Create(pool_));
    auto info = std::make_unique<TableInfo>();
    info->oid = spec.oid;
    info->name = std::string{spec.name};
    info->schema = spec.schema;
    info->first_page_id = heap.first_page_id();
    info->heap = std::make_unique<TableHeap>(std::move(heap));
    name_index_[Lower(spec.name)] = spec.oid;
    tables_[spec.oid] = std::move(info);
  }

  // Now that the heaps exist, describe them in themselves.
  for (const Spec& spec : specs) {
    TableInfo* info = tables_[spec.oid].get();
    SLATE_RETURN_IF_ERROR(WriteTableRow(spec.oid, spec.name, info->first_page_id, nullptr));
    SLATE_RETURN_IF_ERROR(WriteColumnRows(spec.oid, spec.schema, nullptr));
  }

  next_oid_ = kFirstUserOid;
  disk_->mutable_header().catalog_root_page_id = tables_[kSysTablesOid]->first_page_id;
  SLATE_RETURN_IF_ERROR(pool_->FlushAll());
  return disk_->Checkpoint();  // publishes the root: the commit point
}

// ---------------------------------------------------------------------------
// Load: an existing database
// ---------------------------------------------------------------------------
Status Catalog::Load() {
  const page_id_t root = disk_->header().catalog_root_page_id;

  // Step 1: open slate_tables using the built-in schema. This is the only
  // place a location is taken on faith, and it comes from the header.
  auto sys_tables = std::make_unique<TableHeap>(TableHeap::Open(pool_, root));

  struct Row {
    table_oid_t oid;
    std::string name;
    page_id_t first_page;
  };
  std::vector<Row> rows;
  const Schema& ts = SysTablesSchema();

  auto table_rows = sys_tables->Begin();
  for (auto& it = table_rows; it != sys_tables->End(); ++it) {
    SLATE_ASSIGN_OR_RETURN(const Value oid_v, it.tuple().GetValue(ts, 0));
    SLATE_ASSIGN_OR_RETURN(const Value name_v, it.tuple().GetValue(ts, 1));
    SLATE_ASSIGN_OR_RETURN(const Value page_v, it.tuple().GetValue(ts, 2));
    rows.push_back(Row{static_cast<table_oid_t>(oid_v.AsInteger()),
                       std::string{name_v.AsString()},
                       static_cast<page_id_t>(page_v.AsInteger())});
  }
  SLATE_RETURN_IF_ERROR(table_rows.status());   // a failed scan also stops at End()
  if (rows.empty()) {
    return Status::Corruption("slate_tables is empty; the catalog should describe itself");
  }

  // Step 2: materialise every table. System tables use the built-in schemas;
  // user schemas are read from slate_columns in step 3.
  for (const Row& row : rows) {
    auto info = std::make_unique<TableInfo>();
    info->oid = row.oid;
    info->name = row.name;
    info->first_page_id = row.first_page;
    if (row.oid == kSysTablesOid)       info->schema = SysTablesSchema();
    else if (row.oid == kSysColumnsOid) info->schema = SysColumnsSchema();
    else if (row.oid == kSysIndexesOid) info->schema = SysIndexesSchema();
    info->heap = std::make_unique<TableHeap>(TableHeap::Open(pool_, row.first_page));
    name_index_[Lower(row.name)] = row.oid;
    next_oid_ = std::max<table_oid_t>(next_oid_, row.oid + 1);
    tables_[row.oid] = std::move(info);
  }

  auto columns_it = tables_.find(kSysColumnsOid);
  if (columns_it == tables_.end()) {
    return Status::Corruption("slate_columns is missing from the catalog");
  }

  // Step 3: rebuild user schemas. Columns are gathered per table then sorted by
  // ordinal, because heap order is arbitrary and column order is not.
  const Schema& cs = SysColumnsSchema();
  std::unordered_map<table_oid_t, std::vector<std::pair<int32_t, Column>>> gathered;

  TableHeap* columns_heap = columns_it->second->heap.get();
  auto column_rows = columns_heap->Begin();
  for (auto& it = column_rows; it != columns_heap->End(); ++it) {
    SLATE_ASSIGN_OR_RETURN(const Value oid_v, it.tuple().GetValue(cs, 0));
    const auto oid = static_cast<table_oid_t>(oid_v.AsInteger());
    if (oid == kSysTablesOid || oid == kSysColumnsOid || oid == kSysIndexesOid) {
      continue;  // built-in schemas win; these rows exist only to be queryable
    }
    SLATE_ASSIGN_OR_RETURN(const Value ordinal_v, it.tuple().GetValue(cs, 1));
    SLATE_ASSIGN_OR_RETURN(const Value type_v, it.tuple().GetValue(cs, 2));
    SLATE_ASSIGN_OR_RETURN(const Value len_v, it.tuple().GetValue(cs, 3));
    SLATE_ASSIGN_OR_RETURN(const Value nullable_v, it.tuple().GetValue(cs, 4));
    SLATE_ASSIGN_OR_RETURN(const Value name_v, it.tuple().GetValue(cs, 5));
    SLATE_ASSIGN_OR_RETURN(const Value default_v, it.tuple().GetValue(cs, 6));

    const auto raw_type = static_cast<uint8_t>(type_v.AsInteger());
    if (raw_type == 0 || raw_type > static_cast<uint8_t>(TypeId::kBlob)) {
      return Status::Corruption("slate_columns holds unknown type id " +
                                std::to_string(raw_type));
    }
    Column col;
    col.name = std::string{name_v.AsString()};
    col.type = static_cast<TypeId>(raw_type);
    col.max_length = static_cast<uint32_t>(len_v.AsInteger());
    col.nullable = nullable_v.AsBoolean();
    if (!default_v.IsNull()) col.default_text = std::string{default_v.AsString()};
    gathered[oid].emplace_back(ordinal_v.AsInteger(), std::move(col));
  }

  SLATE_RETURN_IF_ERROR(column_rows.status());

  for (auto& [oid, columns] : gathered) {
    auto table = tables_.find(oid);
    if (table == tables_.end()) {
      return Status::Corruption("slate_columns references unknown table oid " +
                                std::to_string(oid));
    }
    std::sort(columns.begin(), columns.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<Column> ordered;
    ordered.reserve(columns.size());
    for (auto& [ordinal, col] : columns) ordered.push_back(std::move(col));

    SLATE_ASSIGN_OR_RETURN(Schema schema, Schema::Create(std::move(ordered)));
    table->second->schema = std::move(schema);
  }

  SLATE_RETURN_IF_ERROR(LoadIndexes());

  // Any non-system table with no columns means slate_columns lost rows.
  for (const auto& [oid, info] : tables_) {
    if (oid >= kFirstUserOid && info->schema.column_count() == 0) {
      return Status::Corruption("table '" + info->name + "' has no columns in slate_columns");
    }
  }
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// Row writers
// ---------------------------------------------------------------------------
Status Catalog::WriteTableRow(table_oid_t oid, std::string_view name, page_id_t first_page,
                              TxnContext* txn) {
  const std::vector<Value> values = {Value::Integer(static_cast<int32_t>(oid)),
                                     Value::Varchar(name),
                                     Value::Integer(static_cast<int32_t>(first_page))};
  SLATE_ASSIGN_OR_RETURN(Tuple tuple, Tuple::Build(SysTablesSchema(), values));
  SLATE_ASSIGN_OR_RETURN(const RID rid,
                         tables_[kSysTablesOid]->heap->InsertTuple(tuple, txn));
  (void)rid;
  return Status::Ok();
}

Status Catalog::WriteColumnRows(table_oid_t oid, const Schema& schema, TxnContext* txn) {
  TableHeap* heap = tables_[kSysColumnsOid]->heap.get();
  const auto n = static_cast<column_id_t>(schema.column_count());
  for (column_id_t i = 0; i < n; ++i) {
    const Column& col = schema.column(i);
    const std::vector<Value> values = {
        Value::Integer(static_cast<int32_t>(oid)),
        Value::Integer(static_cast<int32_t>(i)),
        Value::Integer(static_cast<int32_t>(col.type)),
        Value::Integer(static_cast<int32_t>(col.max_length)),
        Value::Boolean(col.nullable),
        Value::Varchar(col.name),
        col.default_text.has_value() ? Value::Varchar(*col.default_text)
                                     : Value::Null(TypeId::kVarchar),
    };
    SLATE_ASSIGN_OR_RETURN(Tuple tuple, Tuple::Build(SysColumnsSchema(), values));
    SLATE_ASSIGN_OR_RETURN(const RID rid, heap->InsertTuple(tuple, txn));
    (void)rid;
  }
  return Status::Ok();
}

// Null until AttachLog runs, which is deliberate: the bootstrap writes the
// system tables before a log exists, and those writes are made durable by the
// checkpoint that publishes the catalog root instead.
TxnContext* Catalog::CatalogTxn() {
  return log_ != nullptr ? &catalog_txn_ : nullptr;
}

Status Catalog::WriteIndexRow(const IndexInfo& info, TxnContext* txn) {
  std::string key_columns;
  for (size_t i = 0; i < info.key_columns.size(); ++i) {
    if (i > 0) key_columns += ',';
    key_columns += std::to_string(info.key_columns[i]);
  }
  const std::vector<Value> values = {
      Value::Integer(static_cast<int32_t>(info.oid)),
      Value::Integer(static_cast<int32_t>(info.table_oid)),
      Value::Integer(static_cast<int32_t>(info.root_page_id)),
      Value::Boolean(info.is_unique),
      Value::Boolean(info.is_primary),
      Value::Varchar(info.name),
      Value::Varchar(key_columns),
  };
  SLATE_ASSIGN_OR_RETURN(Tuple tuple, Tuple::Build(SysIndexesSchema(), values));
  SLATE_ASSIGN_OR_RETURN(const RID rid, tables_[kSysIndexesOid]->heap->InsertTuple(tuple, txn));
  (void)rid;
  return Status::Ok();
}

Status Catalog::LoadIndexes() {
  auto sys = tables_.find(kSysIndexesOid);
  if (sys == tables_.end()) return Status::Ok();

  const Schema& is = SysIndexesSchema();
  TableHeap* heap = sys->second->heap.get();
  auto it = heap->Begin();
  for (; it != heap->End(); ++it) {
    auto info = std::make_unique<IndexInfo>();
    SLATE_ASSIGN_OR_RETURN(const Value oid_v, it.tuple().GetValue(is, 0));
    SLATE_ASSIGN_OR_RETURN(const Value table_v, it.tuple().GetValue(is, 1));
    SLATE_ASSIGN_OR_RETURN(const Value root_v, it.tuple().GetValue(is, 2));
    SLATE_ASSIGN_OR_RETURN(const Value unique_v, it.tuple().GetValue(is, 3));
    SLATE_ASSIGN_OR_RETURN(const Value primary_v, it.tuple().GetValue(is, 4));
    SLATE_ASSIGN_OR_RETURN(const Value name_v, it.tuple().GetValue(is, 5));
    SLATE_ASSIGN_OR_RETURN(const Value cols_v, it.tuple().GetValue(is, 6));

    info->oid = static_cast<index_oid_t>(oid_v.AsInteger());
    info->table_oid = static_cast<table_oid_t>(table_v.AsInteger());
    info->root_page_id = static_cast<page_id_t>(root_v.AsInteger());
    info->is_unique = unique_v.AsBoolean();
    info->is_primary = primary_v.AsBoolean();
    info->name = std::string{name_v.AsString()};

    const std::string_view cols = cols_v.AsString();
    size_t pos = 0;
    while (pos < cols.size()) {
      const size_t comma = cols.find(',', pos);
      const std::string_view field =
          cols.substr(pos, comma == std::string_view::npos ? std::string_view::npos : comma - pos);
      if (!field.empty()) {
        info->key_columns.push_back(static_cast<column_id_t>(std::stoul(std::string{field})));
      }
      if (comma == std::string_view::npos) break;
      pos = comma + 1;
    }

    next_index_oid_ = std::max<index_oid_t>(next_index_oid_, info->oid + 1);
    index_name_index_[Lower(info->name)] = info->oid;
    indexes_[info->oid] = std::move(info);
  }
  return it.status();
}

Result<IndexInfo*> Catalog::CreateIndex(std::string_view name, table_oid_t table,
                                        page_id_t root_page_id,
                                        std::vector<column_id_t> key_columns, bool is_unique,
                                        bool is_primary, TxnContext* txn) {
  if (name.empty()) return Status::InvalidArgument("index name cannot be empty");
  if (key_columns.empty()) return Status::InvalidArgument("an index needs at least one key column");

  std::unique_lock lock(latch_);
  if (tables_.find(table) == tables_.end()) {
    return Status::NotFound("no table with oid " + std::to_string(table));
  }
  if (index_name_index_.count(Lower(name)) != 0) {
    return Status::AlreadyExists("index '" + std::string{name} + "' already exists");
  }

  auto info = std::make_unique<IndexInfo>();
  info->oid = next_index_oid_++;
  info->table_oid = table;
  info->name = std::string{name};
  info->root_page_id = root_page_id;
  info->is_unique = is_unique;
  info->is_primary = is_primary;
  info->key_columns = std::move(key_columns);

  IndexInfo* raw = info.get();
  index_name_index_[Lower(name)] = raw->oid;
  indexes_[raw->oid] = std::move(info);

  if (Status s = WriteIndexRow(*raw, txn != nullptr ? txn : CatalogTxn()); !s.ok()) {
    indexes_.erase(raw->oid);
    index_name_index_.erase(Lower(name));
    return s;
  }
  version_.fetch_add(1, std::memory_order_release);
  return raw;
}

void Catalog::AttachLog(LogManager* log) {
  std::unique_lock lock(latch_);
  log_ = log;
  for (auto& [oid, info] : tables_) {
    if (info->heap) info->heap->set_log(log);
  }
}

IndexInfo* Catalog::GetIndex(std::string_view name) {
  std::shared_lock lock(latch_);
  auto it = index_name_index_.find(Lower(name));
  if (it == index_name_index_.end()) return nullptr;
  auto found = indexes_.find(it->second);
  return found == indexes_.end() ? nullptr : found->second.get();
}

IndexInfo* Catalog::GetIndex(index_oid_t oid) {
  std::shared_lock lock(latch_);
  auto found = indexes_.find(oid);
  return found == indexes_.end() ? nullptr : found->second.get();
}

std::vector<IndexInfo*> Catalog::GetTableIndexes(table_oid_t table) {
  std::shared_lock lock(latch_);
  std::vector<IndexInfo*> out;
  for (const auto& [oid, info] : indexes_) {
    if (info->table_oid == table) out.push_back(info.get());
  }
  return out;
}

Status Catalog::DeleteRows(table_oid_t system, column_id_t key, uint32_t oid, TxnContext* txn) {
  // Collect first, delete second: mutating a heap while scanning it is asking
  // for trouble, and the row counts here are tiny.
  const TableInfo& table = *tables_[system];
  std::vector<RID> victims;
  auto it = table.heap->Begin();
  for (; it != table.heap->End(); ++it) {
    SLATE_ASSIGN_OR_RETURN(const Value value, it.tuple().GetValue(table.schema, key));
    if (static_cast<uint32_t>(value.AsInteger()) == oid) victims.push_back(it.rid());
  }
  SLATE_RETURN_IF_ERROR(it.status());
  for (const RID& rid : victims) SLATE_RETURN_IF_ERROR(table.heap->DeleteTuple(rid, txn));
  return Status::Ok();
}

Status Catalog::DropIndexLocked(index_oid_t oid, TxnContext* txn) {
  auto found = indexes_.find(oid);
  SLATE_CHECK(found != indexes_.end(), "dropping an index the catalog does not hold");
  SLATE_RETURN_IF_ERROR(DeleteRows(kSysIndexesOid, 0, oid, txn));
  index_name_index_.erase(Lower(found->second->name));
  indexes_.erase(found);
  return Status::Ok();
}

Status Catalog::DropIndex(std::string_view name, TxnContext* txn) {
  std::unique_lock lock(latch_);
  auto found = index_name_index_.find(Lower(name));
  if (found == index_name_index_.end()) {
    return Status::NotFound("no such index: " + std::string{name});
  }
  SLATE_RETURN_IF_ERROR(DropIndexLocked(found->second, txn != nullptr ? txn : CatalogTxn()));
  version_.fetch_add(1, std::memory_order_release);
  return Status::Ok();
}

Status Catalog::Reload() {
  std::unique_lock lock(latch_);
  name_index_.clear();
  tables_.clear();
  index_name_index_.clear();
  indexes_.clear();
  SLATE_RETURN_IF_ERROR(Load());
  for (auto& [oid, info] : tables_) info->heap->set_log(log_);
  version_.fetch_add(1, std::memory_order_release);
  return Status::Ok();
}

Status Catalog::FreeTablePages(page_id_t first_page) {
  // Walk the chain collecting ids before freeing any, since reading a page's
  // next pointer after freeing it would be reading a free-list node.
  std::vector<page_id_t> pages;
  page_id_t cursor = first_page;
  while (cursor != kInvalidPageId) {
    SLATE_ASSIGN_OR_RETURN(auto guard, pool_->FetchPageRead(cursor, AccessType::kScan));
    pages.push_back(cursor);
    cursor = ConstSlottedPage{guard.data()}.next_page();
  }
  for (const page_id_t page : pages) SLATE_RETURN_IF_ERROR(pool_->DeletePage(page));
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// DDL
// ---------------------------------------------------------------------------
Result<TableInfo*> Catalog::CreateTable(std::string_view name, const Schema& schema,
                                        TxnContext* txn) {
  if (name.empty()) return Status::InvalidArgument("table name cannot be empty");
  if (schema.column_count() == 0) {
    return Status::InvalidArgument("a table needs at least one column");
  }
  if (IsSystemTable(name)) {
    return Status::InvalidArgument("'" + std::string{name} + "' is a reserved system table");
  }

  std::unique_lock lock(latch_);
  if (name_index_.count(Lower(name)) != 0) {
    return Status::AlreadyExists("table '" + std::string{name} + "' already exists");
  }

  if (txn == nullptr) txn = CatalogTxn();
  SLATE_ASSIGN_OR_RETURN(auto heap, TableHeap::Create(pool_, log_, txn));
  const table_oid_t oid = next_oid_++;

  auto info = std::make_unique<TableInfo>();
  info->oid = oid;
  info->name = std::string{name};
  info->schema = schema;
  info->first_page_id = heap.first_page_id();
  info->heap = std::make_unique<TableHeap>(std::move(heap));

  TableInfo* raw = info.get();
  name_index_[Lower(name)] = oid;
  tables_[oid] = std::move(info);

  // Publish to the system tables. A failure here leaves the in-memory catalog
  // ahead of the persisted one, so it is undone rather than left inconsistent.
  if (Status s = WriteTableRow(oid, name, raw->first_page_id, txn); !s.ok()) {
    tables_.erase(oid);
    name_index_.erase(Lower(name));
    return s;
  }
  if (Status s = WriteColumnRows(oid, schema, txn); !s.ok()) {
    (void)DeleteRows(kSysTablesOid, 0, oid, txn);
    (void)DeleteRows(kSysColumnsOid, 0, oid, txn);
    tables_.erase(oid);
    name_index_.erase(Lower(name));
    return s;
  }

  version_.fetch_add(1, std::memory_order_release);
  return raw;
}

Status Catalog::RenameTable(table_oid_t oid, std::string_view name, TxnContext* txn) {
  if (name.empty()) return Status::InvalidArgument("table name cannot be empty");
  if (IsSystemTable(name)) {
    return Status::InvalidArgument("'" + std::string{name} + "' is a reserved system table");
  }
  std::unique_lock lock(latch_);
  auto table = tables_.find(oid);
  if (table == tables_.end() || IsSystemTable(table->second->name)) {
    return Status::InvalidArgument("cannot rename that table");
  }
  const auto taken = name_index_.find(Lower(name));
  if (taken != name_index_.end() && taken->second != oid) {
    return Status::AlreadyExists("table '" + std::string{name} + "' already exists");
  }
  if (txn == nullptr) txn = CatalogTxn();
  SLATE_RETURN_IF_ERROR(DeleteRows(kSysTablesOid, 0, oid, txn));
  SLATE_RETURN_IF_ERROR(WriteTableRow(oid, name, table->second->first_page_id, txn));
  name_index_.erase(Lower(table->second->name));
  table->second->name = std::string{name};
  name_index_[Lower(name)] = oid;
  version_.fetch_add(1, std::memory_order_release);
  return Status::Ok();
}

Status Catalog::RenameColumns(table_oid_t oid, const Schema& schema, TxnContext* txn) {
  std::unique_lock lock(latch_);
  auto table = tables_.find(oid);
  if (table == tables_.end() || IsSystemTable(table->second->name) ||
      schema.column_count() != table->second->schema.column_count()) {
    return Status::InvalidArgument("cannot rename the columns of that table");
  }
  if (txn == nullptr) txn = CatalogTxn();
  SLATE_RETURN_IF_ERROR(DeleteRows(kSysColumnsOid, 0, oid, txn));
  SLATE_RETURN_IF_ERROR(WriteColumnRows(oid, schema, txn));
  table->second->schema = schema;
  version_.fetch_add(1, std::memory_order_release);
  return Status::Ok();
}

Status Catalog::DropTable(std::string_view name, TxnContext* txn) {
  if (IsSystemTable(name)) {
    return Status::InvalidArgument("cannot drop system table '" + std::string{name} + "'");
  }
  std::unique_lock lock(latch_);

  auto indexed = name_index_.find(Lower(name));
  if (indexed == name_index_.end()) {
    return Status::NotFound("no such table: " + std::string{name});
  }
  const table_oid_t oid = indexed->second;
  auto table = tables_.find(oid);
  SLATE_CHECK(table != tables_.end(), "name index and table map disagree");

  const page_id_t first_page = table->second->first_page_id;

  const bool permanent = txn == nullptr;
  if (permanent) txn = CatalogTxn();

  std::vector<index_oid_t> doomed;
  for (const auto& [index_oid, info] : indexes_) {
    if (info->table_oid == oid) doomed.push_back(index_oid);
  }
  for (const index_oid_t index : doomed) SLATE_RETURN_IF_ERROR(DropIndexLocked(index, txn));
  SLATE_RETURN_IF_ERROR(DeleteRows(kSysTablesOid, 0, oid, txn));
  SLATE_RETURN_IF_ERROR(DeleteRows(kSysColumnsOid, 0, oid, txn));
  table->second->heap.reset();
  tables_.erase(table);
  name_index_.erase(indexed);
  if (permanent) SLATE_RETURN_IF_ERROR(FreeTablePages(first_page));

  version_.fetch_add(1, std::memory_order_release);
  return Status::Ok();
}

// ---------------------------------------------------------------------------
// Lookup
// ---------------------------------------------------------------------------
TableInfo* Catalog::FindLocked(std::string_view name) const {
  auto it = name_index_.find(Lower(name));
  if (it == name_index_.end()) return nullptr;
  auto table = tables_.find(it->second);
  return table == tables_.end() ? nullptr : table->second.get();
}

TableInfo* Catalog::GetTable(std::string_view name) {
  std::shared_lock lock(latch_);
  return FindLocked(name);
}

TableInfo* Catalog::GetTable(table_oid_t oid) {
  std::shared_lock lock(latch_);
  auto it = tables_.find(oid);
  return it == tables_.end() ? nullptr : it->second.get();
}

std::vector<std::string> Catalog::TableNames() const {
  std::shared_lock lock(latch_);
  std::vector<std::string> names;
  names.reserve(tables_.size());
  for (const auto& [oid, info] : tables_) names.push_back(info->name);
  std::sort(names.begin(), names.end());
  return names;
}

size_t Catalog::table_count() const {
  std::shared_lock lock(latch_);
  return tables_.size();
}

Status Catalog::Checkpoint() {
  SLATE_RETURN_IF_ERROR(pool_->FlushAll());
  return disk_->Checkpoint();
}

}  // namespace slate
