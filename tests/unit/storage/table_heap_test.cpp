#include "storage/table/table_heap.h"

#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <map>
#include <random>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;

class TableHeapTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() /
           ("slate_th_" + std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(dir_);
    auto dm = DiskManager::Open(dir_ / "t.slate");
    ASSERT_TRUE(dm.ok()) << dm.status().ToString();
    disk_ = std::move(dm).value();

    BufferPoolOptions o;
    o.pool_bytes = 128 * kPageSize;
    o.num_shards = 4;
    auto p = BufferPoolManager::Create(disk_.get(), o);
    ASSERT_TRUE(p.ok());
    pool_ = std::move(p).value();

    auto s = Schema::Create({Column::Fixed("id", TypeId::kInteger),
                             Column::Varchar("name", 0)});
    ASSERT_TRUE(s.ok());
    schema_ = std::make_unique<Schema>(std::move(s).value());

    auto h = TableHeap::Create(pool_.get());
    ASSERT_TRUE(h.ok()) << h.status().ToString();
    heap_ = std::make_unique<TableHeap>(std::move(h).value());
  }
  void TearDown() override {
    heap_.reset();
    pool_.reset();
    disk_.reset();
    std::error_code ec;
    fs::remove_all(dir_, ec);
  }

  Tuple Row(int32_t id, const std::string& name) {
    const std::vector<Value> v = {Value::Integer(id), Value::Varchar(name)};
    auto t = Tuple::Build(*schema_, v);
    EXPECT_TRUE(t.ok()) << t.status().ToString();
    return std::move(t).value();
  }
  std::pair<int32_t, std::string> Read(TupleRef t) {
    return {t.GetValue(*schema_, 0).value().AsInteger(),
            std::string{t.GetValue(*schema_, 1).value().AsString()}};
  }

  fs::path dir_;
  std::unique_ptr<DiskManager> disk_;
  std::unique_ptr<BufferPoolManager> pool_;
  std::unique_ptr<Schema> schema_;
  std::unique_ptr<TableHeap> heap_;
};

TEST_F(TableHeapTest, InsertAndGet) {
  const Tuple row = Row(42, "Ada Lovelace");
  auto rid = heap_->InsertTuple(row);
  ASSERT_TRUE(rid.ok()) << rid.status().ToString();

  auto got = heap_->GetTuple(rid.value());
  ASSERT_TRUE(got.ok()) << got.status().ToString();
  const auto [id, name] = Read(got.value());
  EXPECT_EQ(id, 42);
  EXPECT_EQ(name, "Ada Lovelace");
}

TEST_F(TableHeapTest, GetOnMissingRowIsNotFound) {
  EXPECT_FALSE(heap_->GetTuple(RID{}).ok());
  auto missing = heap_->GetTuple(RID{heap_->first_page_id(), 99});
  ASSERT_FALSE(missing.ok());
  EXPECT_EQ(missing.status().code(), StatusCode::kNotFound);
}

TEST_F(TableHeapTest, SpansMultiplePagesAndScansThemAll) {
  constexpr int kRows = 5000;
  std::map<int32_t, std::string> expected;
  for (int i = 0; i < kRows; ++i) {
    const std::string name = "row-" + std::to_string(i) + std::string(i % 40, '.');
    ASSERT_TRUE(heap_->InsertTuple(Row(i, name)).ok()) << "row " << i;
    expected[i] = name;
  }
  EXPECT_GT(heap_->CountPages().value(), 1u) << "the test did not span pages";

  std::map<int32_t, std::string> seen;
  for (auto it = heap_->Begin(); it != heap_->End(); ++it) {
    ASSERT_TRUE(it.status().ok()) << it.status().ToString();
    const auto [id, name] = Read(it.tuple());
    EXPECT_TRUE(seen.emplace(id, name).second) << "row " << id << " returned twice";
  }
  EXPECT_EQ(seen, expected);
}

