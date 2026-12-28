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

#include <chrono>
#include <filesystem>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace slate {

class Engine;
class Connection;

// The connections a database has open. Shared, because either side may be
// destroyed first.
struct Sessions {
  std::mutex latch;
  std::set<Connection*> open;
  bool closed = false;
};

struct DatabaseOptions {
  size_t buffer_pool_bytes = 128u * 1024 * 1024;
  bool synchronous = true;      // false trades durability for speed; tests only
  // How long a statement waits for another connection's transaction to finish.
  std::chrono::milliseconds lock_timeout{30000};
  // Past this size the log is emptied, at the first moment no transaction is
  // open. It bounds the log file and how long recovery takes.
  size_t log_limit_bytes = 64u * 1024 * 1024;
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

  // Rolls back whatever transactions are still open, waiting for statements that
  // are running, and refuses further ones. Then flush, checkpoint, and mark the
  // database cleanly shut down. Idempotent, and
  // called by the destructor -- but calling it explicitly is how a caller finds
  // out that the final flush failed.
  Status Close();

  [[nodiscard]] Engine* engine() const noexcept { return engine_.get(); }
  [[nodiscard]] txn_id_t next_txn_id() const noexcept { return transactions_->next_txn_id(); }

 private:
  Database() = default;

  friend class Connection;
  std::unique_ptr<Engine> engine_;
  std::unique_ptr<LockManager> locks_;
  std::unique_ptr<TransactionManager> transactions_;
  std::shared_ptr<Sessions> sessions_ = std::make_shared<Sessions>();
  size_t log_limit_bytes_ = 0;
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
             TransactionManager* transactions, std::shared_ptr<Sessions> sessions)
      : database_(database),
        engine_(engine),
        locks_(locks),
        transactions_(transactions),
        sessions_(std::move(sessions)) {}

  // The public calls without taking `latch_`.
  Status CheckOpen() const;
  Status BeginLocked();
  Status CommitLocked();
  Status RollbackLocked();
  Result<QueryResult> ExecuteLocked(std::string_view sql, const std::vector<Value>& parameters);

  // Locks what the statement touches, binds it and runs it in `txn`.
  Result<QueryResult> RunStatement(const ParseResult& parsed,
                                   const std::vector<Value>& parameters, Transaction* txn);
  Status LockTable(Transaction* txn, LockMode mode, table_oid_t table);

  // Both end `txn`, DDL included. If the change can be neither kept nor taken
  // back, the engine is stopped so that recovery settles it.
  Status CommitTransaction(Transaction* txn);
  Status AbortTransaction(Transaction* txn);
  // Takes back everything since `savepoint`, leaving `txn` open.
  struct Savepoint {
    lsn_t lsn = 0;
    size_t created = 0;
    size_t dropped = 0;
    size_t renames = 0;
  };
  Status UndoTo(Transaction* txn, const Savepoint& savepoint);

  Database* database_;
  Engine* engine_;
  LockManager* locks_;
  TransactionManager* transactions_;
  std::shared_ptr<Sessions> sessions_;
  std::mutex latch_;             // held while a statement runs
  bool closed_ = false;          // the database went first; the pointers above are dead
  Transaction* txn_ = nullptr;   // non-null only inside an explicit transaction
  DdlChanges ddl_;               // of the current transaction
};

}  // namespace slate
