#include "database.h"

#include "../common/macros.h"
#include "../engine/engine.h"
#include "../planner/binder.h"

namespace slate {

Result<std::unique_ptr<Database>> Database::Open(const std::filesystem::path& path,
                                                 const DatabaseOptions& options) {
  auto database = std::unique_ptr<Database>(new Database());

  EngineOptions engine_options;
  engine_options.buffer_pool.pool_bytes = options.buffer_pool_bytes;
  engine_options.sync_mode = options.synchronous ? SyncMode::kFull : SyncMode::kNone;
  SLATE_ASSIGN_OR_RETURN(database->engine_, Engine::Open(path, engine_options));

  database->locks_ = std::make_unique<LockManager>();
  database->locks_->StartDeadlockDetection(std::chrono::milliseconds(100));
  database->transactions_ = std::make_unique<TransactionManager>(
      database->locks_.get(), database->engine_->log(), database->engine_->pool());
  database->transactions_->set_next_txn_id(database->engine_->next_txn_id());
  database->transactions_->set_index_undo([engine = database->engine_.get()](
      const LogRecord& record) { return engine->UndoIndexRecord(record); });
  return database;
}

Database::~Database() {
  if (!closed_) (void)Close();
  // Order matters and is stated once, here, rather than at every call site:
  // transactions reference the lock manager, and the engine flushes through the
  // log it owns.
  transactions_.reset();
  if (locks_) locks_->StopDeadlockDetection();
  locks_.reset();
  engine_.reset();
}

Status Database::Close() {
  if (closed_) return Status::Ok();
  closed_ = true;
  if (locks_) locks_->StopDeadlockDetection();
  if (engine_ && transactions_) engine_->set_next_txn_id(transactions_->next_txn_id());
  return engine_ ? engine_->Close() : Status::Ok();
}

Result<std::unique_ptr<Connection>> Database::Connect() {
  if (closed_) return Status{StatusCode::kInvalidArgument, "the database is closed"};
  return std::unique_ptr<Connection>(
      new Connection(this, engine_.get(), locks_.get(), transactions_.get()));
}

Connection::~Connection() {
  // An open transaction at destruction is abandoned work, and rolling it back
  // is the only safe reading of that.
  if (txn_ != nullptr) (void)Rollback();
}

Status Connection::Begin() {
  if (txn_ != nullptr) {
    return Status{StatusCode::kInvalidArgument, "a transaction is already open"};
  }
  txn_ = transactions_->Begin();
  return Status::Ok();
}

Status Connection::Commit() {
  if (txn_ == nullptr) return Status{StatusCode::kInvalidArgument, "no transaction is open"};
  Transaction* txn = txn_;
  txn_ = nullptr;   // cleared FIRST: Commit destroys the transaction
  return transactions_->Commit(txn);
}

Status Connection::Rollback() {
  if (txn_ == nullptr) return Status{StatusCode::kInvalidArgument, "no transaction is open"};
  Transaction* txn = txn_;
  txn_ = nullptr;
  return transactions_->Abort(txn);
}

Result<QueryResult> Connection::RunStatement(const BoundStatement& bound,
                                             const std::vector<Value>& parameters) {
  // Autocommit: without an explicit transaction, the statement gets one of its
  // own and commits before returning. This is what makes a bare INSERT durable
  // without anyone typing COMMIT.
  const bool autocommit = txn_ == nullptr;
  Transaction* txn = autocommit ? transactions_->Begin() : txn_;

  ExecutionContext context;
  context.catalog = engine_->catalog();
  context.pool = engine_->pool();
  context.pool_log = engine_->log();
  context.transactions = transactions_;
  context.txn = txn;
  context.parameters = parameters;

  const lsn_t before_statement = txn->context().prev_lsn;
  auto result = slate::ExecuteStatement(bound, context);
  if (!result.ok()) {
    // A failed statement must not leave half its work behind. Inside an explicit
    // transaction only the statement is undone: the caller still decides about
    // the rest, and must not be able to COMMIT the half that did run.
    const Status undone = autocommit ? transactions_->Abort(txn)
                                     : transactions_->RollbackTo(txn, before_statement);
    // Failing to undo is the worse news: the data may now be inconsistent.
    if (!undone.ok()) {
      return Status{undone.code(), "statement failed (" + result.status().ToString() +
                                       ") and could not be undone: " + undone.ToString()};
    }
    return std::move(result).status();
  }
  if (autocommit) SLATE_RETURN_IF_ERROR(transactions_->Commit(txn));
  return result;
}

Result<QueryResult> Connection::Execute(std::string_view sql,
                                        const std::vector<Value>& parameters) {
  SLATE_ASSIGN_OR_RETURN(ParseResult parsed, Parser::Parse(sql));

  // Transaction control is handled here rather than in the executor: BEGIN is a
  // statement about the SESSION, and the executor has no session.
  if (parsed.statement->type == NodeType::kTransactionStmt) {
    const auto* statement = static_cast<const TransactionStmt*>(parsed.statement);
    QueryResult result;
    switch (statement->action) {
      case TransactionAction::kBegin:    SLATE_RETURN_IF_ERROR(Begin()); break;
      case TransactionAction::kCommit:   SLATE_RETURN_IF_ERROR(Commit()); break;
      case TransactionAction::kRollback: SLATE_RETURN_IF_ERROR(Rollback()); break;
    }
    return result;
  }

  SLATE_ASSIGN_OR_RETURN(BoundStatement bound, Binder::Bind(parsed, engine_->catalog()));
  if (bound.parameter_count != parameters.size()) {
    return Status{StatusCode::kInvalidArgument,
                  "statement expects " + std::to_string(bound.parameter_count) +
                      " parameter(s) but " + std::to_string(parameters.size()) +
                      " were supplied"};
  }
  return RunStatement(bound, parameters);
}

Result<std::string> Connection::Explain(std::string_view sql) {
  SLATE_ASSIGN_OR_RETURN(ParseResult parsed, Parser::Parse(sql));
  SLATE_ASSIGN_OR_RETURN(BoundStatement bound, Binder::Bind(parsed, engine_->catalog()));
  return ToSExpression(bound.plan.get());
}

}  // namespace slate
