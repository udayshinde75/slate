// Volcano-style execution: a tree of iterators, each pulling from its children.
//
// WHY THE ITERATOR MODEL. Every operator implements the same three-method
// interface -- Init, Next, and its own construction -- so operators compose
// without knowing about each other, and a query uses memory proportional to the
// pipeline depth rather than the result size. `SELECT * FROM huge LIMIT 10`
// reads ten rows, not the table, because Limit stops calling Next.
//
// The known cost is one virtual call per row per operator. Vectorised execution
// (a batch per Next rather than a row) is the standard answer and is a phase 15
// concern; the shape below does not have to change for it, because Next already
// returns "a thing or nothing" rather than a single row by contract.
#pragma once

#include <slate/status.h>
#include <slate/value.h>

#include "../concurrency/transaction_manager.h"
#include "../planner/binder.h"
#include "expression_evaluator.h"

#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace slate {

// One output row. Owned, because a projection's values are computed rather
// than borrowed from a page -- and a page's latch is long gone by the time the
// caller sees the row.
// One output row.
//
// STRING OWNERSHIP IS THE HARD PART. Each Value borrows a string_view, and a
// Row is moved constantly -- returned from Next, pushed into vectors, sorted.
// Two things would break the views:
//
//   * std::vector reallocating as strings are appended
//   * moving a std::string, which under SSO RELOCATES short strings
//
// A deque of unique_ptr<string> is stable against both: the deque never moves
// an element, and moving the Row moves pointers rather than characters. This is
// the third appearance of this hazard in the project -- the parser's SSO move,
// the scan's page-pin release, and this -- and the pattern is always a borrowed
// view outliving what it borrows from.
//
// The symptom here was memorable: every row of a five-row SELECT displayed
// fragments of the LAST string inserted.
struct Row {
  Row() = default;
  Row(Row&&) = default;
  Row& operator=(Row&&) = default;
  // MOVE-ONLY, deliberately. Copying a Row would duplicate its string storage
  // while the copied Values still pointed at the original's -- the exact bug
  // this ownership scheme exists to prevent. Making it a compile error is
  // better than making it a comment.
  Row(const Row&) = delete;
  Row& operator=(const Row&) = delete;

  std::vector<Value> values;
  std::deque<std::unique_ptr<std::string>> owned_strings;

  // Strings computed by expressions (`a || b`), as opposed to copied out of a
  // page. Same stability requirement, same container reasoning.
  std::deque<std::string> computed_strings;

  // Copies `text` into stable storage and returns a Value borrowing it.
  Value Own(std::string_view text) {
    owned_strings.push_back(std::make_unique<std::string>(text));
    return Value::Varchar(*owned_strings.back());
  }
};

// Everything an operator needs that is not its own configuration.
struct ExecutionContext {
  Catalog* catalog = nullptr;
  BufferPoolManager* pool = nullptr;
  TransactionManager* transactions = nullptr;
  Transaction* txn = nullptr;              // null outside an explicit transaction
  std::span<const Value> parameters;

  // Needed so a newly built index logs its pages. Not the same as `pool`: the
  // pool holds the log for the write-ahead rule, but an index needs to append
  // its own records.
  LogManager* pool_log = nullptr;

  // Where DDL records the storage it creates and discards, for whoever ends the
  // transaction. Null means nobody will: a DROP then frees its pages at once.
  DdlChanges* ddl = nullptr;

  // The CHECKs of every table the statement writes to. See BoundStatement.
  const std::map<table_oid_t, std::vector<BoundCheck>>* checks = nullptr;

  // Runs the statement's subqueries, or null when it has none.
  SubquerySource* subqueries = nullptr;
  std::span<const Value> outer_values;     // see EvalContext
};

class Executor {
 public:
  virtual ~Executor() = default;

  // Prepares the operator and its children. Separate from construction so that
  // a plan can be built once and executed many times.
  virtual Status Init() = 0;

  // Produces the next row, or nullopt at end of stream.
  virtual Result<std::optional<Row>> Next() = 0;

  // Gives back a row from Next that nothing refers to any more, for its memory
  // to be used again. Optional, and only worth it for one row after another:
  // threads that scan at once otherwise compete for the allocator at every row.
  virtual void TakeBack(Row&&) {}

  // Output column names, for the result header.
  [[nodiscard]] virtual const std::vector<std::string>& output_names() const = 0;
};

// The result of running a statement.
// Which join algorithm ran.
//
// Exposed because correctness tests CANNOT distinguish the two -- both produce
// identical results by definition, so a mutation forcing nested loops passes
// every equivalence test. Without this, nothing proves the hash path is ever
// taken, and it could silently stop being selected.
enum class JoinAlgorithm : uint8_t { kNone, kNestedLoop, kHash };

struct QueryResult {
  std::vector<std::string> column_names;
  std::vector<Row> rows;
  uint64_t rows_affected = 0;    // for INSERT/UPDATE/DELETE
  bool has_result_set = false;   // true for SELECT, false for DML and DDL
  JoinAlgorithm join_algorithm = JoinAlgorithm::kNone;

  [[nodiscard]] std::string ToString() const;
};

// Builds an operator tree from a logical plan and runs it to completion.
//
// Materialising every row is a deliberate simplification for now: it keeps the
// caller's life simple while the shape settles. The streaming interface above is
// what a cursor will use, and nothing here prevents that.
Result<QueryResult> Execute(const LogicalOp* plan, const ExecutionContext& context,
                            const std::vector<std::string>& output_names);

// Runs a bound statement, subqueries included. Each is run when it is first
// needed, and again only for outer values it has not seen.
Result<QueryResult> ExecuteStatement(const BoundStatement& bound,
                                     const ExecutionContext& context);

}  // namespace slate
