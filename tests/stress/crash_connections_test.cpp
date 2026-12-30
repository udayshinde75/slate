// Several connections share a cache that is too small, the process is killed, and
// what is there afterwards has to be what was committed. Again and again, on the
// same database, because damage may take a while to show.
//
// One run is short. To look for trouble, give it longer and other seeds:
//
//   SLATE_CRASH_SECONDS=60 SLATE_CRASH_SEED=7 crash_connections_test
//
// SLATE_CRASH_KEEP=dir leaves the database of a failed run in `dir`.
//
// How it knows what was committed: the processes share memory, which outlives a
// killed one. A writer owns every fourth row and notes there what it is about to
// commit, then that it is committed. Money moved between accounts is checked by
// its ledger. So whatever order the connections ran in, there is one right answer.
#include "api/database.h"

#include <gtest/gtest.h>
#include <signal.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <new>
#include <random>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace slate {
namespace {

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;
using Random = std::mt19937_64;

constexpr int kWriters = 4, kMovers = 2, kReaders = 5, kDefiners = 2;
constexpr int kTables = 2, kMaxIds = 1600, kAccounts = 200, kStart = 1000;

struct Cell {
  int32_t n = 0;
  int32_t text = 0;   // which text it holds; 0 means there is no such row
  bool operator==(const Cell&) const = default;
};
enum Phase : int { kIdle, kCommitting, kCommitted };

// What a connection has committed and what it was committing.
struct Writer {
  Cell now[kTables][kMaxIds];
  Cell next[kTables][kMaxIds];
  std::atomic<int> phase;
};
struct Mover {
  std::atomic<int> moved;
  std::atomic<int> phase;
};
struct Definer {
  int now, next;   // which version of its table there is; 0 if none
  std::atomic<int> phase;
};
struct Shared {
  Writer writers[kWriters];
  Mover movers[kMovers];
  Definer definers[kDefiners];
  std::atomic<int64_t> commits, aborts, reads;
  std::atomic<bool> stop;
  std::atomic<int> failures;
  char what[1000];

  void Fail(const std::string& text) {
    if (failures.fetch_add(1) == 0) std::snprintf(what, sizeof what, "%s", text.c_str());
    stop = true;
  }
};

// A text says which one it is, so a mixed-up one cannot pass for another.
std::string TextOf(int32_t text) {
  const uint32_t mixed = static_cast<uint32_t>(text) * 2654435761u;
  const size_t length = (mixed >> 28) < 11 ? (mixed >> 8) % 30 : (mixed >> 8) % 380;
  return std::string(1, static_cast<char>('a' + (mixed >> 20) % 26)) + std::to_string(text) + "." +
         std::string(length, static_cast<char>('a' + (mixed >> 24) % 26));
}
bool IsText(const std::string& s) {
  return s.size() > 2 && s == TextOf(static_cast<int32_t>(std::strtol(s.c_str() + 1, nullptr, 10)));
}
int64_t Number(const Value& value) { return std::strtoll(value.ToString().c_str(), nullptr, 10); }
std::string Str(int64_t n) { return std::to_string(n); }

// One connection, and the one thing that may go wrong without being wrong: to be
// picked to end a deadlock.
class Session {
 public:
  Session(Database& database, Shared& shared) : shared_(shared) {
    auto connected = database.Connect();
    if (connected.ok()) connection_ = std::move(connected).value();
    else shared_.Fail("connect: " + connected.status().ToString());
  }
  // False if the transaction is over, for whichever reason.
  bool Do(const std::string& sql, std::vector<Row>* rows = nullptr) {
    auto result = connection_->Execute(sql);
    if (result.ok()) {
      if (rows != nullptr) *rows = std::move(result.value().rows);
      return true;
    }
    if (WasPicked(result.status())) ++shared_.aborts;
    else shared_.Fail(sql.substr(0, 90) + ": " + result.status().ToString());
    GiveUp();
    return false;
  }
  // For a statement that has to be refused, and then has to have done nothing.
  bool Refused(const std::string& sql) {
    auto result = connection_->Execute(sql);
    if (result.ok()) shared_.Fail(sql.substr(0, 90) + ": was accepted");
    else if (result.status().code() == StatusCode::kConstraintViolation) return true;
    else if (WasPicked(result.status())) ++shared_.aborts;
    else shared_.Fail(sql.substr(0, 90) + ": " + result.status().ToString());
    GiveUp();
    return false;
  }
  void GiveUp() {
    if (connection_->in_transaction()) (void)connection_->Rollback();
  }