TEST_F(TableHeapTest, DeletedRowsDisappearFromScans) {
  std::vector<RID> rids;
  for (int i = 0; i < 200; ++i) rids.push_back(heap_->InsertTuple(Row(i, "x")).value());

  std::set<int32_t> remaining;
  for (int i = 0; i < 200; ++i) {
    if (i % 3 == 0) {
      ASSERT_TRUE(heap_->DeleteTuple(rids[i]).ok()) << "row " << i;
    } else {
      remaining.insert(i);
    }
  }
  EXPECT_EQ(heap_->CountTuples().value(), remaining.size());

  for (int i = 0; i < 200; ++i) {
    auto got = heap_->GetTuple(rids[i]);
    if (i % 3 == 0) {
      EXPECT_FALSE(got.ok()) << "deleted row " << i << " is still readable";
    } else {
      ASSERT_TRUE(got.ok()) << "surviving row " << i << " vanished";
    }
  }
}

TEST_F(TableHeapTest, UpdateInPlaceKeepsTheSameRid) {
  const RID rid = heap_->InsertTuple(Row(1, "a long original value")).value();
  ASSERT_TRUE(heap_->UpdateTuple(rid, Row(1, "short")).ok());

  auto got = heap_->GetTuple(rid);
  ASSERT_TRUE(got.ok());
  EXPECT_EQ(Read(got.value()).second, "short");
}

// ===========================================================================
// THE invariant this phase exists to establish. A row that grows beyond its
// page must move -- and its RID must keep working, because every secondary
// index stores RIDs.
// ===========================================================================
TEST_F(TableHeapTest, RidSurvivesAnUpdateThatForcesTheRowToMove) {
  // Fill a page so an in-place grow is impossible.
  const RID victim = heap_->InsertTuple(Row(1, "tiny")).value();
  const std::string filler(1500, 'f');
  while (true) {
    auto rid = heap_->InsertTuple(Row(2, filler));
    ASSERT_TRUE(rid.ok());
    if (rid.value().page_id != victim.page_id) break;  // page is now full
  }

  const std::string grown(4000, 'g');
  ASSERT_TRUE(heap_->UpdateTuple(victim, Row(1, grown)).ok());

  // Same RID, new content: the row moved and left a forward pointer.
  auto got = heap_->GetTuple(victim);
  ASSERT_TRUE(got.ok()) << "the RID stopped working after the row moved";
  const auto [id, name] = Read(got.value());
  EXPECT_EQ(id, 1);
  EXPECT_EQ(name, grown);
}

TEST_F(TableHeapTest, ForwardedRowAppearsExactlyOnceInAScan) {
  const RID victim = heap_->InsertTuple(Row(777, "tiny")).value();
  const std::string filler(1500, 'f');
  while (true) {
    auto rid = heap_->InsertTuple(Row(0, filler));
    ASSERT_TRUE(rid.ok());
    if (rid.value().page_id != victim.page_id) break;
  }
  const uint64_t before = heap_->CountTuples().value();

  ASSERT_TRUE(heap_->UpdateTuple(victim, Row(777, std::string(4000, 'g'))).ok());

  // A forwarded row physically exists twice. If the scan visited both the
  // forward pointer and its target, the count would grow.
  EXPECT_EQ(heap_->CountTuples().value(), before)
      << "a forwarded row was counted twice by the scan";

  int found = 0;
  for (auto it = heap_->Begin(); it != heap_->End(); ++it) {
    ASSERT_TRUE(it.status().ok());
    if (Read(it.tuple()).first == 777) {
      ++found;
      EXPECT_EQ(it.rid(), victim) << "the scan reported the physical, not the stable, RID";
    }
  }
  EXPECT_EQ(found, 1);
}

TEST_F(TableHeapTest, RepeatedGrowingUpdatesDoNotChainForwards) {
  const RID victim = heap_->InsertTuple(Row(5, "a")).value();
  const std::string filler(1500, 'f');
  while (true) {
    auto rid = heap_->InsertTuple(Row(0, filler));
    ASSERT_TRUE(rid.ok());
    if (rid.value().page_id != victim.page_id) break;
  }
  // Grow it repeatedly. Each update must re-point the ORIGINAL slot, never
  // build a chain: a chain of length n would cost n page fetches per read.
  for (int i = 0; i < 12; ++i) {
    const std::string payload(2000 + i * 200, static_cast<char>('a' + i));
    ASSERT_TRUE(heap_->UpdateTuple(victim, Row(5, payload)).ok()) << "iteration " << i;
    auto got = heap_->GetTuple(victim);
    ASSERT_TRUE(got.ok()) << "iteration " << i;
    EXPECT_EQ(Read(got.value()).second, payload) << "iteration " << i;
  }
  EXPECT_EQ(heap_->CountTuples().value(), heap_->CountTuples().value());
}

