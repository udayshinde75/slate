#include "catalog/catalog.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <random>
#include <string>
#include <thread>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

class CatalogTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_cat_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    db_ = dir_ / "c.slate";
    ASSERT_TRUE(OpenStack());
  }
  void TearDown() override {
    CloseStack();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  bool OpenStack() {
    auto dm = DiskManager::Open(db_);
    if (!dm.ok()) return false;
    disk_ = std::move(dm).value();

    BufferPoolOptions o;
    o.pool_bytes = 256 * kPageSize;
    o.num_shards = 4;
    auto p = BufferPoolManager::Create(disk_.get(), o);
    if (!p.ok()) return false;
    pool_ = std::move(p).value();

    auto c = Catalog::Open(pool_.get(), disk_.get());
    if (!c.ok()) {
      last_error_ = c.status();
      return false;
    }
    catalog_ = std::move(c).value();
    return true;
  }
  void CloseStack() {
    if (catalog_) (void)catalog_->Checkpoint();
    catalog_.reset();
    if (pool_) (void)pool_->FlushAll();
    pool_.reset();
    if (disk_) (void)disk_->Close();
    disk_.reset();
  }
  // Close everything and reopen from the file: the real durability test.
  bool Reopen() {
    CloseStack();
    return OpenStack();
  }

  static Schema TwoColumns() {
    return Schema::Create({Column::Fixed("id", TypeId::kInteger),
                           Column::Varchar("name", 64)})
        .value();
  }

  fs::path dir_, db_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
  std::unique_ptr<Catalog> catalog_;
  Status last_error_;
};

// --- bootstrap -------------------------------------------------------------

// The catalog must describe itself: slate_tables contains a row for
// slate_tables. That self-reference is what makes one header field enough to
// bootstrap everything.
TEST_F(CatalogTest, BootstrapsSelfDescribingSystemTables) {
  EXPECT_EQ(catalog_->table_count(), 3u);
  for (auto name : {kSysTablesName, kSysColumnsName, kSysIndexesName}) {
    TableInfo* info = catalog_->GetTable(name);
    ASSERT_NE(info, nullptr) << name;
    EXPECT_GT(info->schema.column_count(), 0u) << name;
    EXPECT_NE(info->first_page_id, kInvalidPageId) << name;
  }
  EXPECT_NE(disk_->header().catalog_root_page_id, kInvalidPageId);
  EXPECT_EQ(catalog_->GetTable(kSysTablesOid)->first_page_id,
            disk_->header().catalog_root_page_id);

  // slate_tables must contain one row per table, itself included.
  TableInfo* sys = catalog_->GetTable(kSysTablesName);
  EXPECT_EQ(sys->heap->CountTuples().value(), 3u);
}

TEST_F(CatalogTest, SystemTablesAreProtected) {
  EXPECT_FALSE(catalog_->CreateTable(kSysTablesName, TwoColumns()).ok());
  EXPECT_FALSE(catalog_->CreateTable("SLATE_TABLES", TwoColumns()).ok())
      << "protection must be case-insensitive";
  EXPECT_FALSE(catalog_->DropTable(kSysColumnsName).ok());
}

// --- create / lookup -------------------------------------------------------

TEST_F(CatalogTest, CreateAndLookUpATable) {
  auto info = catalog_->CreateTable("users", TwoColumns());
  ASSERT_TRUE(info.ok()) << info.status().ToString();
  EXPECT_GE(info.value()->oid, kFirstUserOid);
  EXPECT_EQ(info.value()->name, "users");
  EXPECT_EQ(info.value()->schema.column_count(), 2u);

  EXPECT_EQ(catalog_->GetTable("users"), info.value());
  EXPECT_EQ(catalog_->GetTable("USERS"), info.value()) << "lookup is case-insensitive";
  EXPECT_EQ(catalog_->GetTable(info.value()->oid), info.value());
  EXPECT_EQ(catalog_->GetTable("nope"), nullptr);
}

TEST_F(CatalogTest, RejectsDuplicatesAndBadDefinitions) {
  ASSERT_TRUE(catalog_->CreateTable("t", TwoColumns()).ok());
  auto again = catalog_->CreateTable("t", TwoColumns());
  ASSERT_FALSE(again.ok());
  EXPECT_EQ(again.status().code(), StatusCode::kAlreadyExists);

  auto cased = catalog_->CreateTable("T", TwoColumns());
  EXPECT_FALSE(cased.ok()) << "duplicate detection must be case-insensitive";
  EXPECT_FALSE(catalog_->CreateTable("", TwoColumns()).ok());
}

