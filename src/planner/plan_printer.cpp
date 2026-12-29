// Renders bound expressions and logical plans as S-expressions.
//
// The same technique the AST printer uses, for the same reason: a printed plan
// is a compact, diffable statement of exactly what the binder decided. It is
// also what EXPLAIN will be built on.
#include "binder.h"

#include <string>

namespace slate {
namespace {

void PrintBound(const BoundExpr* expr, std::string* out) {
  if (expr == nullptr) {
    *out += "null";
    return;
  }
  switch (expr->kind) {
    case BoundExprType::kConstant: {
      const Value& value = static_cast<const BoundConstant*>(expr)->value;
      if (value.IsNull()) {
        *out += "NULL";
      } else if (value.type() == TypeId::kVarchar || value.type() == TypeId::kText) {
        *out += '\'';
        *out += value.ToString();
        *out += '\'';
      } else {
        *out += value.ToString();
      }
      break;
    }
    case BoundExprType::kColumnRef: {
      const auto* column = static_cast<const BoundColumnRef*>(expr);
      // Position, not name: this is the whole point of binding.
      *out += '#';
      *out += std::to_string(column->table_index);
      *out += '.';
      *out += std::to_string(column->column_index);
      break;
    }
    case BoundExprType::kAggregateRef:
      *out += "agg#";
      *out += std::to_string(static_cast<const BoundAggregateRef*>(expr)->index);
      break;
    case BoundExprType::kParameter:
      *out += '?';
      *out += std::to_string(static_cast<const BoundParameter*>(expr)->index);
      break;
    case BoundExprType::kBinaryOp: {
      const auto* binary = static_cast<const BoundBinaryOp*>(expr);
      *out += '(';
      *out += BinaryOpName(binary->op);
      *out += ' ';
      PrintBound(binary->left, out);
      *out += ' ';
      PrintBound(binary->right, out);
      *out += ')';
      break;
    }
    case BoundExprType::kUnaryOp: {
      const auto* unary = static_cast<const BoundUnaryOp*>(expr);
      *out += '(';
      *out += UnaryOpName(unary->op);
      *out += ' ';
      PrintBound(unary->operand, out);
      *out += ')';
      break;
    }
    case BoundExprType::kIsNull: {
      const auto* is_null = static_cast<const BoundIsNull*>(expr);
      *out += is_null->negated ? "(is-not-null " : "(is-null ";
      PrintBound(is_null->operand, out);
      *out += ')';
      break;
    }
    case BoundExprType::kBetween: {
      const auto* between = static_cast<const BoundBetween*>(expr);
      *out += between->negated ? "(not-between " : "(between ";
      PrintBound(between->value, out);
      *out += ' ';
      PrintBound(between->lower, out);
      *out += ' ';
      PrintBound(between->upper, out);
      *out += ')';
      break;
    }
    case BoundExprType::kInList: {
      const auto* in_list = static_cast<const BoundInList*>(expr);
      *out += in_list->negated ? "(not-in " : "(in ";
      PrintBound(in_list->value, out);
      for (const BoundExpr* item : in_list->items) {
        *out += ' ';
        PrintBound(item, out);
      }
      *out += ')';
      break;
    }
    case BoundExprType::kSubquery: {
      const auto* subquery = static_cast<const BoundSubquery*>(expr);
      *out += subquery->negated ? "(not-" : "(";
      switch (subquery->subquery_kind) {
        case SubqueryKind::kScalar: *out += "subquery "; break;
        case SubqueryKind::kExists: *out += "exists "; break;
        case SubqueryKind::kIn:     *out += "in-subquery "; break;
      }
      if (subquery->value != nullptr) {
        PrintBound(subquery->value, out);
        *out += ' ';
      }
      *out += ToSExpression(subquery->plan);
      for (const BoundExpr* outer : subquery->outer_values) {
        *out += " with ";
        PrintBound(outer, out);
      }
      *out += ')';
      break;
    }
    case BoundExprType::kOuterRef: {
      const auto* outer = static_cast<const BoundOuterRef*>(expr);
      *out += "(outer " + std::to_string(outer->index) + " " + std::string{outer->name} + ")";
      break;
    }
    case BoundExprType::kFunction: {
      const auto* function = static_cast<const BoundFunction*>(expr);
      *out += '(';
      *out += ScalarFunctionName(function->function);
      for (const BoundExpr* argument : function->arguments) {
        *out += ' ';
        PrintBound(argument, out);
      }
      if (function->function == ScalarFunction::kCast) {
        *out += ' ';
        *out += TypeText(function->type, function->length);
      }
      *out += ')';
      break;
    }
    case BoundExprType::kCase: {
      const auto* case_expr = static_cast<const BoundCase*>(expr);
      *out += "(case";
      if (case_expr->operand != nullptr) {
        *out += ' ';
        PrintBound(case_expr->operand, out);
      }
      for (const BoundCase::Branch& branch : case_expr->branches) {
        *out += " (when ";
        PrintBound(branch.when, out);
        *out += ' ';
        PrintBound(branch.then, out);
        *out += ')';
      }
      if (case_expr->else_result != nullptr) {
        *out += " (else ";
        PrintBound(case_expr->else_result, out);
        *out += ')';
      }
      *out += ')';
      break;
    }
  }
}

void PrintChildren(const LogicalOp* op, std::string* out) {
  for (const std::unique_ptr<LogicalOp>& child : op->children) {
    *out += ' ';
    *out += ToSExpression(child.get());
  }
}

}  // namespace

const char* ScalarFunctionName(ScalarFunction function) noexcept {
  switch (function) {
    case ScalarFunction::kCast:     return "cast";
    case ScalarFunction::kUpper:    return "upper";
    case ScalarFunction::kLower:    return "lower";
    case ScalarFunction::kLength:   return "length";
    case ScalarFunction::kSubstr:   return "substr";
    case ScalarFunction::kTrim:     return "trim";
    case ScalarFunction::kReplace:  return "replace";
    case ScalarFunction::kAbs:      return "abs";
    case ScalarFunction::kRound:    return "round";
    case ScalarFunction::kFloor:    return "floor";
    case ScalarFunction::kCeil:     return "ceil";
    case ScalarFunction::kCoalesce: return "coalesce";
    case ScalarFunction::kNullIf:   return "nullif";
    case ScalarFunction::kYear:     return "year";
    case ScalarFunction::kMonth:    return "month";
    case ScalarFunction::kDay:      return "day";
  }
  return "?";
}

std::string ToSExpression(const BoundExpr* expr) {
  std::string out;
  PrintBound(expr, &out);
  return out;
}

std::string ToSExpression(const LogicalOp* op) {
  if (op == nullptr) return "(null)";
  std::string out;

  switch (op->kind) {
    case LogicalOpType::kGet: {
      const auto* get = static_cast<const LogicalGet*>(op);
      out += "(get ";
      out += get->table->name;
      out += ')';
      return out;
    }
    case LogicalOpType::kIndexScan: {
      const auto* scan = static_cast<const LogicalIndexScan*>(op);
      out += "(index-scan ";
      out += scan->table->name;
      out += " using ";
      out += scan->index->name;
      if (scan->descending) out += " desc";
      if (scan->index_only) out += " index-only";
      if (scan->is_range()) {
        out += scan->lower_inclusive ? " [" : " (";
        if (scan->lower != nullptr) PrintBound(scan->lower, &out); else out += "-inf";
        out += ", ";
        if (scan->upper != nullptr) PrintBound(scan->upper, &out); else out += "+inf";
        out += scan->upper_inclusive ? "]" : ")";
      }
      for (const BoundExpr* value : scan->key_values) {
        out += ' ';
        PrintBound(value, &out);
      }
      if (scan->lower != nullptr) {
        out += scan->lower_inclusive ? " >=" : " >";
        out += ' ';
        PrintBound(scan->lower, &out);
      }
      if (scan->upper != nullptr) {
        out += scan->upper_inclusive ? " <=" : " <";
        out += ' ';
        PrintBound(scan->upper, &out);
      }
      out += ')';
      return out;
    }
    case LogicalOpType::kFilter: {
      const auto* filter = static_cast<const LogicalFilter*>(op);
      out += "(filter ";
      PrintBound(filter->predicate, &out);
      break;
    }
    case LogicalOpType::kProjection: {
      const auto* projection = static_cast<const LogicalProjection*>(op);
      out += "(project";
      for (const BoundExpr* expr : projection->expressions) {
        out += ' ';
        PrintBound(expr, &out);
      }
      break;
    }
    case LogicalOpType::kSort: {
      const auto* sort = static_cast<const LogicalSort*>(op);
      out += "(sort";
      for (const LogicalSort::SortKey& key : sort->keys) {
        out += ' ';
        PrintBound(key.expr, &out);
        if (key.descending) out += " desc";
      }
      break;
    }
    case LogicalOpType::kWindow: {
      const auto* window = static_cast<const LogicalWindow*>(op);
      out += "(window";
      for (const LogicalWindow::Function& function : window->functions) {
        out += " (";
        out += function.kind == WindowFunction::kAggregate
                   ? AggregateKindName(function.aggregate.kind)
                   : WindowFunctionName(function.kind);
        for (const BoundExpr* argument : function.arguments) {
          out += ' ';
          PrintBound(argument, &out);
        }
        const LogicalWindow::Window& over = window->windows[function.window];
        if (!over.partition_by.empty()) {
          out += " (partition";
          for (const BoundExpr* key : over.partition_by) {
            out += ' ';
            PrintBound(key, &out);
          }
          out += ')';
        }
        if (!over.order_by.empty()) {
          out += " (order";
          for (const LogicalSort::SortKey& key : over.order_by) {
            out += ' ';
            PrintBound(key.expr, &out);
            if (key.descending) out += " desc";
          }
          out += ')';
        }
        out += ')';
      }
      break;
    }
    case LogicalOpType::kLimit: {
      const auto* limit = static_cast<const LogicalLimit*>(op);
      out += "(limit ";
      out += limit->limit < 0 ? "all" : std::to_string(limit->limit);
      if (limit->offset > 0) {
        out += " offset ";
        out += std::to_string(limit->offset);
      }
      break;
    }
    case LogicalOpType::kJoin: {
      const auto* join = static_cast<const LogicalJoin*>(op);
      out += "(join:";
      out += JoinTypeName(join->join_type);
      if (join->condition != nullptr) {
        out += ' ';
        PrintBound(join->condition, &out);
      }
      break;
    }
    case LogicalOpType::kDistinct:
      out += "(distinct";
      break;
    case LogicalOpType::kDerived:
      out += "(derived";
      break;
    case LogicalOpType::kSetOp: {
      const auto* set = static_cast<const LogicalSetOp*>(op);
      out += '(';
      out += SetOpName(set->op);
      if (set->all) out += " ALL";
      break;
    }
    case LogicalOpType::kAggregate: {
      const auto* aggregate = static_cast<const LogicalAggregate*>(op);
      out += "(aggregate";
      if (!aggregate->group_keys.empty()) {
        out += " (by";
        for (const BoundExpr* key : aggregate->group_keys) {
          out += ' ';
          PrintBound(key, &out);
        }
        out += ')';
      }
      for (const LogicalAggregate::Aggregate& item : aggregate->aggregates) {
        out += " (";
        out += AggregateKindName(item.kind);
        if (item.distinct) out += " distinct";
        if (item.argument != nullptr) {
          out += ' ';
          PrintBound(item.argument, &out);
        }
        out += ')';
      }
      break;
    }
    case LogicalOpType::kInsert: {
      const auto* insert = static_cast<const LogicalInsert*>(op);
      out += "(insert ";
      out += insert->table->name;
      for (const std::vector<BoundExpr*>& row : insert->rows) {
        out += " (row";
        for (const BoundExpr* value : row) {
          out += ' ';
          PrintBound(value, &out);
        }
        out += ')';
      }
      break;
    }
    case LogicalOpType::kUpdate: {
      const auto* update = static_cast<const LogicalUpdate*>(op);
      out += "(update ";
      out += update->table->name;
      for (size_t i = 0; i < update->columns.size(); ++i) {
        out += " (set #";
        out += std::to_string(update->columns[i]);
        out += ' ';
        PrintBound(update->values[i], &out);
        out += ')';
      }
      break;
    }
    case LogicalOpType::kDelete: {
      const auto* remove = static_cast<const LogicalDelete*>(op);
      out += "(delete ";
      out += remove->table->name;
      break;
    }
    case LogicalOpType::kCreateTable: {
      const auto* create = static_cast<const LogicalCreateTable*>(op);
      out += "(create-table ";
      out += create->table;
      for (size_t i = 0; i < create->schema.column_count(); ++i) {
        const Column& column = create->schema.column(static_cast<column_id_t>(i));
        out += " (";
        out += column.name;
        out += ' ';
        out += TypeText(column.type, column.max_length);
        if (!column.nullable) out += " not-null";
        out += ')';
      }
      break;
    }
    case LogicalOpType::kCreateView:
      out += "(create-view ";
      out += static_cast<const LogicalCreateView*>(op)->view;
      break;
    case LogicalOpType::kDropView:
      out += "(drop-view ";
      out += static_cast<const LogicalDropView*>(op)->view;
      break;
    case LogicalOpType::kDropTable:
      out += "(drop-table ";
      out += static_cast<const LogicalDropTable*>(op)->table;
      break;
    case LogicalOpType::kAlterTable:
      out += "(alter-table ";
      out += static_cast<const LogicalAlterTable*>(op)->table->name;
      break;
    case LogicalOpType::kDropIndex:
      out += "(drop-index ";
      out += static_cast<const LogicalDropIndex*>(op)->index;
      break;
    case LogicalOpType::kCreateIndex: {
      const auto* create = static_cast<const LogicalCreateIndex*>(op);
      out += create->unique ? "(create-unique-index " : "(create-index ";
      out += create->index;
      out += " on ";
      out += create->table->name;
      for (column_id_t column : create->columns) {
        out += " #";
        out += std::to_string(column);
      }
      break;
    }
    case LogicalOpType::kTransaction: {
      switch (static_cast<const LogicalTransaction*>(op)->action) {
        case TransactionAction::kBegin:    out += "(begin"; break;
        case TransactionAction::kCommit:   out += "(commit"; break;
        case TransactionAction::kRollback: out += "(rollback"; break;
      }
      break;
    }
  }
  PrintChildren(op, &out);
  out += ')';
  return out;
}

}  // namespace slate