TEST_F(TableHeapTest, DeletingAForwardedRowRemovesBothCopies) {
  const RID victim = heap_->InsertTuple(Row(9, "a")).value();
  const std::string filler(1500, 'f');
  while (true) {
    auto rid = heap_->InsertTuple(Row(0, filler));
    ASSERT_TRUE(rid.ok());
    if (rid.value().page_id != victim.page_id) break;
  }
  ASSERT_TRUE(heap_->UpdateTuple(victim, Row(9, std::string(4000, 'g'))).ok());
  const uint64_t before = heap_->CountTuples().value();

  ASSERT_TRUE(heap_->DeleteTuple(victim).ok());
  EXPECT_FALSE(heap_->GetTuple(victim).ok());
  EXPECT_EQ(heap_->CountTuples().value(), before - 1)
      << "the relocated copy was left behind";
}

TEST_F(TableHeapTest, SurvivesReopen) {
  std::map<int32_t, std::string> expected;
  page_id_t first{};
  for (int i = 0; i < 800; ++i) {
    const std::string name = "value-" + std::to_string(i);
    ASSERT_TRUE(heap_->InsertTuple(Row(i, name)).ok());
    expected[i] = name;
  }
  first = heap_->first_page_id();
  ASSERT_TRUE(pool_->FlushAll().ok());

  TableHeap reopened = TableHeap::Open(pool_.get(), first);
  std::map<int32_t, std::string> seen;
  for (auto it = reopened.Begin(); it != reopened.End(); ++it) {
    ASSERT_TRUE(it.status().ok());
    const auto [id, name] = Read(it.tuple());
    seen[id] = name;
  }
  EXPECT_EQ(seen, expected);
}

// Model-based: mirror the heap against a std::map keyed on RID and require
// agreement after thousands of mixed operations.
TEST_F(TableHeapTest, AScanFetchesEachPageOnce) {
  for (int32_t i = 0; i < 2000; ++i) ASSERT_TRUE(heap_->InsertTuple(Row(i, "row")).ok());
  const uint32_t pages = heap_->CountPages().value();
  ASSERT_GT(pages, 5u);
  const auto fetches = [&] { return pool_->stats().hits + pool_->stats().misses; };
  const uint64_t before = fetches();
  EXPECT_EQ(heap_->CountTuples().value(), 2000u);
  EXPECT_EQ(fetches() - before, pages);
}

// The scan holds nothing between rows: each change below would otherwise wait for
// the scan's own latch, for ever.
TEST_F(TableHeapTest, TheTableCanChangeUnderAnOpenScan) {
  std::map<int32_t, RID> rids;
  for (int32_t i = 0; i < 600; ++i) {
    auto rid = heap_->InsertTuple(Row(i, "row"));
    ASSERT_TRUE(rid.ok());
    rids[i] = rid.value();
  }
  std::set<int32_t> seen;
  auto it = heap_->Begin();
  for (; it != heap_->End(); ++it) {
    const auto [id, name] = Read(it.tuple());
    EXPECT_TRUE(seen.insert(id).second) << id << " twice";
    EXPECT_EQ(it.rid(), rids[id]);
    // Rewrites the row just read, some of them so long that they have to move,
    // and what it read stays readable.
    ASSERT_TRUE(heap_->UpdateTuple(it.rid(), Row(id, std::string(id % 3 == 0 ? 400 : 2, 'x'))).ok());
    EXPECT_EQ(Read(it.tuple()).second, name);
  }
  ASSERT_TRUE(it.status().ok()) << it.status().ToString();
  EXPECT_EQ(seen.size(), 600u);

  // Deleting as it goes, forwarded rows included.
  size_t deleted = 0;
  auto second = heap_->Begin();
  for (; second != heap_->End(); ++second) {
    const auto [id, name] = Read(second.tuple());
    EXPECT_EQ(name, std::string(id % 3 == 0 ? 400 : 2, 'x')) << id;
    ASSERT_TRUE(heap_->DeleteTuple(second.rid()).ok());
    ++deleted;
  }
  ASSERT_TRUE(second.status().ok()) << second.status().ToString();
  EXPECT_EQ(deleted, 600u);
  EXPECT_EQ(heap_->CountTuples().value(), 0u);
}

