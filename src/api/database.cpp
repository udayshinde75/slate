#include "database.h"

#include "../common/macros.h"
#include "../engine/engine.h"
#include "../planner/binder.h"

#include <set>
#include <thread>
#include <utility>

namespace slate {

Result<std::unique_ptr<Database>> Database::Open(const std::filesystem::path& path,
                                                 const DatabaseOptions& options) {
  auto database = std::unique_ptr<Database>(new Database());

  database->log_limit_bytes_ = options.log_limit_bytes;
  EngineOptions engine_options;
  engine_options.buffer_pool.pool_bytes = options.buffer_pool_bytes;
  engine_options.sync_mode = options.synchronous ? SyncMode::kFull : SyncMode::kNone;
  SLATE_ASSIGN_OR_RETURN(database->engine_, Engine::Open(path, engine_options));

  database->locks_ = std::make_unique<LockManager>(options.lock_timeout);
  database->locks_->StartDeadlockDetection(std::chrono::milliseconds(100));
  database->transactions_ = std::make_unique<TransactionManager>(
      database->locks_.get(), database->engine_->log(), database->engine_->pool());
  database->transactions_->set_next_txn_id(database->engine_->next_txn_id());
  database->transactions_->set_index_undo([engine = database->engine_.get()](
      const LogRecord& record) { return engine->UndoIndexRecord(record); });
  return database;
}

Database::~Database() {
  (void)Close();
  // Order matters and is stated once, here, rather than at every call site:
  // transactions reference the lock manager, and the engine flushes through the
  // log it owns.
  transactions_.reset();
  if (locks_) locks_->StopDeadlockDetection();
  locks_.reset();
  engine_.reset();
}

Status Database::Close() {
  {
    std::lock_guard lock(sessions_->latch);
    if (sessions_->closed) return Status::Ok();
    sessions_->closed = true;   // no new connections
  }
  // A clean shutdown promises there is nothing to recover, so nothing unfinished
  // may be left. A busy connection may be waiting for a lock that an idle one
  // holds, hence round after round rather than one at a time.
  for (;;) {
    {
      std::lock_guard lock(sessions_->latch);
      for (auto it = sessions_->open.begin(); it != sessions_->open.end();) {
        Connection* connection = *it;
        std::unique_lock busy(connection->latch_, std::try_to_lock);
        if (!busy.owns_lock()) {
          ++it;
          continue;
        }
        // If this fails the engine has stopped, and closing it below says so.
        if (connection->txn_ != nullptr) (void)connection->RollbackLocked();
        connection->closed_ = true;
        it = sessions_->open.erase(it);
      }
      if (sessions_->open.empty()) break;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  if (locks_) locks_->StopDeadlockDetection();
  if (engine_ && transactions_) engine_->set_next_txn_id(transactions_->next_txn_id());
  return engine_ ? engine_->Close() : Status::Ok();
}

Result<std::unique_ptr<Connection>> Database::Connect() {
  std::lock_guard lock(sessions_->latch);
  if (sessions_->closed) return Status{StatusCode::kInvalidArgument, "the database is closed"};
  auto connection = std::unique_ptr<Connection>(
      new Connection(this, engine_.get(), locks_.get(), transactions_.get(), sessions_));
  sessions_->open.insert(connection.get());
  return connection;
}

Connection::~Connection() {
  // An open transaction at destruction is abandoned work, and rolling it back
  // is the only safe reading of that.
  {
    std::lock_guard lock(latch_);
    if (!closed_ && txn_ != nullptr) (void)RollbackLocked();
  }
  std::lock_guard lock(sessions_->latch);
  sessions_->open.erase(this);
}

Status Connection::CheckOpen() const {
  if (closed_) return Status{StatusCode::kInvalidArgument, "the database is closed"};
  return Status::Ok();
}

Status Connection::Begin() {
  std::lock_guard lock(latch_);
  SLATE_RETURN_IF_ERROR(CheckOpen());
  return BeginLocked();
}

Status Connection::Commit() {
  std::lock_guard lock(latch_);
  SLATE_RETURN_IF_ERROR(CheckOpen());
  return CommitLocked();
}

Status Connection::Rollback() {
  std::lock_guard lock(latch_);
  SLATE_RETURN_IF_ERROR(CheckOpen());
  return RollbackLocked();
}

Result<QueryResult> Connection::Execute(std::string_view sql,
                                        const std::vector<Value>& parameters) {
  std::lock_guard lock(latch_);
  SLATE_RETURN_IF_ERROR(CheckOpen());
  return ExecuteLocked(sql, parameters);
}

Status Connection::BeginLocked() {
  if (txn_ != nullptr) {
    return Status{StatusCode::kInvalidArgument, "a transaction is already open"};
  }
  txn_ = transactions_->Begin();
  return Status::Ok();
}

Status Connection::CommitLocked() {
  if (txn_ == nullptr) return Status{StatusCode::kInvalidArgument, "no transaction is open"};
  Transaction* txn = txn_;
  txn_ = nullptr;   // cleared FIRST: committing destroys the transaction
  return CommitTransaction(txn);
}

Status Connection::RollbackLocked() {
  if (txn_ == nullptr) return Status{StatusCode::kInvalidArgument, "no transaction is open"};
  Transaction* txn = txn_;
  txn_ = nullptr;
  return AbortTransaction(txn);
}

Status Connection::CommitTransaction(Transaction* txn) {
  const DdlChanges ddl = std::exchange(ddl_, {});
  SLATE_RETURN_IF_ERROR(engine_->failure());
  const Status committed = transactions_->Commit(txn);
  if (committed.code() == StatusCode::kTxnAborted) {   // picked to break a deadlock
    ddl_ = ddl;
    SLATE_RETURN_IF_ERROR(AbortTransaction(txn));
    return committed;
  }
  if (!committed.ok()) {
    engine_->Fail(committed);
    return committed;
  }
  // The commit is durable whatever happens here; at worst some space is lost.
  (void)engine_->FreeStorage(ddl.dropped, engine_->log()->next_lsn() - 1);
  if (engine_->log()->size_bytes() > database_->log_limit_bytes_) {
    // Tidying up. If it fails, the old log is still complete and still in use.
    (void)transactions_->RunIfIdle(
        [&] { return engine_->TrimLog(transactions_->next_txn_id()); });
  }
  return Status::Ok();
}

Status Connection::UndoTo(Transaction* txn, const Savepoint& savepoint) {
  SLATE_RETURN_IF_ERROR(engine_->failure());
  const Status undone = [&]() -> Status {
    SLATE_RETURN_IF_ERROR(transactions_->RollbackTo(txn, savepoint.lsn));
    if (ddl_.created.size() == savepoint.created && ddl_.dropped.size() == savepoint.dropped &&
        ddl_.renames == savepoint.renames) {
      return Status::Ok();
    }
    // The system tables are as they were; make memory say the same, before any
    // lock is released and someone else looks.
    SLATE_RETURN_IF_ERROR(engine_->catalog()->Reload());
    const std::vector<StorageRef> unused(
        ddl_.created.begin() + static_cast<ptrdiff_t>(savepoint.created), ddl_.created.end());
    ddl_.created.resize(savepoint.created);
    ddl_.dropped.resize(savepoint.dropped);
    ddl_.renames = savepoint.renames;
    return engine_->FreeStorage(unused, txn->context().prev_lsn);
  }();
  if (!undone.ok()) engine_->Fail(undone);
  return undone;
}

Status Connection::AbortTransaction(Transaction* txn) {
  const Status undone = UndoTo(txn, Savepoint{txn->begin_lsn(), 0, 0, 0});
  ddl_ = {};
  SLATE_RETURN_IF_ERROR(undone);
  const Status aborted = transactions_->Abort(txn);
  if (!aborted.ok()) engine_->Fail(aborted);
  return aborted;
}

Status Connection::LockTable(Transaction* txn, LockMode mode, table_oid_t table) {
  const auto held = txn->table_locks();
  const auto it = held.find(table);
  if (it != held.end() && (it->second == mode || it->second == LockMode::kExclusive)) {
    return Status::Ok();
  }
  return locks_->LockTable(txn, mode, table);
}

Result<QueryResult> Connection::RunStatement(const ParseResult& parsed,
                                             const std::vector<Value>& parameters,
                                             Transaction* txn) {
  // Every statement holds the catalog still while it is planned and run, and DDL
  // needs it to itself. All locks last until the transaction ends, which makes
  // concurrent transactions serializable.
  const NodeType type = parsed.statement->type;
  const bool is_ddl = type == NodeType::kCreateTableStmt || type == NodeType::kDropTableStmt ||
                      type == NodeType::kCreateIndexStmt || type == NodeType::kDropIndexStmt ||
                      type == NodeType::kAlterTableStmt ||
                      type == NodeType::kCreateViewStmt || type == NodeType::kDropViewStmt;
  SLATE_RETURN_IF_ERROR(LockTable(
      txn, is_ddl ? LockMode::kExclusive : LockMode::kShared, kSysTablesOid));

  SLATE_ASSIGN_OR_RETURN(BoundStatement bound, Binder::Bind(parsed, engine_->catalog()));
  if (bound.parameter_count != parameters.size()) {
    return Status{StatusCode::kInvalidArgument,
                  "statement expects " + std::to_string(bound.parameter_count) +
                      " parameter(s) but " + std::to_string(parameters.size()) +
                      " were supplied"};
  }
  if (!bound.explain) {
    // In one order everywhere, so that two statements never wait for each other.
    std::set<table_oid_t> tables = bound.tables_read;
    tables.insert(bound.tables_written.begin(), bound.tables_written.end());
    for (const table_oid_t table : tables) {
      SLATE_RETURN_IF_ERROR(LockTable(txn,
                                      bound.tables_written.count(table) != 0
                                          ? LockMode::kExclusive
                                          : LockMode::kShared,
                                      table));
    }
  }

  ExecutionContext context;
  context.catalog = engine_->catalog();
  context.pool = engine_->pool();
  context.pool_log = engine_->log();
  context.transactions = transactions_;
  context.txn = txn;
  context.ddl = &ddl_;
  context.parameters = parameters;
  return slate::ExecuteStatement(bound, context);
}

Result<QueryResult> Connection::ExecuteLocked(std::string_view sql,
                                              const std::vector<Value>& parameters) {
  SLATE_RETURN_IF_ERROR(engine_->failure());
  SLATE_ASSIGN_OR_RETURN(ParseResult parsed, Parser::Parse(sql));

  // Transaction control is handled here rather than in the executor: BEGIN is a
  // statement about the SESSION, and the executor has no session.
  if (parsed.statement->type == NodeType::kTransactionStmt) {
    const auto* statement = static_cast<const TransactionStmt*>(parsed.statement);
    QueryResult result;
    switch (statement->action) {
      case TransactionAction::kBegin:    SLATE_RETURN_IF_ERROR(BeginLocked()); break;
      case TransactionAction::kCommit:   SLATE_RETURN_IF_ERROR(CommitLocked()); break;
      case TransactionAction::kRollback: SLATE_RETURN_IF_ERROR(RollbackLocked()); break;
    }
    return result;
  }

  // Autocommit: without an explicit transaction, the statement gets one of its
  // own and commits before returning. This is what makes a bare INSERT durable
  // without anyone typing COMMIT.
  const bool autocommit = txn_ == nullptr;
  Transaction* txn = autocommit ? transactions_->Begin() : txn_;
  const Savepoint before_statement{txn->context().prev_lsn, ddl_.created.size(),
                                   ddl_.dropped.size(), ddl_.renames};

  auto result = RunStatement(parsed, parameters, txn);
  if (result.ok()) {
    if (autocommit) SLATE_RETURN_IF_ERROR(CommitTransaction(txn));
    return result;
  }

  // A failed statement must not leave half its work behind. Inside an explicit
  // transaction only the statement is undone: the caller still decides about
  // the rest, and must not be able to COMMIT the half that did run. A deadlock
  // or a lock timeout is different: only giving up every lock resolves those.
  const bool lost = txn->IsAborted();
  Status undone;
  if (autocommit || lost) {
    txn_ = nullptr;
    undone = AbortTransaction(txn);
  } else {
    undone = UndoTo(txn, before_statement);
  }
  if (!undone.ok()) {
    return Status{undone.code(), "statement failed (" + result.status().ToString() +
                                     ") and could not be undone: " + undone.ToString()};
  }
  if (lost && !autocommit) {
    return Status{result.status().code(),
                  std::string{result.status().message()} +
                      "; the whole transaction was rolled back"};
  }
  return std::move(result).status();
}

Result<std::string> Connection::Explain(std::string_view sql) {
  // As a statement, so that the catalog is locked while the plan is made.
  SLATE_ASSIGN_OR_RETURN(const QueryResult result, Execute("EXPLAIN " + std::string{sql}));
  return std::string{result.rows.at(0).values.at(0).AsString()};
}

}  // namespace slate