 private:
  static bool WasPicked(const Status& status) {
    return status.code() == StatusCode::kDeadlock || status.code() == StatusCode::kTxnAborted;
  }

  Shared& shared_;
  std::unique_ptr<Connection> connection_;
};

const char* const kNames[kTables] = {"a", "b"};

// Rows of the writer's own, in tables where the pages are everybody's.
void Write(Database& database, Shared& shared, int me, int ids, uint64_t seed) {
  Random random(seed);
  Session session(database, shared);
  Writer& mine = shared.writers[me];
  const auto pick = [&](int n) { return static_cast<int>(random() % static_cast<uint64_t>(n)); };
  const auto new_text = [&] { return 1 + pick(1 << 30); };

  while (!shared.stop) {
    std::memcpy(static_cast<void*>(mine.next), mine.now, sizeof mine.now);
    const int statements = pick(3) == 0 ? 1 + pick(12) : 1;
    const bool explicit_txn = statements > 1 || pick(4) == 0;
    const bool commit = !explicit_txn || pick(4) != 0;
    // Taking locks in any order deadlocks, and everybody waits until that is
    // noticed. A few are wanted; more would only slow this down.
    const bool any_order = pick(40) == 0;
    int t = pick(kTables);
    bool open = !explicit_txn || session.Do("BEGIN");
    for (int i = 0; open && i < statements; ++i) {
      t = any_order ? pick(kTables) : std::max(t, pick(kTables));
      const std::string table = kNames[t];
      Cell* rows = mine.next[t];
      const int id = pick(ids / kWriters) * kWriters + me;
      const int what = pick(explicit_txn && !any_order ? 96 : 100);   // see above
      std::string sql;
      if (what < 40) {
        std::string values;
        const int count = pick(4) == 0 ? 1 + pick(20) : 1;
        for (int k = 0, at = id; k < count && at < ids; ++k, at += kWriters) {
          if (rows[at].text != 0) continue;
          rows[at] = {pick(50), new_text()};
          values += (values.empty() ? "(" : ", (") + Str(at) + ", " + Str(me) + ", " +
                    Str(rows[at].n) + ", '" + TextOf(rows[at].text) + "')";
        }
        if (values.empty()) continue;
        sql = "INSERT INTO " + table + " VALUES " + values;
      } else if (what < 60) {
        const int end = id + (pick(3) == 0 ? 200 : 20), text = new_text();
        for (int at = id; at < std::min(end, ids); at += kWriters) {
          if (rows[at].text != 0) rows[at].text = text;
        }
        sql = "UPDATE " + table + " SET s = '" + TextOf(text) + "' WHERE id >= " + Str(id) +
              " AND id < " + Str(end) + " AND w = " + Str(me);
      } else if (what < 70) {
        for (int at = me; at < ids; at += kWriters) {
          if (rows[at].text != 0) ++rows[at].n;
        }
        sql = "UPDATE " + table + " SET n = n + 1 WHERE w = " + Str(me);
      } else if (what < 77) {
        const int to = pick(ids / kWriters) * kWriters + me;
        if (rows[id].text == 0 || rows[to].text != 0) continue;
        rows[to] = std::exchange(rows[id], Cell{});
        sql = "UPDATE " + table + " SET id = " + Str(to) + " WHERE id = " + Str(id);
      } else if (what < 93) {
        const int end = id + (pick(6) == 0 ? ids / 3 : 1 + pick(30));
        for (int at = id; at < std::min(end, ids); at += kWriters) rows[at] = Cell{};
        sql = "DELETE FROM " + table + " WHERE w = " + Str(me) + " AND id >= " + Str(id) +
              " AND id < " + Str(end);
      } else if (what < 96) {
        // Many rows, the last of which is there already. In a transaction, or
        // the row could not be known to be there.
        if (!explicit_txn || rows[id].text == 0) continue;
        std::string values;
        for (int at = me; at < ids && values.size() < 6000; at += kWriters) {
          if (rows[at].text == 0) {
            values += "(" + Str(at) + ", " + Str(me) + ", 0, '" + TextOf(new_text()) + "'), ";
          }
        }
        open = session.Refused("INSERT INTO " + table + " VALUES " + values + "(" + Str(id) + ", " +
                               Str(me) + ", 0, 'x')");
        continue;
      } else {
        std::vector<Row> found;
        open = session.Do("SELECT n, s FROM " + table + " WHERE id = " + Str(id), &found);
        if (open && (found.size() != (rows[id].text != 0 ? 1u : 0u) ||
                     (!found.empty() && (Number(found[0].values[0]) != rows[id].n ||
                                         found[0].values[1].ToString() != TextOf(rows[id].text))))) {
          shared.Fail("writer " + Str(me) + " does not find its own row " + Str(id) + " of " + table);
        }
        ++shared.reads;
        continue;
      }
      // By itself, a statement commits as it ends.
      if (!explicit_txn) mine.phase = kCommitting;
      open = session.Do(sql);
    }
    if (open && explicit_txn && !commit) open = session.Do("ROLLBACK") && false;
    if (open && explicit_txn) {
      mine.phase = kCommitting;
      open = session.Do("COMMIT");
    }
    if (open) {
      mine.phase = kCommitted;
      std::memcpy(static_cast<void*>(mine.now), mine.next, sizeof mine.now);
      ++shared.commits;
    }
    mine.phase = kIdle;
  }
}

// Everybody's rows. The ledger says what the balances have to be.
void Move(Database& database, Shared& shared, int me, uint64_t seed) {
  Random random(seed);
  Session session(database, shared);
  Mover& mine = shared.movers[me];
  while (!shared.stop) {
    const auto from = static_cast<int64_t>(random() % kAccounts);
    const auto to = static_cast<int64_t>(random() % kAccounts);
    const auto amount = static_cast<int64_t>(random() % 100);
    std::string steps[3] = {
        "UPDATE bank SET balance = balance - " + Str(amount) + " WHERE id = " + Str(from),
        "UPDATE bank SET balance = balance + " + Str(amount) + " WHERE id = " + Str(to),
        "INSERT INTO ledger VALUES (" + Str((mine.moved + 1) * kMovers + me) + ", " + Str(from) +
            ", " + Str(to) + ", " + Str(amount) + ")"};
    if (random() % 40 == 0) std::shuffle(std::begin(steps), std::end(steps), random);
    if (!session.Do("BEGIN")) continue;
    if (!session.Do(steps[0]) || !session.Do(steps[1]) || !session.Do(steps[2])) continue;
    if (random() % 5 == 0) {
      (void)session.Do("ROLLBACK");
      continue;
    }
    mine.phase = kCommitting;
    if (session.Do("COMMIT")) {
      mine.phase = kCommitted;
      ++mine.moved;
      ++shared.commits;
    }
    mine.phase = kIdle;
    if (random() % 4 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

// A table that comes and goes, and an index that is made anew.
void Define(Database& database, Shared& shared, int me, uint64_t seed) {
  Random random(seed);
  Definer& mine = shared.definers[me];
  const std::string own = "d" + Str(me);
  Session session(database, shared);
  while (!shared.stop) {
    std::this_thread::sleep_for(std::chrono::milliseconds(random() % 8));
    if (!session.Do("BEGIN")) continue;
    const bool commit = random() % 3 != 0;
    if (random() % 2 == 0) {
      const std::string table = kNames[random() % kTables];
      if (!session.Do("DROP INDEX " + table + "_s") ||
          !session.Do("CREATE INDEX " + table + "_s ON " + table + " (s)")) {
        continue;
      }
      if (session.Do(commit ? "COMMIT" : "ROLLBACK")) ++shared.commits;
      continue;
    }
    if (mine.now != 0 && !session.Do("DROP TABLE " + own)) continue;
    mine.next = 0;
    if (mine.now == 0 || random() % 3 != 0) {
      const int version = 1 + static_cast<int>(random() % 100000);
      mine.next = version;
      if (!session.Do("CREATE TABLE " + own + " (id INTEGER PRIMARY KEY, s VARCHAR(400))") ||
          !session.Do("CREATE INDEX " + own + "_s ON " + own + " (s)")) {
        continue;
      }
      std::string values;
      for (int i = 0; i <= version % 150; ++i) {
        values += (i > 0 ? ", (" : "(") + Str(i) + ", '" + TextOf(version + i) + "')";
      }
      if (!session.Do("INSERT INTO " + own + " VALUES " + values)) continue;
    }
    if (!commit) {
      (void)session.Do("ROLLBACK");
      continue;
    }
    mine.phase = kCommitting;
    if (session.Do("COMMIT")) {
      mine.phase = kCommitted;
      mine.now = mine.next;
      ++shared.commits;
    }
    mine.phase = kIdle;
  }
}

using Rows = std::map<int64_t, std::pair<int64_t, std::string>>;

// The table read as it is and through each index: always the same rows.
bool ReadTable(Session& session, Shared& shared, const std::string& table, Rows* out) {
  Rows first;
  int number = 0;
  for (const char* order : {"", " ORDER BY id LIMIT 99999", " ORDER BY s LIMIT 99999",
                            " ORDER BY n LIMIT 99999"}) {
    std::vector<Row> found;
    if (!session.Do("SELECT id, n, s, w FROM " + table + order, &found)) return false;
    Rows rows;
    for (const Row& row : found) {
      const int64_t id = Number(row.values[0]);
      const std::string text = row.values[2].ToString();
      if (!IsText(text)) shared.Fail(table + order + ": row " + Str(id) + " holds '" + text + "'");
      if (Number(row.values[3]) != id % kWriters) {
        shared.Fail(table + order + ": row " + Str(id) + " has a wrong owner");
      }
      if (!rows.emplace(id, std::pair{Number(row.values[1]), text}).second) {
        shared.Fail(table + order + ": row " + Str(id) + " is there twice");
      }
    }
    if (number++ == 0) {
      first = std::move(rows);
    } else if (rows != first) {
      shared.Fail(table + order + ": " + Str(static_cast<int64_t>(rows.size())) +
                  " rows, not the same as the table's " +
                  Str(static_cast<int64_t>(first.size())));
    }
  }
  ++shared.reads;
  if (out != nullptr) *out = std::move(first);
  return true;
}

// The balances are what the ledger makes of them. Returns how often each moved.
bool ReadBank(Session& session, Shared& shared, std::vector<int>* moved) {
  std::vector<Row> accounts, ledger;
  if (!session.Do("SELECT id, balance FROM bank", &accounts) ||
      !session.Do("SELECT id, src, dst, amount FROM ledger", &ledger)) {
    return false;
  }
  std::vector<int64_t> balance(kAccounts, kStart);
  std::vector<int> count(kMovers, 0), last(kMovers, 0);
  for (const Row& row : ledger) {
    const int64_t id = Number(row.values[0]), amount = Number(row.values[3]);
    balance[static_cast<size_t>(Number(row.values[1]))] -= amount;
    balance[static_cast<size_t>(Number(row.values[2]))] += amount;
    const auto mover = static_cast<size_t>(id % kMovers);
    ++count[mover];
    last[mover] = std::max(last[mover], static_cast<int>(id / kMovers));
  }
  if (count != last) shared.Fail("the ledger has gaps");
  if (accounts.size() != kAccounts) shared.Fail("accounts are missing");
  for (const Row& row : accounts) {
    const int64_t id = Number(row.values[0]);
    if (Number(row.values[1]) != balance[static_cast<size_t>(id)]) {
      shared.Fail("account " + Str(id) + " has " + row.values[1].ToString() + ", the ledger says " +
                  Str(balance[static_cast<size_t>(id)]));
    }
  }
  ++shared.reads;
  if (moved != nullptr) *moved = count;
  return true;
}

void Look(Database& database, Shared& shared, uint64_t seed) {
  Random random(seed);
  Session session(database, shared);
  while (!shared.stop) {
    // Mostly the same few pages, by several at once, between changes to them.
    if (random() % 8 != 0) {
      std::vector<Row> found;
      if (session.Do("SELECT COUNT(*), SUM(balance) FROM bank", &found) &&
          (Number(found[0].values[0]) != kAccounts ||
           Number(found[0].values[1]) != kAccounts * kStart)) {
        shared.Fail("the bank has " + found[0].values[1].ToString() + " in " +
                    found[0].values[0].ToString() + " accounts");
      }
      ++shared.reads;
      continue;
    }
    if (!session.Do("BEGIN")) continue;
    const bool done = random() % 2 == 0
                          ? ReadBank(session, shared, nullptr)
                          : ReadTable(session, shared, kNames[random() % kTables], nullptr);
    if (done) (void)session.Do("COMMIT");
  }
}

struct Plan {
  fs::path path;
  int ids = 0;
  size_t cache = 0, log = 0;
  uint64_t seed = 0;
  bool kill = true;
};

std::unique_ptr<Database> OpenOrFail(const Plan& plan, Shared& shared) {
  DatabaseOptions options;
  options.synchronous = false;   // a killed process loses nothing it has written
  options.buffer_pool_bytes = plan.cache;
  options.log_limit_bytes = plan.log;
  auto opened = Database::Open(plan.path, options);
  if (opened.ok()) return std::move(opened).value();
  shared.Fail("cannot open: " + opened.status().ToString());
  return nullptr;
}

void Create(const Plan& plan, Shared& shared) {
  auto database = OpenOrFail(plan, shared);
  if (!database) return;
  Session session(*database, shared);
  for (const std::string table : kNames) {
    session.Do("CREATE TABLE " + table +
               " (id INTEGER PRIMARY KEY, w INTEGER, n INTEGER, s VARCHAR(400))");
    session.Do("CREATE INDEX " + table + "_s ON " + table + " (s)");
    session.Do("CREATE INDEX " + table + "_n ON " + table + " (n)");
  }
  session.Do("CREATE TABLE bank (id INTEGER PRIMARY KEY, balance INTEGER, s VARCHAR(400))");
  session.Do("CREATE TABLE ledger (id INTEGER PRIMARY KEY, src INTEGER, dst INTEGER, "
             "amount INTEGER)");
  std::string accounts;
  for (int i = 0; i < kAccounts; ++i) {
    accounts += (i > 0 ? ", (" : "(") + Str(i) + ", " + Str(kStart) + ", '" +
                std::string(300, 'b') + "')";
  }
  session.Do("INSERT INTO bank VALUES " + accounts);
}

// Until `stop`, or until it is killed.
void Work(const Plan& plan, Shared& shared) {
  auto database = OpenOrFail(plan, shared);
  if (!database) return;
  std::vector<std::thread> threads;
  uint64_t seed = plan.seed;
  for (int i = 0; i < kWriters; ++i) {
    threads.emplace_back([&, i, s = ++seed] { Write(*database, shared, i, plan.ids, s); });
  }
  for (int i = 0; i < kMovers; ++i) {
    threads.emplace_back([&, i, s = ++seed] { Move(*database, shared, i, s); });
  }
  for (int i = 0; i < kReaders; ++i) {
    threads.emplace_back([&, s = ++seed] { Look(*database, shared, s); });
  }
  for (int i = 0; i < kDefiners; ++i) {
    threads.emplace_back([&, i, s = ++seed] { Define(*database, shared, i, s); });
  }
  for (std::thread& thread : threads) thread.join();
  const Status closed = database->Close();
  if (!closed.ok()) shared.Fail("close: " + closed.ToString());
}

// What is there is what each connection had committed, or that and all of what it
// was committing. The latter counts as committed from then on.
void Check(const Plan& plan, Shared& shared) {
  auto database = OpenOrFail(plan, shared);
  if (!database) return;
  Session session(*database, shared);
  Rows tables[kTables];
  std::vector<int> moved;
  for (int t = 0; t < kTables; ++t) {
    if (!ReadTable(session, shared, kNames[t], &tables[t])) return;
  }
  if (!ReadBank(session, shared, &moved)) return;

  for (int w = 0; w < kWriters; ++w) {
    Writer& writer = shared.writers[w];
    const auto difference = [&](const Cell (&cells)[kTables][kMaxIds]) -> std::string {
      for (int t = 0; t < kTables; ++t) {
        for (int id = w; id < plan.ids; id += kWriters) {
          const Cell& cell = cells[t][id];
          const auto found = tables[t].find(id);
          const bool there = found != tables[t].end();
          if (there != (cell.text != 0) ||
              (there && found->second != std::pair<int64_t, std::string>{cell.n, TextOf(cell.text)})) {
            return std::string{kNames[t]} + " row " + Str(id) + " is " +
                   (there ? Str(found->second.first) + " " + found->second.second.substr(0, 14)
                          : "missing") +
                   " instead of " +
                   (cell.text != 0 ? Str(cell.n) + " " + TextOf(cell.text).substr(0, 14) : "absent");
          }
        }
      }
      return "";
    };
    std::string wrong = writer.phase == kCommitted ? "" : difference(writer.now);
    if (writer.phase == kCommitted || (!wrong.empty() && writer.phase == kCommitting)) {
      const std::string also = difference(writer.next);
      if (also.empty()) std::memcpy(static_cast<void*>(writer.now), writer.next, sizeof writer.now);
      wrong = also.empty() ? "" : wrong + (wrong.empty() ? "" : "; or ") + also;
    }
    if (!wrong.empty()) {
      shared.Fail("writer " + Str(w) + ", phase " + Str(writer.phase) + ": " + wrong);
    }
    writer.phase = kIdle;
  }
  for (int m = 0; m < kMovers; ++m) {
    Mover& mover = shared.movers[m];
    const int found = moved[static_cast<size_t>(m)];
    if (found != mover.moved && !(mover.phase != kIdle && found == mover.moved + 1)) {
      shared.Fail("mover " + Str(m) + " moved " + Str(mover.moved) + " times, the ledger has " +
                  Str(found));
    }
    mover.moved = found;
    mover.phase = kIdle;
  }

  for (int d = 0; d < kDefiners; ++d) {
    Definer& definer = shared.definers[d];
    const std::string own = "d" + Str(d);
    std::vector<Row> found, rows, by_index;
    if (!session.Do("SELECT COUNT(*) FROM slate_tables WHERE name = '" + own + "'", &found)) return;
    int version = 0;
    if (Number(found[0].values[0]) == 1) {
      if (!session.Do("SELECT id, s FROM " + own + " ORDER BY id", &rows) ||
          !session.Do("SELECT id, s FROM " + own + " ORDER BY s LIMIT 99999", &by_index)) {
        return;
      }
      if (!rows.empty()) {
        version =
            static_cast<int>(std::strtol(rows[0].values[1].ToString().c_str() + 1, nullptr, 10));
      }
      bool right = version != 0 && rows.size() == static_cast<size_t>(version % 150 + 1) &&
                   by_index.size() == rows.size();
      for (size_t i = 0; right && i < rows.size(); ++i) {
        right = rows[i].values[1].ToString() == TextOf(version + static_cast<int>(i));
      }
      if (!right) shared.Fail("table " + own + " is damaged");
    }
    if (!(version == definer.now && definer.phase != kCommitted) &&
        !(version == definer.next && definer.phase != kIdle)) {
      shared.Fail("table " + own + " is version " + Str(version) + " instead of " +
                  Str(definer.now));
    }
    definer.now = version;
    definer.phase = kIdle;
  }
  if (plan.kill) ::raise(SIGKILL);   // so the next one has to recover as well
}

class ConcurrentCrashTest : public ::testing::Test {
 protected:
  void SetUp() override {
    dir_ = fs::temp_directory_path() / ("slate_crash_" + std::to_string(::getpid()));
    fs::create_directories(dir_);
    void* memory = ::mmap(nullptr, sizeof(Shared), PROT_READ | PROT_WRITE,
                          MAP_SHARED | MAP_ANONYMOUS, -1, 0);
    ASSERT_NE(memory, MAP_FAILED);
    shared_ = static_cast<Shared*>(memory);
  }
  void TearDown() override {
    if (shared_ != nullptr) ::munmap(shared_, sizeof(Shared));
    std::error_code ec;
    const char* keep = std::getenv("SLATE_CRASH_KEEP");
    if (HasFailure() && keep != nullptr) {
      fs::copy(dir_, fs::path{keep} / dir_.filename(), fs::copy_options::recursive, ec);
    }
    fs::remove_all(dir_, ec);
  }

  // Runs `body` in a process of its own, until it ends or `enough` says to kill it.
  // False if it went wrong: it said so, it crashed, or it stood still.
  template <class Body, class Enough>
  bool InAProcess(const char* name, Body body, Enough enough) {
    shared_->stop = false;
    std::fflush(nullptr);   // or the new process prints it again
    const pid_t pid = ::fork();
    if (pid == 0) {
      body();
      ::_exit(0);
    }
    int status = 0;
    bool killed = false;
    int64_t progress = -1;
    Clock::time_point moved = Clock::now();
    while (::waitpid(pid, &status, WNOHANG) == 0) {
      const int64_t now = shared_->commits + shared_->reads + shared_->aborts;
      if (now != progress) {
        progress = now;
        moved = Clock::now();
      }
      if (!killed && Clock::now() - moved > std::chrono::seconds(25)) {
        shared_->Fail(std::string{name} + ": nothing happens any more");
        ::kill(pid, SIGABRT);
        killed = true;
      }
      if (!killed && enough()) {
        ::kill(pid, SIGKILL);
        killed = true;
      }
      std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    const bool as_meant = (WIFEXITED(status) && WEXITSTATUS(status) == 0) ||
                          (WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL);
    if (!as_meant) shared_->Fail(std::string{name} + ": the process crashed");
    return shared_->failures == 0;
  }

  // One database, used and killed several times over.
  bool Round(uint64_t seed, Clock::time_point end) {
    Random random(seed);
    new (shared_) Shared();
    Plan plan;
    plan.path = dir_ / (std::to_string(seed) + ".slate");
    plan.ids = std::vector<int>{80, 400, kMaxIds}[random() % 3];
    plan.cache = 1 << 20;
    plan.log = 64 << 20;
    const auto never = [] { return false; };
    bool ok = InAProcess("create", [&] { Create(plan, *shared_); }, never);
    const int sessions = 3 + static_cast<int>(random() % 10);
    int session = 0;
    for (; ok && session < sessions && Clock::now() < end; ++session) {
      plan.seed = random();
      plan.cache = std::vector<size_t>{512, 768, 1024, 4096}[random() % 4] * 1024;
      plan.log = std::vector<size_t>{20, 200, 65536}[random() % 3] * 1024;
      const bool kill = random() % 4 != 0;
      const int64_t until = shared_->commits + 1 + static_cast<int64_t>(random() % 250);
      const auto pause = std::chrono::microseconds(random() % 3000);
      const Clock::time_point latest = Clock::now() + std::chrono::seconds(3);
      ok = InAProcess("work", [&] { Work(plan, *shared_); }, [&] {
        if (shared_->commits < until && Clock::now() < latest) return false;
        if (kill) std::this_thread::sleep_for(pause);
        else shared_->stop = true;
        return kill;
      });
      ++(kill ? kills_ : closes_);
      while (ok && random() % 3 == 0) {   // and again, while it recovers
        const Clock::time_point at = Clock::now() + std::chrono::microseconds(random() % 20000);
        ok = InAProcess("reopen", [&] { (void)OpenOrFail(plan, *shared_); },
                        [&] { return Clock::now() >= at; });
        ++kills_;
      }
      plan.kill = random() % 3 == 0;
      if (ok) ok = InAProcess("check", [&] { Check(plan, *shared_); }, never);
    }
    commits_ += shared_->commits;
    aborts_ += shared_->aborts;
    reads_ += shared_->reads;
    if (!ok) {
      ADD_FAILURE() << "seed " << seed << ", session " << session << ", " << plan.ids
                    << " ids, cache " << plan.cache / 1024 << " KiB, log " << plan.log / 1024
                    << " KiB: " << shared_->what;
      return false;
    }
    std::error_code ec;
    fs::remove(plan.path, ec);
    fs::remove(plan.path.string() + ".wal", ec);
    return true;
  }

  fs::path dir_;
  Shared* shared_ = nullptr;
  int kills_ = 0, closes_ = 0;
  int64_t commits_ = 0, aborts_ = 0, reads_ = 0;
};

TEST_F(ConcurrentCrashTest, WhatWasCommittedIsThereAndNothingElse) {
  const auto number = [](const char* name, long otherwise) {
    const char* set = std::getenv(name);
    return set != nullptr ? std::strtol(set, nullptr, 10) : otherwise;
  };
  const auto seconds = std::chrono::seconds(number("SLATE_CRASH_SECONDS", 4));
  uint64_t seed = static_cast<uint64_t>(number("SLATE_CRASH_SEED", 1)) * 1000;
  const Clock::time_point end = Clock::now() + seconds;
  int databases = 0, wrong = 0;
  while (Clock::now() < end && wrong < 5) {
    ++databases;
    if (!Round(seed++, end)) ++wrong;
  }
  std::printf("%d databases, %d kills, %d closed, %lld commits, %lld deadlocks, %lld reads\n",
              databases, kills_, closes_, static_cast<long long>(commits_),
              static_cast<long long>(aborts_), static_cast<long long>(reads_));
}

}  // namespace
}  // namespace slate
