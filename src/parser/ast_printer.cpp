// Renders an AST as an S-expression.
//
// Debugging infrastructure, and the mechanism for golden tests: a printed tree
// is a compact, diffable statement of exactly what the parser decided, which is
// far easier to review than a set of assertions about node pointers.
#include "../common/macros.h"
#include "parser.h"

#include <string>

namespace slate {
namespace {

void PrintWindow(const WindowSpec& window, std::string* out);
void PrintExpr(const Expr* expr, std::string* out);

void PrintSelect(const SelectStmt* stmt, std::string* out);

void PrintTableRef(const TableRef* ref, std::string* out) {
  if (ref == nullptr) return;
  if (ref->type == NodeType::kTableRef) {
    const auto* base = static_cast<const BaseTableRef*>(ref);
    *out += std::string{base->table};
    if (!base->alias.empty()) {
      *out += " AS ";
      *out += std::string{base->alias};
    }
    return;
  }
  if (ref->type == NodeType::kSubqueryRef) {
    const auto* subquery = static_cast<const SubqueryRef*>(ref);
    PrintSelect(subquery->query, out);
    if (!subquery->alias.empty()) *out += " AS " + std::string{subquery->alias};
    return;
  }
  const auto* join = static_cast<const JoinRef*>(ref);
  *out += "(join:";
  *out += JoinTypeName(join->join_type);
  *out += ' ';
  PrintTableRef(join->left, out);
  *out += ' ';
  PrintTableRef(join->right, out);
  if (join->condition != nullptr) {
    *out += " on ";
    PrintExpr(join->condition, out);
  }
  *out += ')';
}

void PrintExpr(const Expr* expr, std::string* out) {
  if (expr == nullptr) {
    *out += "null";
    return;
  }
  switch (expr->type) {
    case NodeType::kLiteral: {
      const auto* literal = static_cast<const LiteralExpr*>(expr);
      if (literal->value.IsNull()) {
        *out += "NULL";
      } else if (literal->value.type() == TypeId::kVarchar) {
        *out += '\'';
        *out += literal->value.ToString();
        *out += '\'';
      } else {
        *out += literal->value.ToString();
      }
      break;
    }
    case NodeType::kColumnRef: {
      const auto* column = static_cast<const ColumnRefExpr*>(expr);
      if (!column->table.empty()) {
        *out += std::string{column->table};
        *out += '.';
      }
      *out += std::string{column->column};
      break;
    }
    case NodeType::kStar: {
      const auto* star = static_cast<const StarExpr*>(expr);
      if (!star->table.empty()) {
        *out += std::string{star->table};
        *out += '.';
      }
      *out += '*';
      break;
    }
    case NodeType::kParameter:
      *out += '?';
      *out += std::to_string(static_cast<const ParameterExpr*>(expr)->index);
      break;
    case NodeType::kBinaryOp: {
      const auto* binary = static_cast<const BinaryOpExpr*>(expr);
      *out += '(';
      *out += BinaryOpName(binary->op);
      *out += ' ';
      PrintExpr(binary->left, out);
      *out += ' ';
      PrintExpr(binary->right, out);
      *out += ')';
      break;
    }
    case NodeType::kUnaryOp: {
      const auto* unary = static_cast<const UnaryOpExpr*>(expr);
      *out += '(';
      *out += UnaryOpName(unary->op);
      *out += ' ';
      PrintExpr(unary->operand, out);
      *out += ')';
      break;
    }
    case NodeType::kIsNull: {
      const auto* is_null = static_cast<const IsNullExpr*>(expr);
      *out += is_null->negated ? "(is-not-null " : "(is-null ";
      PrintExpr(is_null->operand, out);
      *out += ')';
      break;
    }
    case NodeType::kBetween: {
      const auto* between = static_cast<const BetweenExpr*>(expr);
      *out += between->negated ? "(not-between " : "(between ";
      PrintExpr(between->value, out);
      *out += ' ';
      PrintExpr(between->lower, out);
      *out += ' ';
      PrintExpr(between->upper, out);
      *out += ')';
      break;
    }
    case NodeType::kInList: {
      const auto* in_list = static_cast<const InListExpr*>(expr);
      *out += in_list->negated ? "(not-in " : "(in ";
      PrintExpr(in_list->value, out);
      for (const Expr* item : in_list->items) {
        *out += ' ';
        PrintExpr(item, out);
      }
      *out += ')';
      break;
    }
    case NodeType::kCase: {
      const auto* case_expr = static_cast<const CaseExpr*>(expr);
      *out += "(case";
      if (case_expr->operand != nullptr) {
        *out += ' ';
        PrintExpr(case_expr->operand, out);
      }
      for (const CaseExpr::Branch& branch : case_expr->branches) {
        *out += " (when ";
        PrintExpr(branch.when, out);
        *out += ' ';
        PrintExpr(branch.then, out);
        *out += ')';
      }
      if (case_expr->else_result != nullptr) {
        *out += " (else ";
        PrintExpr(case_expr->else_result, out);
        *out += ')';
      }
      *out += ')';
      break;
    }
    case NodeType::kCast: {
      const auto* cast = static_cast<const CastExpr*>(expr);
      *out += "(cast ";
      PrintExpr(cast->operand, out);
      *out += ' ';
      *out += TypeText(cast->target, cast->length);
      *out += ')';
      break;
    }
    case NodeType::kFunctionCall: {
      const auto* call = static_cast<const FunctionCallExpr*>(expr);
      *out += '(';
      *out += std::string{call->name};
      if (call->distinct) *out += " distinct";
      if (call->star) {
        *out += " *";
      } else {
        for (const Expr* argument : call->arguments) {
          *out += ' ';
          PrintExpr(argument, out);
        }
      }
      if (call->over != nullptr) PrintWindow(*call->over, out);
      *out += ')';
      break;
    }
    default:
      *out += "<expr>";
      break;
  }
}

void PrintWindow(const WindowSpec& window, std::string* out) {
  *out += " (over";
  if (!window.partition_by.empty()) {
    *out += " (partition";
    for (const Expr* key : window.partition_by) {
      *out += ' ';
      PrintExpr(key, out);
    }
    *out += ')';
  }
  if (!window.order_by.empty()) {
    *out += " (order";
    for (const OrderByItem& item : window.order_by) {
      *out += ' ';
      PrintExpr(item.expr, out);
      if (item.descending) *out += " desc";
    }
    *out += ')';
  }
  // Two calls are the same one if they print alike, so nothing may be left out.
  const WindowFrame& frame = window.frame;
  *out += frame.rows ? " (rows" : " (range";
  for (const auto& [bound, offset] : {std::pair{frame.start, frame.start_offset},
                                      std::pair{frame.end, frame.end_offset}}) {
    *out += ' ';
    if (offset != nullptr) PrintExpr(offset, out);
    switch (bound) {
      case WindowFrame::Bound::kUnboundedPreceding: *out += "first"; break;
      case WindowFrame::Bound::kPreceding:          *out += "-preceding"; break;
      case WindowFrame::Bound::kCurrentRow:         *out += "current"; break;
      case WindowFrame::Bound::kFollowing:          *out += "-following"; break;
      case WindowFrame::Bound::kUnboundedFollowing: *out += "last"; break;
    }
  }
  *out += "))";
}

void PrintSelect(const SelectStmt* stmt, std::string* out) {
  for (const CommonTable& table : stmt->with) {
    *out += "(with " + std::string{table.name} + ' ';
    PrintSelect(table.query, out);
    *out += ") ";
  }
  if (stmt->set_op != SetOp::kNone) {
    *out += '(';
    *out += SetOpName(stmt->set_op);
    *out += stmt->set_all ? " ALL " : " ";
    PrintSelect(stmt->left, out);
    *out += ' ';
    PrintSelect(stmt->right, out);
    *out += ')';
    return;
  }
  *out += "(select";
  if (stmt->distinct) *out += " distinct";
  for (const SelectItem& item : stmt->select_list) {
    *out += ' ';
    PrintExpr(item.expr, out);
    if (!item.alias.empty()) {
      *out += " as ";
      *out += std::string{item.alias};
    }
  }
  if (stmt->from != nullptr) {
    *out += " (from ";
    PrintTableRef(stmt->from, out);
    *out += ')';
  }
  if (stmt->where != nullptr) {
    *out += " (where ";
    PrintExpr(stmt->where, out);
    *out += ')';
  }
  if (!stmt->group_by.empty()) {
    *out += " (group";
    for (const Expr* expr : stmt->group_by) {
      *out += ' ';
      PrintExpr(expr, out);
    }
    *out += ')';
  }
  if (stmt->having != nullptr) {
    *out += " (having ";
    PrintExpr(stmt->having, out);
    *out += ')';
  }
  if (!stmt->order_by.empty()) {
    *out += " (order";
    for (const OrderByItem& item : stmt->order_by) {
      *out += ' ';
      PrintExpr(item.expr, out);
      if (item.descending) *out += " desc";
    }
    *out += ')';
  }
  if (stmt->limit != nullptr) {
    *out += " (limit ";
    PrintExpr(stmt->limit, out);
    *out += ')';
  }
  if (stmt->offset != nullptr) {
    *out += " (offset ";
    PrintExpr(stmt->offset, out);
    *out += ')';
  }
  *out += ')';
}

}  // namespace

std::string ToSExpression(const Expr* expr) {
  std::string out;
  PrintExpr(expr, &out);
  return out;
}

std::string ToSExpression(const Statement* statement) {
  std::string out;
  if (statement == nullptr) return "(null)";

  switch (statement->type) {
    case NodeType::kSelectStmt:
      PrintSelect(static_cast<const SelectStmt*>(statement), &out);
      break;
    case NodeType::kInsertStmt: {
      const auto* stmt = static_cast<const InsertStmt*>(statement);
      out += "(insert ";
      out += std::string{stmt->table};
      for (std::string_view column : stmt->columns) {
        out += ' ';
        out += std::string{column};
      }
      if (stmt->source != nullptr) {
        out += " (source ";
        PrintSelect(stmt->source, &out);
        out += ')';
      }
      for (const std::span<Expr*>& row : stmt->rows) {
        out += " (row";
        for (const Expr* value : row) {
          out += ' ';
          PrintExpr(value, &out);
        }
        out += ')';
      }
      out += ')';
      break;
    }
    case NodeType::kUpdateStmt: {
      const auto* stmt = static_cast<const UpdateStmt*>(statement);
      out += "(update ";
      out += std::string{stmt->table};
      for (const UpdateStmt::Assignment& assignment : stmt->assignments) {
        out += " (set ";
        out += std::string{assignment.column};
        out += ' ';
        PrintExpr(assignment.value, &out);
        out += ')';
      }
      if (stmt->where != nullptr) {
        out += " (where ";
        PrintExpr(stmt->where, &out);
        out += ')';
      }
      out += ')';
      break;
    }
    case NodeType::kDeleteStmt: {
      const auto* stmt = static_cast<const DeleteStmt*>(statement);
      out += "(delete ";
      out += std::string{stmt->table};
      if (stmt->where != nullptr) {
        out += " (where ";
        PrintExpr(stmt->where, &out);
        out += ')';
      }
      out += ')';
      break;
    }
    case NodeType::kCreateTableStmt: {
      const auto* stmt = static_cast<const CreateTableStmt*>(statement);
      out += "(create-table ";
      out += std::string{stmt->table};
      for (const ColumnDef& column : stmt->columns) {
        out += " (";
        out += std::string{column.name};
        out += ' ';
        out += TypeText(column.type, column.length);
        if (!column.nullable) out += " not-null";
        if (column.primary_key) out += " pk";
        if (column.unique) out += " unique";
        if (column.default_value != nullptr) {
          out += " default ";
          PrintExpr(column.default_value, &out);
        }
        out += ')';
      }
      for (std::string_view column : stmt->primary_key) {
        out += " (pk ";
        out += std::string{column};
        out += ')';
      }
      for (const ConstraintDef& constraint : stmt->constraints) {
        if (!constraint.check.empty()) {
          out += " (check " + std::string{constraint.check} + ")";
          continue;
        }
        out += " (foreign-key";
        for (std::string_view column : constraint.columns) out += " " + std::string{column};
        out += " -> " + std::string{constraint.ref_table};
        for (std::string_view column : constraint.ref_columns) out += " " + std::string{column};
        out += ')';
      }
      out += ')';
      break;
    }
    case NodeType::kDropTableStmt:
      out += "(drop-table ";
      out += std::string{static_cast<const DropTableStmt*>(statement)->table};
      out += ')';
      break;
    case NodeType::kAlterTableStmt:
      out += "(alter-table ";
      out += std::string{static_cast<const AlterTableStmt*>(statement)->table};
      out += ')';
      break;
    case NodeType::kCreateViewStmt: {
      const auto* stmt = static_cast<const CreateViewStmt*>(statement);
      out += "(create-view " + std::string{stmt->view} + " " + ToSExpression(stmt->query) + ")";
      break;
    }
    case NodeType::kDropViewStmt:
      out += "(drop-view " + std::string{static_cast<const DropViewStmt*>(statement)->view} + ")";
      break;
    case NodeType::kDropIndexStmt:
      out += "(drop-index ";
      out += std::string{static_cast<const DropIndexStmt*>(statement)->index};
      out += ')';
      break;
    case NodeType::kCreateIndexStmt: {
      const auto* stmt = static_cast<const CreateIndexStmt*>(statement);
      out += stmt->unique ? "(create-unique-index " : "(create-index ";
      out += std::string{stmt->index};
      out += " on ";
      out += std::string{stmt->table};
      for (std::string_view column : stmt->columns) {
        out += ' ';
        out += std::string{column};
      }
      out += ')';
      break;
    }
    case NodeType::kTransactionStmt: {
      const auto* stmt = static_cast<const TransactionStmt*>(statement);
      switch (stmt->action) {
        case TransactionAction::kBegin:    out += "(begin)"; break;
        case TransactionAction::kCommit:   out += "(commit)"; break;
        case TransactionAction::kRollback: out += "(rollback)"; break;
      }
      break;
    }
    case NodeType::kExplainStmt: {
      const auto* stmt = static_cast<const ExplainStmt*>(statement);
      out += stmt->analyze ? "(explain-analyze " : "(explain ";
      out += ToSExpression(stmt->statement);
      out += ')';
      break;
    }
    default:
      out += "<statement>";
      break;
  }
  return out;
}

}  // namespace slate