TEST_F(CatalogTest, OidsAreUniqueAndMonotonic) {
  std::vector<table_oid_t> oids;
  for (int i = 0; i < 50; ++i) {
    auto info = catalog_->CreateTable("t" + std::to_string(i), TwoColumns());
    ASSERT_TRUE(info.ok());
    oids.push_back(info.value()->oid);
  }
  for (size_t i = 1; i < oids.size(); ++i) EXPECT_GT(oids[i], oids[i - 1]);
}

// --- the point of the phase: durability ------------------------------------

TEST_F(CatalogTest, SchemasSurviveReopen) {
  const Schema rich = Schema::Create({
      Column{"id", TypeId::kBigInt, 0, false},
      Column{"email", TypeId::kVarchar, 320, false},
      Column{"score", TypeId::kDouble, 0, true},
      Column{"active", TypeId::kBoolean, 0, false},
      Column{"created", TypeId::kTimestamp, 0, true},
      Column{"bio", TypeId::kText, 0, true},
  }).value();

  ASSERT_TRUE(catalog_->CreateTable("accounts", rich).ok());
  const table_oid_t oid = catalog_->GetTable("accounts")->oid;

  ASSERT_TRUE(Reopen()) << last_error_.ToString();

  TableInfo* info = catalog_->GetTable("accounts");
  ASSERT_NE(info, nullptr) << "the table vanished across a reopen";
  EXPECT_EQ(info->oid, oid) << "oid was not stable";
  ASSERT_EQ(info->schema.column_count(), rich.column_count());

  for (column_id_t i = 0; i < static_cast<column_id_t>(rich.column_count()); ++i) {
    const Column& want = rich.column(i);
    const Column& got = info->schema.column(i);
    EXPECT_EQ(got.name, want.name) << "column " << i;
    EXPECT_EQ(got.type, want.type) << "column " << i << " (" << want.name << ")";
    EXPECT_EQ(got.max_length, want.max_length) << "column " << i;
    EXPECT_EQ(got.nullable, want.nullable) << "column " << i;
  }
  // Physical layout must be identical, or existing rows decode wrongly.
  EXPECT_EQ(info->schema.fixed_region_size(), rich.fixed_region_size());
  EXPECT_EQ(info->schema.null_bitmap_bytes(), rich.null_bitmap_bytes());
  EXPECT_EQ(info->schema.var_column_count(), rich.var_column_count());
}

TEST_F(CatalogTest, ColumnOrderSurvivesReopen) {
  // Heap order is arbitrary, so slate_columns rows come back in no particular
  // order. Column order is semantic -- it determines physical layout -- so the
  // ordinal must be used to restore it.
  std::vector<Column> columns;
  for (int i = 0; i < 30; ++i) {
    columns.push_back(i % 2 == 0
                          ? Column::Fixed("c" + std::to_string(i), TypeId::kInteger)
                          : Column::Varchar("c" + std::to_string(i), 0));
  }
  const Schema wide = Schema::Create(columns).value();
  ASSERT_TRUE(catalog_->CreateTable("wide", wide).ok());
  ASSERT_TRUE(Reopen()) << last_error_.ToString();

  TableInfo* info = catalog_->GetTable("wide");
  ASSERT_NE(info, nullptr);
  ASSERT_EQ(info->schema.column_count(), 30u);
  for (column_id_t i = 0; i < 30; ++i) {
    EXPECT_EQ(info->schema.column(i).name, "c" + std::to_string(i))
        << "column " << i << " came back out of order";
  }
}

