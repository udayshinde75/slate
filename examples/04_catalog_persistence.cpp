// Two processes, one file. Run with "write" then with "read".
//
//   ./catalog_demo write /tmp/demo.slate
//   ./catalog_demo read  /tmp/demo.slate
//
// The second invocation knows nothing except the path. Everything it prints was
// reconstructed from the file: one header field points at slate_tables, which
// describes itself and every other table.
#include "catalog/catalog.h"
#include "common/macros.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace slate;

namespace {

struct Stack {
  std::unique_ptr<DiskManager> disk;
  std::unique_ptr<BufferPoolManager> pool;
  std::unique_ptr<Catalog> catalog;

  static Result<Stack> Open(const std::string& path) {
    Stack s;
    SLATE_ASSIGN_OR_RETURN(s.disk, DiskManager::Open(path));
    BufferPoolOptions o;
    o.pool_bytes = 64 * kPageSize;
    SLATE_ASSIGN_OR_RETURN(s.pool, BufferPoolManager::Create(s.disk.get(), o));
    SLATE_ASSIGN_OR_RETURN(s.catalog, Catalog::Open(s.pool.get(), s.disk.get()));
    return s;
  }
  void Close() {
    (void)catalog->Checkpoint();
    catalog.reset();
    pool.reset();
    (void)disk->Close();
  }
};

int Write(const std::string& path) {
  auto stack = Stack::Open(path);
  if (!stack.ok()) { std::printf("open failed: %s\n", stack.status().ToString().c_str()); return 1; }

  const Schema employees = Schema::Create({
      Column{"id", TypeId::kBigInt, 0, false},
      Column{"name", TypeId::kVarchar, 128, false},
      Column{"department", TypeId::kVarchar, 64, true},
      Column{"salary", TypeId::kDouble, 0, true},
      Column{"hired", TypeId::kDate, 0, false},
  }).value();

  auto info = stack.value().catalog->CreateTable("employees", employees);
  if (!info.ok()) { std::printf("create failed: %s\n", info.status().ToString().c_str()); return 1; }

  struct Row { int64_t id; const char* name; const char* dept; double salary; int32_t hired; };
  const Row rows[] = {
      {1, "Ada Lovelace", "Research", 185000.0, 19000},
      {2, "Grace Hopper", "Compilers", 192500.0, 18250},
      {3, "Edgar Codd", "Databases", 178000.0, 17800},
      {4, "Jim Gray", "Transactions", 205000.0, 18900},
  };
  for (const Row& r : rows) {
    const std::vector<Value> values = {Value::BigInt(r.id), Value::Varchar(r.name),
                                       Value::Varchar(r.dept), Value::Double(r.salary),
                                       Value::Date(r.hired)};
    auto tuple = Tuple::Build(info.value()->schema, values).value();
    if (!info.value()->heap->InsertTuple(tuple).ok()) { std::printf("insert failed\n"); return 1; }
  }

  std::printf("wrote %zu rows into 'employees'\n", sizeof(rows) / sizeof(rows[0]));
  std::printf("schema declared here, in this process, and now discarded.\n");
  stack.value().Close();
  return 0;
}

int Read(const std::string& path) {
  auto stack = Stack::Open(path);
  if (!stack.ok()) { std::printf("open failed: %s\n", stack.status().ToString().c_str()); return 1; }
  Catalog* catalog = stack.value().catalog.get();

  std::printf("tables discovered in the file:\n");
  for (const std::string& name : catalog->TableNames()) {
    TableInfo* info = catalog->GetTable(name);
    std::printf("  %-16s oid=%-4u first_page=%-4u %s\n", info->name.c_str(), info->oid,
                info->first_page_id, info->schema.ToString().c_str());
  }

  TableInfo* employees = catalog->GetTable("employees");
  if (employees == nullptr) { std::printf("\n'employees' not found!\n"); return 1; }

  std::printf("\nrows in 'employees', decoded using the recovered schema:\n");
  const Schema& s = employees->schema;
  for (auto it = employees->heap->Begin(); it != employees->heap->End(); ++it) {
    if (!it.status().ok()) { std::printf("scan error: %s\n", it.status().ToString().c_str()); return 1; }
    std::printf("  %s\n", it.tuple().ToString(s).c_str());
  }
  stack.value().Close();
  return 0;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) { std::printf("usage: %s write|read <path>\n", argv[0]); return 1; }
  const std::string mode = argv[1];
  if (mode == "write") return Write(argv[2]);
  if (mode == "read") return Read(argv[2]);
  std::printf("unknown mode: %s\n", mode.c_str());
  return 1;
}