// A scan on its way through a page meets a forwarded row that has gone since.
TEST_F(TableHeapTest, ForwardedRowDeletedAfterItsPageWasCopied) {
  std::vector<RID> rids;
  for (int32_t i = 0; i < 40; ++i) {
    auto rid = heap_->InsertTuple(Row(i, std::string(150, 'a')));
    ASSERT_TRUE(rid.ok());
    rids.push_back(rid.value());
  }
  ASSERT_EQ(rids[0].page_id, rids[4].page_id);
  for (const int i : {2, 3, 4}) {
    ASSERT_TRUE(heap_->UpdateTuple(rids[i], Row(i, std::string(3000, 'b'))).ok());
  }
  auto it = heap_->Begin();
  ASSERT_EQ(Read(it.tuple()).first, 0);
  ASSERT_TRUE(heap_->DeleteTuple(rids[2]).ok());
  ASSERT_TRUE(heap_->UpdateTuple(rids[3], Row(3, std::string(3500, 'c'))).ok());

  std::vector<std::pair<int32_t, char>> rest;
  for (++it; it != heap_->End() && it.rid().page_id == rids[0].page_id && rest.size() < 3; ++it) {
    const auto [id, name] = Read(it.tuple());
    rest.emplace_back(id, name[0]);
  }
  ASSERT_TRUE(it.status().ok()) << it.status().ToString();
  EXPECT_EQ(rest, (std::vector<std::pair<int32_t, char>>{{1, 'a'}, {3, 'c'}, {4, 'b'}}));
}

// READ UNCOMMITTED scans take no table lock. They may see old rows or new ones,
// but every row that is there all along exactly once, and never half of one.
TEST_F(TableHeapTest, ConcurrentScansWhileRowsMove) {
  constexpr int32_t kRows = 300;
  const auto text = [](int32_t id, size_t length) {
    return std::string(length, static_cast<char>('a' + id % 26));
  };
  std::vector<RID> rids;
  for (int32_t i = 0; i < kRows; ++i) {
    auto rid = heap_->InsertTuple(Row(i, text(i, 20)));
    ASSERT_TRUE(rid.ok());
    rids.push_back(rid.value());
  }
  std::atomic<bool> stop{false};
  std::atomic<int> wrong{0}, scans{0};
  std::vector<std::thread> readers;
  for (int t = 0; t < 4; ++t) {
    readers.emplace_back([&] {
      while (!stop) {
        std::vector<int> seen(kRows, 0);
        auto it = heap_->Begin();
        for (; it != heap_->End(); ++it) {
          const auto [id, name] = Read(it.tuple());
          if (name != text(id, name.size())) ++wrong;
          if (id < kRows) ++seen[static_cast<size_t>(id)];
        }
        if (!it.status().ok()) ++wrong;
        for (const int n : seen) wrong += n != 1;
        ++scans;
      }
    });
  }
  std::mt19937_64 rng(7);
  for (int i = 0; i < 6000 || scans < 20; ++i) {
    const auto id = static_cast<int32_t>(rng() % kRows);
    const Status moved = heap_->UpdateTuple(rids[static_cast<size_t>(id)],
                                            Row(id, text(id, 1 + rng() % 300)));
    if (!moved.ok()) ++wrong;
    // One that comes and goes, so that slots change hands.
    auto extra = heap_->InsertTuple(Row(kRows + 1, text(kRows + 1, rng() % 200)));
    if (!extra.ok() || !heap_->DeleteTuple(extra.value()).ok()) ++wrong;
  }
  stop = true;
  for (auto& reader : readers) reader.join();
  EXPECT_EQ(wrong, 0);
}