TEST_F(CatalogTest, RowsWrittenThroughTheCatalogSurviveReopen) {
  ASSERT_TRUE(catalog_->CreateTable("people", TwoColumns()).ok());
  {
    TableInfo* info = catalog_->GetTable("people");
    for (int i = 0; i < 500; ++i) {
      const std::string name = "person-" + std::to_string(i);
      const std::vector<Value> v = {Value::Integer(i), Value::Varchar(name)};
      auto t = Tuple::Build(info->schema, v);
      ASSERT_TRUE(t.ok());
      ASSERT_TRUE(info->heap->InsertTuple(t.value()).ok());
    }
  }
  ASSERT_TRUE(Reopen()) << last_error_.ToString();

  TableInfo* info = catalog_->GetTable("people");
  ASSERT_NE(info, nullptr);
  ASSERT_EQ(info->heap->CountTuples().value(), 500u);

  int seen = 0;
  for (auto it = info->heap->Begin(); it != info->heap->End(); ++it) {
    ASSERT_TRUE(it.status().ok());
    auto id = it.tuple().GetValue(info->schema, 0);
    auto name = it.tuple().GetValue(info->schema, 1);
    ASSERT_TRUE(id.ok() && name.ok());
    EXPECT_EQ(name.value().AsString(),
              "person-" + std::to_string(id.value().AsInteger()));
    ++seen;
  }
  EXPECT_EQ(seen, 500);
}

TEST_F(CatalogTest, ManyTablesSurviveReopen) {
  constexpr int kTables = 300;
  for (int i = 0; i < kTables; ++i) {
    ASSERT_TRUE(catalog_->CreateTable("table_" + std::to_string(i), TwoColumns()).ok())
        << "table " << i;
  }
  ASSERT_TRUE(Reopen()) << last_error_.ToString();
  EXPECT_EQ(catalog_->table_count(), kTables + 3);
  for (int i = 0; i < kTables; ++i) {
    EXPECT_NE(catalog_->GetTable("table_" + std::to_string(i)), nullptr) << "table " << i;
  }
}

TEST_F(CatalogTest, AwkwardNamesRoundTrip) {
  const std::vector<std::string> names = {
      "MixedCase", "with_underscores", "trailing123",
      std::string(200, 'x'),         // long
      "unicode_café_日本語",          // multi-byte utf-8
      "quote'inside",
  };
  for (const auto& name : names) {
    ASSERT_TRUE(catalog_->CreateTable(name, TwoColumns()).ok()) << name;
  }
  ASSERT_TRUE(Reopen()) << last_error_.ToString();
  for (const auto& name : names) {
    EXPECT_NE(catalog_->GetTable(name), nullptr) << "lost table: " << name;
  }
}

// --- drop ------------------------------------------------------------------

TEST_F(CatalogTest, DropRemovesTheTableAndReclaimsPages) {
  ASSERT_TRUE(catalog_->CreateTable("temp", TwoColumns()).ok());
  TableInfo* info = catalog_->GetTable("temp");
  ASSERT_NE(info, nullptr);

  // Grow it past one page so reclamation is measurable.
  for (int i = 0; i < 2000; ++i) {
    const std::string payload(50, 'x');
    const std::vector<Value> v = {Value::Integer(i), Value::Varchar(payload)};
    auto t = Tuple::Build(info->schema, v);
    ASSERT_TRUE(t.ok());
    ASSERT_TRUE(info->heap->InsertTuple(t.value()).ok());
  }
  const uint32_t pages = info->heap->CountPages().value();
  ASSERT_GT(pages, 1u);
  const uint64_t free_before = disk_->CountFreeList().value();

  ASSERT_TRUE(catalog_->DropTable("temp").ok());
  EXPECT_EQ(catalog_->GetTable("temp"), nullptr);
  EXPECT_EQ(disk_->CountFreeList().value(), free_before + pages)
      << "dropped pages did not return to the free list";
}

TEST_F(CatalogTest, DropSurvivesReopenAndFreesTheName) {
  ASSERT_TRUE(catalog_->CreateTable("gone", TwoColumns()).ok());
  ASSERT_TRUE(catalog_->CreateTable("stays", TwoColumns()).ok());
  ASSERT_TRUE(catalog_->DropTable("gone").ok());

  ASSERT_TRUE(Reopen()) << last_error_.ToString();
  EXPECT_EQ(catalog_->GetTable("gone"), nullptr) << "a dropped table came back";
  EXPECT_NE(catalog_->GetTable("stays"), nullptr);

  // The name must be reusable, with a fresh schema.
  const Schema different =
      Schema::Create({Column::Fixed("only", TypeId::kBigInt)}).value();
  ASSERT_TRUE(catalog_->CreateTable("gone", different).ok());
  ASSERT_TRUE(Reopen()) << last_error_.ToString();
  TableInfo* recreated = catalog_->GetTable("gone");
  ASSERT_NE(recreated, nullptr);
  EXPECT_EQ(recreated->schema.column_count(), 1u);
  EXPECT_EQ(recreated->schema.column(0).name, "only");
}

