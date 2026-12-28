// The public API: one class, four verbs.
//
// Everything below this line is an implementation detail. A caller opens a
// database, runs SQL, and closes it -- and never sees a buffer pool, a lock
// manager or a log sequence number.
//
// This is also where the lifetime rules that bit repeatedly during development
// stop being the caller's problem: Database owns the whole stack and tears it
// down in dependency order, so "destroy the pool before the log" is a fact
// about one class rather than a rule everyone must remember.
#pragma once

#include <slate/status.h>
#include <slate/value.h>

#include "../execution/executor.h"

#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace slate {

class Engine;
class Connection;

struct DatabaseOptions {
  size_t buffer_pool_bytes = 128u * 1024 * 1024;
  bool synchronous = true;      // false trades durability for speed; tests only
};

class Database {
 public:
  static Result<std::unique_ptr<Database>> Open(const std::filesystem::path& path,
                                                const DatabaseOptions& options = {});
  ~Database();
  Database(const Database&) = delete;
  Database& operator=(const Database&) = delete;

  // A session. Statements on one connection see one transaction at a time;
  // separate connections are independent.
  Result<std::unique_ptr<Connection>> Connect();

  // Flush, checkpoint, and mark the database cleanly shut down. Idempotent, and
  // called by the destructor -- but calling it explicitly is how a caller finds
  // out that the final flush failed.
  Status Close();

  [[nodiscard]] Engine* engine() const noexcept { return engine_.get(); }
  [[nodiscard]] txn_id_t next_txn_id() const noexcept { return transactions_->next_txn_id(); }

 private:
  Database() = default;

  std::unique_ptr<Engine> engine_;
  std::unique_ptr<LockManager> locks_;
  std::unique_ptr<TransactionManager> transactions_;
  bool closed_ = false;
};

class Connection {
 public:
  ~Connection();
  Connection(const Connection&) = delete;
  Connection& operator=(const Connection&) = delete;

  // Parse, bind, plan, execute.
  Result<QueryResult> Execute(std::string_view sql,
                              const std::vector<Value>& parameters = {});

  // The plan, without running it.
  Result<std::string> Explain(std::string_view sql);

  // Explicit transaction control. Outside one, each statement commits on its
  // own -- the autocommit behaviour every SQL user expects.
  Status Begin();
  Status Commit();
  Status Rollback();
  [[nodiscard]] bool in_transaction() const noexcept { return txn_ != nullptr; }

 private:
  friend class Database;
  Connection(Database* database, Engine* engine, LockManager* locks,
             TransactionManager* transactions)
      : database_(database), engine_(engine), locks_(locks), transactions_(transactions) {}

  // Runs `body` inside a transaction, committing it if this connection has no
  // explicit one open. This is autocommit, and it is the reason a bare INSERT
  // is durable without anyone typing COMMIT.
  Result<QueryResult> RunStatement(const BoundStatement& bound,
                                   const std::vector<Value>& parameters);

  Database* database_;
  Engine* engine_;
  LockManager* locks_;
  TransactionManager* transactions_;
  Transaction* txn_ = nullptr;   // non-null only inside an explicit transaction
};

}  // namespace slate