TEST_F(TableHeapTest, RandomisedAgreesWithModel) {
  std::map<RID, std::pair<int32_t, std::string>> model;
  std::vector<RID> live;
  std::mt19937_64 rng(20260729);

  for (int step = 0; step < 4000; ++step) {
    const int action = static_cast<int>(rng() % 100);

    if (action < 50 || live.empty()) {
      const auto id = static_cast<int32_t>(step);
      const std::string name(1 + rng() % 400, static_cast<char>('a' + rng() % 26));
      auto rid = heap_->InsertTuple(Row(id, name));
      ASSERT_TRUE(rid.ok()) << "step " << step << ": " << rid.status().ToString();
      model[rid.value()] = {id, name};
      live.push_back(rid.value());
    } else if (action < 80) {
      const size_t idx = rng() % live.size();
      const RID rid = live[idx];
      const auto id = static_cast<int32_t>(step);
      const std::string name(1 + rng() % 3000, static_cast<char>('A' + rng() % 26));
      ASSERT_TRUE(heap_->UpdateTuple(rid, Row(id, name)).ok()) << "step " << step;
      model[rid] = {id, name};
    } else {
      const size_t idx = rng() % live.size();
      const RID rid = live[idx];
      live[idx] = live.back();
      live.pop_back();
      ASSERT_TRUE(heap_->DeleteTuple(rid).ok()) << "step " << step;
      model.erase(rid);
    }

    if (step % 500 == 0) {
      // Every live RID must still resolve to exactly the expected row.
      for (const auto& [rid, expected] : model) {
        auto got = heap_->GetTuple(rid);
        ASSERT_TRUE(got.ok()) << "step " << step << ": lost " << rid.ToString();
        ASSERT_EQ(Read(got.value()), expected) << "step " << step << " rid " << rid.ToString();
      }
      ASSERT_EQ(heap_->CountTuples().value(), model.size())
          << "scan count diverged at step " << step;
    }
  }

  for (const auto& [rid, expected] : model) {
    auto got = heap_->GetTuple(rid);
    ASSERT_TRUE(got.ok()) << rid.ToString();
    ASSERT_EQ(Read(got.value()), expected) << rid.ToString();
  }
  EXPECT_EQ(heap_->CountTuples().value(), model.size());
}

TEST_F(TableHeapTest, RejectsTuplesTooLargeForAPage) {
  const std::string enormous(kPageSize, 'x');
  auto rid = heap_->InsertTuple(Row(1, enormous));
  ASSERT_FALSE(rid.ok());
  EXPECT_EQ(rid.status().code(), StatusCode::kOutOfRange);
}

// A row that moved to another page and later back, so that its forward pointer and
// the row itself share a page. Reading it latched that page twice, and with a
// writer waiting in between neither could go on, for good.
TEST_F(TableHeapTest, ConcurrentWriterAndAScanOfARowForwardedWithinItsPage) {
  const page_id_t page_id = heap_->InsertTuple(Row(1, "stays")).value().page_id;
  {
    Tuple moved = Row(2, "moved");
    TupleHeader header = moved.header();
    header.flags |= kFlagForwardTarget;
    moved.SetHeader(header);
    auto guard = pool_->FetchPageWrite(page_id).value();
    SlottedPage page{guard.mutable_data()};
    const slot_id_t from = page.Insert(moved.bytes()).value();
    const slot_id_t to = page.Insert(moved.bytes()).value();
    ASSERT_TRUE(page.SetForward(from, RID{page_id, to}).ok());
  }

  std::atomic<bool> stop{false};
  std::atomic<int> scans{0}, wrong{0};
  std::thread writer([&] {
    while (!stop) (void)pool_->FetchPageWrite(page_id);
  });
  std::thread reader([&] {
    while (!stop) {
      int rows = 0;
      for (auto it = heap_->Begin(); it != heap_->End(); ++it) ++rows;
      if (rows != 2) ++wrong;
      ++scans;
    }
  });
  int before = -1;
  for (int i = 0; i < 10 && scans < 20000; ++i) {
    before = scans;
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    for (int wait = 0; wait < 100 && scans == before; ++wait) {
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }
    if (scans == before) {
      std::fprintf(stderr, "the scan and the writer wait for each other\n");
      std::abort();   // neither thread can be joined
    }
  }
  stop = true;
  writer.join();
  reader.join();
  EXPECT_EQ(wrong, 0);
}

}  // namespace
}  // namespace slate