TEST_F(CatalogTest, DropUnknownTableIsNotFound) {
  EXPECT_EQ(catalog_->DropTable("absent").code(), StatusCode::kNotFound);
}

TEST_F(CatalogTest, DropDoesNotDisturbNeighbours) {
  for (int i = 0; i < 20; ++i) {
    ASSERT_TRUE(catalog_->CreateTable("t" + std::to_string(i), TwoColumns()).ok());
  }
  for (int i = 0; i < 20; i += 2) {
    ASSERT_TRUE(catalog_->DropTable("t" + std::to_string(i)).ok());
  }
  ASSERT_TRUE(Reopen()) << last_error_.ToString();
  for (int i = 0; i < 20; ++i) {
    const bool expected = (i % 2 == 1);
    EXPECT_EQ(catalog_->GetTable("t" + std::to_string(i)) != nullptr, expected) << "t" << i;
  }
}

// --- plan invalidation -----------------------------------------------------

TEST_F(CatalogTest, VersionAdvancesOnEveryDdl) {
  const uint64_t v0 = catalog_->version();
  ASSERT_TRUE(catalog_->CreateTable("a", TwoColumns()).ok());
  const uint64_t v1 = catalog_->version();
  EXPECT_GT(v1, v0);

  (void)catalog_->GetTable("a");
  EXPECT_EQ(catalog_->version(), v1) << "a read must not invalidate cached plans";

  ASSERT_TRUE(catalog_->DropTable("a").ok());
  EXPECT_GT(catalog_->version(), v1);
}

// --- concurrency -----------------------------------------------------------

TEST_F(CatalogTest, ConcurrentLookupsAreSafe) {
  for (int i = 0; i < 40; ++i) {
    ASSERT_TRUE(catalog_->CreateTable("t" + std::to_string(i), TwoColumns()).ok());
  }
  std::atomic<bool> failed{false};
  std::vector<std::thread> threads;
  for (int t = 0; t < 8; ++t) {
    threads.emplace_back([&, t] {
      std::mt19937_64 rng(static_cast<uint64_t>(t) + 1);
      for (int op = 0; op < 5000 && !failed.load(); ++op) {
        const int i = static_cast<int>(rng() % 40);
        TableInfo* info = catalog_->GetTable("t" + std::to_string(i));
        if (info == nullptr || info->schema.column_count() != 2) failed = true;
        (void)catalog_->version();
      }
    });
  }
  for (auto& th : threads) th.join();
  EXPECT_FALSE(failed.load());
}

TEST_F(CatalogTest, ConcurrentCreatesProduceUniqueOids) {
  std::vector<std::thread> threads;
  std::mutex m;
  std::vector<table_oid_t> oids;
  for (int t = 0; t < 4; ++t) {
    threads.emplace_back([&, t] {
      for (int i = 0; i < 25; ++i) {
        auto info = catalog_->CreateTable("c" + std::to_string(t) + "_" + std::to_string(i),
                                          TwoColumns());
        ASSERT_TRUE(info.ok()) << info.status().ToString();
        std::lock_guard lock(m);
        oids.push_back(info.value()->oid);
      }
    });
  }
  for (auto& th : threads) th.join();

  std::sort(oids.begin(), oids.end());
  EXPECT_EQ(std::adjacent_find(oids.begin(), oids.end()), oids.end())
      << "two tables were given the same oid";
  EXPECT_EQ(oids.size(), 100u);
}

// --- corruption ------------------------------------------------------------

TEST_F(CatalogTest, DetectsACatalogRootPointingAtTheWrongPage) {
  ASSERT_TRUE(catalog_->CreateTable("t", TwoColumns()).ok());
  // slate_indexes is a valid, checksummed, but EMPTY heap. Its page is exactly
  // the kind of plausible-looking wrong answer a corrupted header could carry:
  // it passes every page-level check and only the catalog's own invariant --
  // that slate_tables must describe itself -- catches it.
  const page_id_t decoy = catalog_->GetTable(kSysIndexesName)->first_page_id;
  ASSERT_NE(decoy, disk_->header().catalog_root_page_id);
  CloseStack();
  {
    auto dm = DiskManager::Open(db_);
    ASSERT_TRUE(dm.ok());
    dm.value()->mutable_header().catalog_root_page_id = decoy;
    ASSERT_TRUE(dm.value()->Checkpoint().ok());
    ASSERT_TRUE(dm.value()->Close().ok());
  }
  // Must fail loudly rather than silently presenting an empty database, which
  // a user could then "fix" by recreating their tables over live data.
  EXPECT_FALSE(OpenStack());
  EXPECT_EQ(last_error_.code(), StatusCode::kCorruption) << last_error_.ToString();
}

// ===========================================================================
// Index metadata, and the root pointer in particular.
//
// The root moves when it splits. If that is not written down, reopening finds
// the old root -- now an interior node -- and every lookup silently sees part
// of the index while reporting it as the whole. Wrong answers that look right.
// ===========================================================================
TEST_F(CatalogTest, IndexMetadataSurvivesReopen) {
  ASSERT_TRUE(catalog_->CreateTable("t", TwoColumns()).ok());
  const table_oid_t table = catalog_->GetTable("t")->oid;

  auto index = catalog_->CreateIndex("idx_t_id", table, /*root_page_id=*/42, {0},
                                     /*is_unique=*/true, /*is_primary=*/true);
  ASSERT_TRUE(index.ok()) << index.status().ToString();
  const index_oid_t oid = index.value()->oid;

  ASSERT_TRUE(Reopen()) << last_error_.ToString();
  IndexInfo* recovered = catalog_->GetIndex("idx_t_id");
  ASSERT_NE(recovered, nullptr) << "the index vanished across a reopen";
  EXPECT_EQ(recovered->oid, oid);
  EXPECT_EQ(recovered->table_oid, table);
  EXPECT_EQ(recovered->root_page_id, 42u);
  EXPECT_TRUE(recovered->is_unique);
  EXPECT_TRUE(recovered->is_primary);
  ASSERT_EQ(recovered->key_columns.size(), 1u);
  EXPECT_EQ(recovered->key_columns[0], 0u);
}

TEST_F(CatalogTest, UpdatedRootSurvivesReopen) {
  ASSERT_TRUE(catalog_->CreateTable("t", TwoColumns()).ok());
  const table_oid_t table = catalog_->GetTable("t")->oid;
  auto index = catalog_->CreateIndex("idx", table, /*root_page_id=*/10, {0});
  ASSERT_TRUE(index.ok());
  const index_oid_t oid = index.value()->oid;

  // Several root splits in a row.
  for (page_id_t root : {page_id_t{20}, page_id_t{35}, page_id_t{77}}) {
    ASSERT_TRUE(catalog_->UpdateIndexRoot(oid, root).ok());
    EXPECT_EQ(catalog_->GetIndex("idx")->root_page_id, root);
  }

  ASSERT_TRUE(Reopen()) << last_error_.ToString();
  IndexInfo* recovered = catalog_->GetIndex("idx");
  ASSERT_NE(recovered, nullptr);
  EXPECT_EQ(recovered->root_page_id, 77u)
      << "reopened at a stale root; lookups would see only part of the index";
}

TEST_F(CatalogTest, MultipleIndexesPerTableAreTracked) {
  ASSERT_TRUE(catalog_->CreateTable("t", TwoColumns()).ok());
  const table_oid_t table = catalog_->GetTable("t")->oid;
  ASSERT_TRUE(catalog_->CreateIndex("idx_a", table, 10, {0}).ok());
  ASSERT_TRUE(catalog_->CreateIndex("idx_b", table, 11, {1}).ok());
  EXPECT_EQ(catalog_->GetTableIndexes(table).size(), 2u);

  ASSERT_TRUE(Reopen()) << last_error_.ToString();
  EXPECT_EQ(catalog_->GetTableIndexes(catalog_->GetTable("t")->oid).size(), 2u);
  EXPECT_FALSE(catalog_->CreateIndex("idx_a", catalog_->GetTable("t")->oid, 12, {0}).ok())
      << "duplicate index names must be rejected";
}

}  // namespace
}  // namespace slate
