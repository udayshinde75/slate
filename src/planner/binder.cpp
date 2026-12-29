#include "binder.h"

#include "../common/stack_guard.h"
#include "../common/macros.h"
#include "../common/value_cast.h"
#include "cost_model.h"

#include <algorithm>
#include <cctype>
#include <set>
#include <string>

namespace slate {
namespace {

bool IEquals(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

bool IsAggregateName(std::string_view name) {
  return IEquals(name, "count") || IEquals(name, "sum") || IEquals(name, "avg") ||
         IEquals(name, "min") || IEquals(name, "max");
}

// What CAST can do, beyond what a column accepts without being asked.
bool IsCastable(TypeId from, TypeId to) {
  if (IsAssignable(from, to) || IsVariableLength(from) || IsVariableLength(to)) return true;
  if (from == TypeId::kBoolean) return IsNumeric(to);
  return to == TypeId::kBoolean && (from == TypeId::kInteger || from == TypeId::kBigInt);
}

}  // namespace

Result<BoundStatement> Binder::BindForcingIndexes(const ParseResult& parsed,
                                                  Catalog* catalog) {
  SLATE_CHECK(catalog != nullptr, "the binder needs a catalog");
  BoundStatement out;
  out.parameter_count = parsed.parameter_count;
  Binder binder(&out, catalog, /*force_indexes=*/true);
  SLATE_ASSIGN_OR_RETURN(out.plan, binder.BindStatement(parsed.statement));
  return out;
}

Result<BoundStatement> Binder::Bind(const ParseResult& parsed, Catalog* catalog) {
  SLATE_CHECK(catalog != nullptr, "the binder needs a catalog");
  BoundStatement out;
  out.parameter_count = parsed.parameter_count;

  Binder binder(&out, catalog);
  SLATE_ASSIGN_OR_RETURN(out.plan, binder.BindStatement(parsed.statement));
  return out;
}

Result<TableInfo*> Binder::ResolveTable(std::string_view name) {
  TableInfo* table = catalog_->GetTable(name);
  if (table == nullptr) {
    if (catalog_->GetView(name) != nullptr) {
      return Status{StatusCode::kBindError, "'" + std::string{name} + "' is a view, not a table"};
    }
    return Status{StatusCode::kBindError, "no such table: " + std::string{name}};
  }
  out_->tables_read.insert(table->oid);
  return table;
}

Result<TableInfo*> Binder::ResolveWritableTable(std::string_view name) {
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveTable(name));
  if (IsSystemTable(table->name)) {
    return Status{StatusCode::kBindError,
                  "'" + table->name + "' is a system table and cannot be changed directly"};
  }
  out_->tables_written.insert(table->oid);
  return table;
}

Result<const Expr*> Binder::ResolveOutputReference(const Expr* expr, const SelectStmt* stmt,
                                                   bool columns_first) {
  if (expr->type == NodeType::kLiteral) {
    const Value& value = static_cast<const LiteralExpr*>(expr)->value;
    if (value.IsNull() || value.type() != TypeId::kBigInt) return expr;
    int64_t remaining = value.AsBigInt();
    for (const SelectItem& item : stmt->select_list) {
      if (remaining < 1) break;
      if (item.expr->type != NodeType::kStar) {
        if (--remaining == 0) return static_cast<const Expr*>(item.expr);
        continue;
      }
      const auto* star = static_cast<const StarExpr*>(item.expr);
      for (const ScopeEntry& entry : scope_) {
        if (!star->table.empty() && !IEquals(entry.name, star->table)) continue;
        const auto width = static_cast<int64_t>(entry.table->schema.column_count());
        if (remaining > width) {
          remaining -= width;
          continue;
        }
        auto* column = out_->arena.Make<ColumnRefExpr>();
        column->type = NodeType::kColumnRef;
        column->table = out_->arena.CopyString(entry.name);
        column->column = entry.table->schema.column(static_cast<column_id_t>(remaining - 1)).name;
        column->ordinal = static_cast<int32_t>(entry.column_offset + remaining - 1);
        return static_cast<const Expr*>(column);
      }
    }
    return Status{StatusCode::kBindError, "position " + std::to_string(value.AsBigInt()) +
                                              " is not in the select list"};
  }
  if (expr->type != NodeType::kColumnRef) return expr;
  const auto* column = static_cast<const ColumnRefExpr*>(expr);
  if (!column->table.empty()) return expr;
  if (columns_first) {
    for (const ScopeEntry& entry : scope_) {
      if (entry.table->schema.ColumnIndex(column->column).ok()) return expr;
    }
  }
  for (const SelectItem& item : stmt->select_list) {
    if (!item.alias.empty() && IEquals(item.alias, column->column)) {
      return static_cast<const Expr*>(item.expr);
    }
  }
  return expr;
}

Status Binder::ConvertLiteral(TypeId target, BoundExpr* expr) const {
  if (target != TypeId::kDate && target != TypeId::kTimestamp) return Status::Ok();
  if (expr->kind != BoundExprType::kConstant || !IsVariableLength(expr->type)) return Status::Ok();
  auto* constant = static_cast<BoundConstant*>(expr);
  // As a timestamp where it carries a time: `day < '2026-01-01 12:00'` is not
  // the same question as `day < '2026-01-01'`.
  if (target == TypeId::kDate && !ParseDate(constant->value.AsString()).has_value() &&
      ParseTimestamp(constant->value.AsString()).has_value()) {
    target = TypeId::kTimestamp;
  }
  auto converted = CastValue(constant->value, target);
  if (!converted.ok()) return Status{StatusCode::kBindError, converted.status().message()};
  constant->value = converted.value();
  constant->type = target;
  return Status::Ok();
}

bool Binder::IsRowIndependent(const BoundExpr* expr) {
  if (expr == nullptr) return true;
  switch (expr->kind) {
    case BoundExprType::kConstant:
    case BoundExprType::kParameter:
    case BoundExprType::kOuterRef:
      return true;
    case BoundExprType::kSubquery: {
      const auto* subquery = static_cast<const BoundSubquery*>(expr);
      return IsRowIndependent(subquery->value) &&
             std::all_of(subquery->outer_values.begin(), subquery->outer_values.end(),
                         IsRowIndependent);
    }
    case BoundExprType::kBinaryOp: {
      const auto* binary = static_cast<const BoundBinaryOp*>(expr);
      return IsRowIndependent(binary->left) && IsRowIndependent(binary->right);
    }
    case BoundExprType::kUnaryOp:
      return IsRowIndependent(static_cast<const BoundUnaryOp*>(expr)->operand);
    case BoundExprType::kFunction: {
      const auto& arguments = static_cast<const BoundFunction*>(expr)->arguments;
      return std::all_of(arguments.begin(), arguments.end(), IsRowIndependent);
    }
    default:
      return false;   // conservative: the cost of a wrong no is a slower scan
  }
}

// --- type rules ------------------------------------------------------------

TypeId Binder::CommonType(TypeId left, TypeId right) {
  if (left == right) return left;
  // A NULL literal has no type of its own; it takes the other side's.
  if (left == TypeId::kInvalid) return right;
  if (right == TypeId::kInvalid) return left;

  // Numeric promotion lattice: INTEGER -> BIGINT -> DECIMAL -> FLOAT -> DOUBLE,
  // where a FLOAT is too narrow to stand for a DECIMAL.
  if (left == TypeId::kDecimal && right == TypeId::kFloat) return TypeId::kDouble;
  if (left == TypeId::kFloat && right == TypeId::kDecimal) return TypeId::kDouble;
  auto rank = [](TypeId type) -> int {
    switch (type) {
      case TypeId::kBoolean: return 1;
      case TypeId::kInteger: return 2;
      case TypeId::kDate:    return 2;
      case TypeId::kBigInt:  return 3;
      case TypeId::kTimestamp: return 3;
      case TypeId::kDecimal: return 4;
      case TypeId::kFloat:   return 5;
      case TypeId::kDouble:  return 6;
      default:               return 0;
    }
  };
  const int left_rank = rank(left);
  const int right_rank = rank(right);
  if (left_rank > 0 && right_rank > 0) return left_rank >= right_rank ? left : right;

  // Strings are comparable with each other but never with numbers. Refusing
  // implicit string/number coercion is deliberate: it is the source of a
  // whole class of silently-wrong results in engines that allow it.
  if (IsVariableLength(left) && IsVariableLength(right)) return TypeId::kVarchar;
  return TypeId::kInvalid;
}

bool Binder::IsComparisonOp(BinaryOp op) {
  switch (op) {
    case BinaryOp::kEquals:
    case BinaryOp::kNotEquals:
    case BinaryOp::kLess:
    case BinaryOp::kLessEqual:
    case BinaryOp::kGreater:
    case BinaryOp::kGreaterEqual:
    case BinaryOp::kLike:
      return true;
    default:
      return false;
  }
}

bool Binder::IsLogicalOp(BinaryOp op) {
  return op == BinaryOp::kAnd || op == BinaryOp::kOr;
}

Result<int64_t> Binder::ConstantInteger(const BoundExpr* expr) {
  if (expr->kind != BoundExprType::kConstant) {
    return Status{StatusCode::kBindError, "expected a constant integer"};
  }
  const Value& value = static_cast<const BoundConstant*>(expr)->value;
  auto as_int = value.GetBigInt();
  if (!as_int.ok()) {
    return Status{StatusCode::kBindError, "expected an integer, got " +
                                              std::string{TypeName(value.type())}};
  }
  if (as_int.value() < 0) {
    return Status{StatusCode::kBindError, "LIMIT and OFFSET cannot be negative"};
  }
  return as_int.value();
}

// --- expressions -----------------------------------------------------------

Result<BoundColumnRef*> Binder::BindLocalColumn(const ColumnRefExpr* expr) {
  const ScopeEntry* found = nullptr;
  column_id_t column_index = 0;
  size_t matches = 0;
  std::string candidates;

  for (const ScopeEntry& entry : scope_) {
    // Qualified references only consider the named table.
    if (!expr->table.empty() && !IEquals(entry.name, expr->table)) continue;
    const size_t columns = entry.table->schema.column_count();
    for (size_t i = 0; i < columns; ++i) {
      if (expr->ordinal >= 0
              ? entry.column_offset + i != static_cast<size_t>(expr->ordinal)
              : !IEquals(entry.table->schema.column(static_cast<column_id_t>(i)).name,
                         expr->column)) {
        continue;
      }
      ++matches;
      found = &entry;
      column_index = static_cast<column_id_t>(i);
      // Naming the candidates is the difference between a usable error and a
      // puzzle.
      if (!candidates.empty()) candidates += " and ";
      candidates += entry.name.empty() ? "a subquery" : entry.name;
    }
  }
  if (matches == 0) return static_cast<BoundColumnRef*>(nullptr);
  if (matches > 1) {
    return Status{StatusCode::kBindError, "column '" + std::string{expr->column} +
                                              "' is ambiguous: it appears in " + candidates};
  }

  const Column& column = found->table->schema.column(column_index);
  auto* node = Make<BoundColumnRef>(BoundExprType::kColumnRef, column.type);
  node->table_index = found->index;
  // Flat position in the (possibly joined) row -- see ScopeEntry::column_offset.
  node->column_index = static_cast<column_id_t>(found->column_offset + column_index);
  // An outer join's nullable side can produce NULL even for a NOT NULL column.
  node->nullable = column.nullable || found->nullable_side;
  node->name = expr->column;
  return node;
}

Result<BoundExpr*> Binder::BindColumnRef(const ColumnRefExpr* expr) {
  SLATE_ASSIGN_OR_RETURN(BoundColumnRef* local, BindLocalColumn(expr));
  if (local != nullptr) return static_cast<BoundExpr*>(local);

  // Distinguish "no such table in this query" from "no such column in it".
  const bool table_in_scope =
      expr->table.empty() ||
      std::any_of(scope_.begin(), scope_.end(),
                  [&](const ScopeEntry& e) { return IEquals(e.name, expr->table); });
  Status not_found{StatusCode::kBindError,
                   table_in_scope
                       ? "no such column: " + std::string{expr->column}
                       : "no table named '" + std::string{expr->table} + "' in this query"};
  // A table here hides one of the same name further out.
  if (!expr->table.empty() && table_in_scope) return not_found;
  return BindOuterColumn(expr, std::move(not_found));
}

Result<BoundExpr*> Binder::BindOuterColumn(const ColumnRefExpr* expr, Status not_found) {
  Correlation* link = correlation_;
  if (link == nullptr) return not_found;

  // Bound as the enclosing query would bind it, which is where its value will be
  // worked out: under that query's grouping rules, and looking further out still
  // if it is not there either.
  SwapState(link->outer);
  correlation_ = link->parent;
  auto bound = BindExpr(expr);
  correlation_ = link;
  SwapState(link->outer);
  if (!bound.ok()) {
    const std::string_view message = bound.status().message();
    const bool absent = message.starts_with("no such column") || message.starts_with("no table");
    return absent ? not_found : bound.status();
  }

  const std::string form = ToSExpression(bound.value());
  size_t index = 0;
  while (index < link->forms.size() && link->forms[index] != form) ++index;
  if (index == link->forms.size()) {
    link->forms.push_back(form);
    link->values.push_back(bound.value());
  }
  ++link->refs;
  auto* node = Make<BoundOuterRef>(BoundExprType::kOuterRef, bound.value()->type);
  node->index = static_cast<uint32_t>(index);
  node->name = expr->column;
  node->nullable = bound.value()->nullable;
  return static_cast<BoundExpr*>(node);
}

void Binder::SwapState(QueryState* other) {
  std::swap(scope_, other->scope);
  std::swap(aggregate_, other->aggregate);
  std::swap(group_key_forms_, other->group_key_forms);
  std::swap(aggregate_forms_, other->aggregate_forms);
  std::swap(group_key_types_, other->group_key_types);
  std::swap(in_aggregate_argument_, other->in_aggregate_argument);
  std::swap(windows_, other->windows);
}

Result<std::unique_ptr<LogicalOp>> Binder::BindNested(const SelectStmt* stmt, Nested kind,
                                                      std::vector<Column>* columns,
                                                      std::vector<BoundExpr*>* outer_values) {
  QueryState state;
  SwapState(&state);
  Correlation* const enclosing = correlation_;
  Correlation link{&state, enclosing, {}, {}, 0};
  if (kind == Nested::kSubquery) correlation_ = &link;
  if (kind == Nested::kIsolated) correlation_ = nullptr;

  auto plan = BindSelect(stmt);

  correlation_ = enclosing;
  SwapState(&state);
  if (plan.ok()) *columns = std::move(output_columns_);
  if (outer_values != nullptr) *outer_values = std::move(link.values);
  return plan;
}

Status Binder::CheckNameIsFree(std::string_view name) const {
  // Two entries with the same visible name make every unqualified reference
  // ambiguous and every qualified one arbitrary.
  for (const ScopeEntry& entry : scope_) {
    if (!name.empty() && IEquals(entry.name, name)) {
      return Status{StatusCode::kBindError,
                    "table name '" + std::string{name} + "' appears twice; use an alias"};
    }
  }
  return Status::Ok();
}

Result<std::unique_ptr<LogicalOp>> Binder::BindDerived(
    const SelectStmt* query, std::string name, std::span<const std::string_view> columns,
    Nested kind) {
  SLATE_RETURN_IF_ERROR(CheckNameIsFree(name));
  // WITH entries are bound wherever they are used, so a chain of them that each
  // use the last one twice doubles at every step.
  if (out_->derived_tables.size() >= 500) {
    return Status{StatusCode::kBindError, "the statement uses too many subqueries"};
  }

  std::vector<Column> output;
  SLATE_ASSIGN_OR_RETURN(std::unique_ptr<LogicalOp> plan, BindNested(query, kind, &output));
  if (!columns.empty()) {
    if (columns.size() != output.size()) {
      return Status{StatusCode::kBindError, "'" + name + "' names " +
                                                std::to_string(columns.size()) +
                                                " columns but its query has " +
                                                std::to_string(output.size())};
    }
    for (size_t i = 0; i < columns.size(); ++i) output[i].name = columns[i];
  }

  auto derived = std::make_unique<LogicalDerived>();
  for (const Column& column : output) derived->names.push_back(column.name);
  derived->children.push_back(std::move(plan));

  auto info = std::make_unique<TableInfo>();
  info->name = name;
  info->schema = Schema::ForQuery(std::move(output));

  ScopeEntry entry;
  entry.name = std::move(name);
  entry.table = info.get();
  entry.index = static_cast<uint32_t>(scope_.size());
  entry.column_offset = static_cast<column_id_t>(ScopeWidth());
  out_->derived_tables.push_back(std::move(info));
  scope_.push_back(std::move(entry));
  return std::unique_ptr<LogicalOp>{std::move(derived)};
}

std::optional<column_id_t> Binder::OwnColumn(const Expr* expr, const TableInfo* table) const {
  if (expr == nullptr || expr->type != NodeType::kColumnRef) return std::nullopt;
  const auto* column = static_cast<const ColumnRefExpr*>(expr);
  // In a subquery, `c.id` may be the enclosing query's column even though this
  // table has an `id` as well.
  if (!column->table.empty() && (scope_.empty() || !IEquals(scope_[0].name, column->table))) {
    return std::nullopt;
  }
  auto index = table->schema.ColumnIndex(column->column);
  if (!index.ok()) return std::nullopt;
  return index.value();
}

const char* AggregateKindName(AggregateKind kind) noexcept {
  switch (kind) {
    case AggregateKind::kCount:     return "COUNT";
    case AggregateKind::kCountStar: return "COUNT*";
    case AggregateKind::kSum:       return "SUM";
    case AggregateKind::kAvg:       return "AVG";
    case AggregateKind::kMin:       return "MIN";
    case AggregateKind::kMax:       return "MAX";
  }
  return "?";
}

bool Binder::Contains(const Expr* expr, CallKind kind) {
  if (expr == nullptr) return false;
  switch (expr->type) {
    case NodeType::kFunctionCall: {
      const auto* call = static_cast<const FunctionCallExpr*>(expr);
      if (call->over != nullptr) {
        // SUM(x) OVER (...) groups nothing, but what it reads may: RANK() OVER
        // (ORDER BY SUM(x)).
        if (kind == CallKind::kWindow) return true;
        for (const Expr* key : call->over->partition_by) {
          if (Contains(key, kind)) return true;
        }
        for (const OrderByItem& item : call->over->order_by) {
          if (Contains(item.expr, kind)) return true;
        }
      } else if (kind == CallKind::kAggregate && IsAggregateName(call->name)) {
        return true;
      }
      return std::any_of(call->arguments.begin(), call->arguments.end(),
                         [kind](const Expr* argument) { return Contains(argument, kind); });
    }
    case NodeType::kCast:
      return ContainsAggregate(static_cast<const CastExpr*>(expr)->operand);
    case NodeType::kBinaryOp: {
      const auto* binary = static_cast<const BinaryOpExpr*>(expr);
      return Contains(binary->left, kind) || Contains(binary->right, kind);
    }
    case NodeType::kUnaryOp:
      return ContainsAggregate(static_cast<const UnaryOpExpr*>(expr)->operand);
    case NodeType::kIsNull:
      return ContainsAggregate(static_cast<const IsNullExpr*>(expr)->operand);
    case NodeType::kBetween: {
      const auto* between = static_cast<const BetweenExpr*>(expr);
      return Contains(between->value, kind) || Contains(between->lower, kind) ||
             Contains(between->upper, kind);
    }
    case NodeType::kInList: {
      const auto* in_list = static_cast<const InListExpr*>(expr);
      if (Contains(in_list->value, kind)) return true;
      for (const Expr* item : in_list->items) {
        if (Contains(item, kind)) return true;
      }
      return false;
    }
    case NodeType::kCase: {
      const auto* case_expr = static_cast<const CaseExpr*>(expr);
      if (Contains(case_expr->operand, kind)) return true;
      for (const CaseExpr::Branch& branch : case_expr->branches) {
        if (Contains(branch.when, kind) || Contains(branch.then, kind)) return true;
      }
      return Contains(case_expr->else_result, kind);
    }
    default:
      return false;
  }
}

bool Binder::IsGroupingKey(const Expr* expr) const {
  const std::string form = ToSExpression(expr);
  return std::find(group_key_forms_.begin(), group_key_forms_.end(), form) !=
         group_key_forms_.end();
}

Result<BoundExpr*> Binder::BindScalarFunction(const FunctionCallExpr* expr) {
  struct Spec {
    std::string_view name;
    ScalarFunction function;
    size_t min_arguments;
    size_t max_arguments;
  };
  static constexpr Spec kSpecs[] = {
      {"upper", ScalarFunction::kUpper, 1, 1},     {"lower", ScalarFunction::kLower, 1, 1},
      {"length", ScalarFunction::kLength, 1, 1},   {"substr", ScalarFunction::kSubstr, 2, 3},
      {"substring", ScalarFunction::kSubstr, 2, 3}, {"trim", ScalarFunction::kTrim, 1, 1},
      {"replace", ScalarFunction::kReplace, 3, 3}, {"abs", ScalarFunction::kAbs, 1, 1},
      {"round", ScalarFunction::kRound, 1, 2},     {"floor", ScalarFunction::kFloor, 1, 1},
      {"ceil", ScalarFunction::kCeil, 1, 1},       {"ceiling", ScalarFunction::kCeil, 1, 1},
      {"coalesce", ScalarFunction::kCoalesce, 1, SIZE_MAX},
      {"nullif", ScalarFunction::kNullIf, 2, 2},   {"year", ScalarFunction::kYear, 1, 1},
      {"month", ScalarFunction::kMonth, 1, 1},     {"day", ScalarFunction::kDay, 1, 1},
  };
  const Spec* spec = nullptr;
  for (const Spec& candidate : kSpecs) {
    if (IEquals(candidate.name, expr->name)) spec = &candidate;
  }
  const std::string name{expr->name};
  if (spec == nullptr) return Status{StatusCode::kBindError, "no such function: " + name};
  if (expr->star || expr->distinct) {
    return Status{StatusCode::kBindError, name + " takes neither * nor DISTINCT"};
  }
  if (expr->arguments.size() < spec->min_arguments ||
      expr->arguments.size() > spec->max_arguments) {
    return Status{StatusCode::kBindError, "wrong number of arguments to " + name};
  }

  auto* node = Make<BoundFunction>(BoundExprType::kFunction, TypeId::kInvalid);
  node->function = spec->function;
  node->arguments = out_->arena.MakeArray<BoundExpr*>(expr->arguments.size());
  for (size_t i = 0; i < expr->arguments.size(); ++i) {
    SLATE_ASSIGN_OR_RETURN(node->arguments[i], BindExpr(expr->arguments[i]));
  }

  const auto mismatch = [&](const BoundExpr* argument, const char* wanted) {
    return Status{StatusCode::kBindError,
                  name + " needs " + wanted + ", got " + TypeName(argument->type)};
  };
  // kInvalid is a NULL or a parameter, which only running the statement can judge.
  const auto is_string = [](const BoundExpr* e) {
    return e->type == TypeId::kInvalid || IsVariableLength(e->type);
  };
  const auto is_number = [](const BoundExpr* e) {
    return e->type == TypeId::kInvalid || IsNumeric(e->type);
  };
  const auto is_whole = [](const BoundExpr* e) {
    return e->type == TypeId::kInvalid || IsIntegral(e->type);
  };
  BoundExpr* first = node->arguments[0];

  switch (spec->function) {
    case ScalarFunction::kUpper:
    case ScalarFunction::kLower:
    case ScalarFunction::kTrim:
    case ScalarFunction::kReplace:
      for (const BoundExpr* argument : node->arguments) {
        if (!is_string(argument)) return mismatch(argument, "a string");
      }
      node->type = TypeId::kVarchar;
      break;
    case ScalarFunction::kLength:
      if (!is_string(first)) return mismatch(first, "a string");
      node->type = TypeId::kBigInt;
      break;
    case ScalarFunction::kSubstr:
      if (!is_string(first)) return mismatch(first, "a string");
      for (size_t i = 1; i < node->arguments.size(); ++i) {
        if (!is_whole(node->arguments[i])) {
          return mismatch(node->arguments[i], "whole numbers");
        }
      }
      node->type = TypeId::kVarchar;
      break;
    case ScalarFunction::kAbs:
    case ScalarFunction::kRound:
    case ScalarFunction::kFloor:
    case ScalarFunction::kCeil:
      if (!is_number(first)) return mismatch(first, "a number");
      if (node->arguments.size() == 2 && !is_whole(node->arguments[1])) {
        return mismatch(node->arguments[1], "a whole number of digits");
      }
      if (first->type != TypeId::kInvalid) {
        node->type = IsFloating(first->type) ? TypeId::kDouble
                     : first->type == TypeId::kDecimal ? TypeId::kDecimal
                                                       : TypeId::kBigInt;
      }
      break;
    case ScalarFunction::kCoalesce:
      for (BoundExpr* argument : node->arguments) {
        SLATE_RETURN_IF_ERROR(ConvertLiteral(node->type, argument));
        const TypeId merged = CommonType(node->type, argument->type);
        if (merged == TypeId::kInvalid && argument->type != TypeId::kInvalid) {
          return Status{StatusCode::kBindError,
                        name + " cannot mix " + TypeName(node->type) + " and " +
                            TypeName(argument->type)};
        }
        node->type = merged;
      }
      break;
    case ScalarFunction::kNullIf:
      SLATE_RETURN_IF_ERROR(ConvertLiteral(first->type, node->arguments[1]));
      if (CommonType(first->type, node->arguments[1]->type) == TypeId::kInvalid &&
          first->type != TypeId::kInvalid && node->arguments[1]->type != TypeId::kInvalid) {
        return mismatch(node->arguments[1], TypeName(first->type));
      }
      node->type = first->type;
      break;
    case ScalarFunction::kYear:
    case ScalarFunction::kMonth:
    case ScalarFunction::kDay:
      SLATE_RETURN_IF_ERROR(ConvertLiteral(TypeId::kDate, first));
      if (first->type != TypeId::kDate && first->type != TypeId::kTimestamp &&
          first->type != TypeId::kInvalid) {
        return mismatch(first, "a DATE or TIMESTAMP");
      }
      node->type = TypeId::kBigInt;
      break;
    case ScalarFunction::kCast:
      break;   // has its own syntax; see BindExpr
  }
  return static_cast<BoundExpr*>(node);
}

Result<LogicalAggregate::Aggregate> Binder::DescribeAggregate(const FunctionCallExpr* expr) {
  AggregateKind kind;
  const std::string name = [&] {
    std::string lowered{expr->name};
    for (char& c : lowered) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return lowered;
  }();

  if (name == "count") {
    kind = expr->star ? AggregateKind::kCountStar : AggregateKind::kCount;
  } else if (name == "sum") {
    kind = AggregateKind::kSum;
  } else if (name == "avg") {
    kind = AggregateKind::kAvg;
  } else if (name == "min") {
    kind = AggregateKind::kMin;
  } else if (name == "max") {
    kind = AggregateKind::kMax;
  } else {
    return Status{StatusCode::kBindError, "no such function: " + std::string{expr->name}};
  }

  if (expr->star && kind != AggregateKind::kCountStar) {
    return Status{StatusCode::kBindError,
                  "only COUNT accepts *; " + std::string{expr->name} + " needs an argument"};
  }
  if (!expr->star && expr->arguments.size() != 1) {
    return Status{StatusCode::kBindError, std::string{expr->name} + " takes exactly one argument"};
  }

  LogicalAggregate::Aggregate aggregate{};
  aggregate.kind = kind;
  aggregate.distinct = expr->distinct;

  if (!expr->star) {
    // The argument is evaluated against the SCANNED row, so bare columns are
    // resolved normally rather than against grouping slots.
    // Over a window it is evaluated above any grouping, like the select list.
    const bool grouping = expr->over == nullptr;
    const size_t outer_refs = correlation_ != nullptr ? correlation_->refs : 0;
    if (grouping) in_aggregate_argument_ = true;
    auto argument = BindExpr(expr->arguments[0]);
    if (grouping) in_aggregate_argument_ = false;
    SLATE_RETURN_IF_ERROR(argument.status());
    std::set<column_id_t> own;
    CollectBoundColumns(argument.value(), &own);
    if (grouping && correlation_ != nullptr && correlation_->refs != outer_refs && own.empty()) {
      // Standard SQL computes such an aggregate in the enclosing query.
      return Status{StatusCode::kBindError, std::string{expr->name} +
                                                " over the enclosing query's columns only is "
                                                "not supported in a subquery"};
    }
    aggregate.argument = argument.value();
    if ((kind == AggregateKind::kSum || kind == AggregateKind::kAvg) &&
        !IsNumeric(aggregate.argument->type) && aggregate.argument->type != TypeId::kInvalid) {
      return Status{StatusCode::kBindError, std::string{expr->name} + " requires a numeric argument, got " +
                                                TypeName(aggregate.argument->type)};
    }
  }

  switch (kind) {
    case AggregateKind::kCount:
    case AggregateKind::kCountStar:
      aggregate.type = TypeId::kBigInt;
      break;
    case AggregateKind::kAvg:
      // The average of integers is not an integer.
      aggregate.type = aggregate.argument->type == TypeId::kDecimal ? TypeId::kDecimal
                                                                    : TypeId::kDouble;
      break;
    case AggregateKind::kSum:
      // SUM of INTEGER widens to BIGINT: summing a million 32-bit values
      // overflows, and silently wrapping is worse than a wider result.
      aggregate.type = aggregate.argument->type == TypeId::kInteger ? TypeId::kBigInt
                                                                    : aggregate.argument->type;
      break;
    default:
      aggregate.type = aggregate.argument->type;
      break;
  }
  return aggregate;
}

Result<BoundExpr*> Binder::BindFunctionCall(const FunctionCallExpr* expr) {
  if (expr->over != nullptr) return BindWindowFunction(expr);
  if (!IsAggregateName(expr->name)) return BindScalarFunction(expr);
  if (in_aggregate_argument_) {
    return Status{StatusCode::kBindError, "aggregates cannot be nested: " +
                                              std::string{expr->name}};
  }
  if (aggregate_ == nullptr) {
    return Status{StatusCode::kBindError,
                  "aggregate " + std::string{expr->name} +
                      " is not allowed here (aggregates require a query that groups)"};
  }

  SLATE_ASSIGN_OR_RETURN(const LogicalAggregate::Aggregate aggregate, DescribeAggregate(expr));

  // Reuse an identical aggregate rather than computing it twice: SELECT
  // COUNT(*) ... HAVING COUNT(*) > 1 needs one counter, not two.
  const std::string form = ToSExpression(expr);
  for (size_t i = 0; i < aggregate_->aggregates.size(); ++i) {
    if (aggregate_forms_[i] == form) {
      auto* reference = Make<BoundAggregateRef>(BoundExprType::kAggregateRef,
                                                aggregate_->aggregates[i].type);
      reference->index = static_cast<uint32_t>(i);
      return static_cast<BoundExpr*>(reference);
    }
  }

  const auto index = static_cast<uint32_t>(aggregate_->aggregates.size());
  aggregate_->aggregates.push_back(aggregate);
  aggregate_forms_.push_back(form);

  auto* reference = Make<BoundAggregateRef>(BoundExprType::kAggregateRef, aggregate.type);
  reference->index = index;
  reference->nullable = true;   // an aggregate over no rows is NULL
  return static_cast<BoundExpr*>(reference);
}

Result<BoundExpr*> Binder::BindSubquery(const SelectStmt* query, SubqueryKind kind,
                                        const Expr* value, bool negated) {
  BoundExpr* bound_value = nullptr;
  if (value != nullptr) {
    // The left side of IN belongs to the OUTER query.
    SLATE_ASSIGN_OR_RETURN(bound_value, BindExpr(value));
  }

  std::vector<Column> columns;
  std::vector<BoundExpr*> outer_values;
  SLATE_ASSIGN_OR_RETURN(std::unique_ptr<LogicalOp> plan,
                         BindNested(query, Nested::kSubquery, &columns, &outer_values));

  // Cardinality rules, enforced here because only the binder knows the shape.
  if (kind != SubqueryKind::kExists && columns.size() != 1) {
    return Status{StatusCode::kBindError,
                  "a subquery used as a value must return exactly one column, not " +
                      std::to_string(columns.size())};
  }
  if (kind == SubqueryKind::kIn) {
    SLATE_RETURN_IF_ERROR(ConvertLiteral(columns[0].type, bound_value));
    if (bound_value->type != TypeId::kInvalid && columns[0].type != TypeId::kInvalid &&
        CommonType(bound_value->type, columns[0].type) == TypeId::kInvalid) {
      return Status{StatusCode::kBindError, std::string{"IN cannot compare "} +
                                                TypeName(bound_value->type) + " with " +
                                                TypeName(columns[0].type)};
    }
  }

  auto* node = Make<BoundSubquery>(
      BoundExprType::kSubquery,
      kind == SubqueryKind::kScalar ? columns[0].type : TypeId::kBoolean);
  node->subquery_kind = kind;
  node->value = bound_value;
  node->negated = negated;
  node->plan = plan.get();
  if (!outer_values.empty()) {
    node->outer_values = out_->arena.MakeArray<BoundExpr*>(outer_values.size());
    for (size_t i = 0; i < outer_values.size(); ++i) node->outer_values[i] = outer_values[i];
  }
  out_->subquery_plans.push_back(std::move(plan));
  return static_cast<BoundExpr*>(node);
}

Result<BoundExpr*> Binder::BindExpr(const Expr* expr) {
  if (expr == nullptr) return Status{StatusCode::kBindError, "missing expression"};
  if (StackIsLow()) return Status{StatusCode::kBindError, "the expression is nested too deeply"};

  // Above an aggregate a row holds [group keys..., aggregate results...], so a
  // whole expression that IS a grouping key -- `v / 20` under GROUP BY v / 20 --
  // binds to that key's slot rather than being worked out again from columns
  // that no longer exist there.
  if (aggregate_ != nullptr && !in_aggregate_argument_ && expr->type != NodeType::kColumnRef) {
    const std::string form = ToSExpression(expr);
    for (size_t i = 0; i < group_key_forms_.size(); ++i) {
      if (group_key_forms_[i] != form) continue;
      auto* slot = Make<BoundColumnRef>(BoundExprType::kColumnRef, group_key_types_[i]);
      slot->column_index = static_cast<column_id_t>(i);
      slot->name = "group";
      return static_cast<BoundExpr*>(slot);
    }
  }

  switch (expr->type) {
    case NodeType::kLiteral: {
      const auto* literal = static_cast<const LiteralExpr*>(expr);
      auto* node = Make<BoundConstant>(BoundExprType::kConstant, literal->value.type());
      node->value = literal->value;
      node->nullable = literal->value.IsNull();
      return static_cast<BoundExpr*>(node);
    }

    case NodeType::kColumnRef: {
      // THE grouped-query rule: in a query that groups, a bare column must be
      // a grouping key. Otherwise it has many values per output row and any
      // choice among them is arbitrary -- which is exactly the behaviour that
      // makes MySQL's historical default notorious.
      if (aggregate_ != nullptr && !in_aggregate_argument_) {
        // Above the aggregate, a row holds [group keys..., aggregate results...].
        // A grouping key therefore binds to its SLOT in that row, not to its
        // position in the scanned table -- which keeps the select list correct
        // by construction rather than by a rewrite afterwards. Compared as
        // columns, not as text: `t.d` and `d` are the same one.
        SLATE_ASSIGN_OR_RETURN(const BoundColumnRef* local,
                               BindLocalColumn(static_cast<const ColumnRefExpr*>(expr)));
        if (local == nullptr) return BindColumnRef(static_cast<const ColumnRefExpr*>(expr));
        for (size_t i = 0; i < aggregate_->group_keys.size(); ++i) {
          const BoundExpr* key = aggregate_->group_keys[i];
          if (key->kind != BoundExprType::kColumnRef ||
              static_cast<const BoundColumnRef*>(key)->column_index != local->column_index) {
            continue;
          }
          auto* slot = Make<BoundColumnRef>(BoundExprType::kColumnRef, key->type);
          slot->column_index = static_cast<column_id_t>(i);
          slot->name = local->name;
          return static_cast<BoundExpr*>(slot);
        }
        const auto* column = static_cast<const ColumnRefExpr*>(expr);
        return Status{StatusCode::kBindError,
                      "column '" + std::string{column->column} +
                          "' must appear in GROUP BY or be used in an aggregate"};
      }
      return BindColumnRef(static_cast<const ColumnRefExpr*>(expr));
    }

    case NodeType::kFunctionCall:
      return BindFunctionCall(static_cast<const FunctionCallExpr*>(expr));

    case NodeType::kCast: {
      const auto* cast = static_cast<const CastExpr*>(expr);
      SLATE_ASSIGN_OR_RETURN(BoundExpr* operand, BindExpr(cast->operand));
      if (!IsCastable(operand->type, cast->target)) {
        return Status{StatusCode::kBindError, std::string{"cannot CAST "} +
                                                  TypeName(operand->type) + " to " +
                                                  TypeName(cast->target)};
      }
      auto* node = Make<BoundFunction>(BoundExprType::kFunction, cast->target);
      node->function = ScalarFunction::kCast;
      node->arguments = out_->arena.MakeArray<BoundExpr*>(1);
      node->arguments[0] = operand;
      node->length = cast->length;
      node->nullable = operand->nullable;
      return static_cast<BoundExpr*>(node);
    }

    case NodeType::kSubquery:
      return BindSubquery(static_cast<const SubqueryExpr*>(expr)->query,
                          SubqueryKind::kScalar, nullptr, false);

    case NodeType::kExists: {
      const auto* exists = static_cast<const ExistsExpr*>(expr);
      return BindSubquery(exists->query, SubqueryKind::kExists, nullptr, exists->negated);
    }

    case NodeType::kInSubquery: {
      const auto* in_query = static_cast<const InSubqueryExpr*>(expr);
      return BindSubquery(in_query->query, SubqueryKind::kIn, in_query->value,
                          in_query->negated);
    }

    case NodeType::kParameter: {
      const auto* parameter = static_cast<const ParameterExpr*>(expr);
      // A parameter's type is unknown until it is bound to a value, so it is
      // left kInvalid and treated as compatible with anything -- the same
      // treatment a NULL literal gets.
      auto* node = Make<BoundParameter>(BoundExprType::kParameter, TypeId::kInvalid);
      node->index = parameter->index;
      return static_cast<BoundExpr*>(node);
    }

    case NodeType::kBinaryOp: {
      const auto* binary = static_cast<const BinaryOpExpr*>(expr);
      SLATE_ASSIGN_OR_RETURN(BoundExpr* left, BindExpr(binary->left));
      SLATE_ASSIGN_OR_RETURN(BoundExpr* right, BindExpr(binary->right));

      TypeId result_type;
      if (IsLogicalOp(binary->op)) {
        // AND/OR take booleans. Accepting anything else here is how an engine
        // ends up silently treating a non-zero integer as true.
        for (const BoundExpr* side : {left, right}) {
          if (side->type != TypeId::kBoolean && side->type != TypeId::kInvalid) {
            return Status{StatusCode::kBindError,
                          std::string{BinaryOpName(binary->op)} + " requires BOOLEAN, got " +
                              TypeName(side->type)};
          }
        }
        result_type = TypeId::kBoolean;
      } else if (binary->op == BinaryOp::kLike || binary->op == BinaryOp::kConcat) {
        for (const BoundExpr* side : {left, right}) {
          if (side->type != TypeId::kInvalid && !IsVariableLength(side->type)) {
            return Status{StatusCode::kBindError, std::string{BinaryOpName(binary->op)} +
                                                      " needs strings, got " +
                                                      TypeName(side->type)};
          }
        }
        result_type = binary->op == BinaryOp::kLike ? TypeId::kBoolean : TypeId::kVarchar;
      } else if (IsComparisonOp(binary->op)) {
        SLATE_RETURN_IF_ERROR(ConvertLiteral(left->type, right));
        SLATE_RETURN_IF_ERROR(ConvertLiteral(right->type, left));
        const TypeId common = CommonType(left->type, right->type);
        if (common == TypeId::kInvalid && left->type != TypeId::kInvalid &&
            right->type != TypeId::kInvalid) {
          return Status{StatusCode::kBindError, std::string{"cannot compare "} +
                                                    TypeName(left->type) + " with " +
                                                    TypeName(right->type)};
        }
        result_type = TypeId::kBoolean;
      } else {
        const TypeId common = CommonType(left->type, right->type);
        if (common == TypeId::kInvalid) {
          return Status{StatusCode::kBindError, std::string{"cannot apply "} +
                                                    BinaryOpName(binary->op) + " to " +
                                                    TypeName(left->type) + " and " +
                                                    TypeName(right->type)};
        }
        const auto is = [&](TypeId a, TypeId b) { return left->type == a && right->type == b; };

        if (IsVariableLength(common)) {
          return Status{StatusCode::kBindError, std::string{"cannot apply "} +
                                                    BinaryOpName(binary->op) + " to strings"};
        }
        if (is(TypeId::kDate, TypeId::kDate) && binary->op == BinaryOp::kSubtract) {
          result_type = TypeId::kBigInt;
        } else if ((left->type == TypeId::kDate && IsIntegral(right->type) &&
                    (binary->op == BinaryOp::kAdd || binary->op == BinaryOp::kSubtract)) ||
                   (IsIntegral(left->type) && right->type == TypeId::kDate &&
                    binary->op == BinaryOp::kAdd)) {
          result_type = TypeId::kDate;
        } else if ((IsNumeric(left->type) || left->type == TypeId::kInvalid) &&
                   (IsNumeric(right->type) || right->type == TypeId::kInvalid)) {
          result_type = common == TypeId::kFloat ? TypeId::kDouble : common;
        } else {
          return Status{StatusCode::kBindError, std::string{"cannot apply "} +
                                                    BinaryOpName(binary->op) + " to " +
                                                    TypeName(left->type) + " and " +
                                                    TypeName(right->type)};
        }
      }

      auto* node = Make<BoundBinaryOp>(BoundExprType::kBinaryOp, result_type);
      node->op = binary->op;
      node->left = left;
      node->right = right;
      node->nullable = left->nullable || right->nullable;
      return static_cast<BoundExpr*>(node);
    }

    case NodeType::kUnaryOp: {
      const auto* unary = static_cast<const UnaryOpExpr*>(expr);
      SLATE_ASSIGN_OR_RETURN(BoundExpr* operand, BindExpr(unary->operand));
      TypeId type;
      if (unary->op == UnaryOp::kNot) {
        if (operand->type != TypeId::kBoolean && operand->type != TypeId::kInvalid) {
          return Status{StatusCode::kBindError,
                        std::string{"NOT requires BOOLEAN, got "} + TypeName(operand->type)};
        }
        type = TypeId::kBoolean;
      } else {
        if (!IsNumeric(operand->type) && operand->type != TypeId::kInvalid) {
          return Status{StatusCode::kBindError,
                        std::string{"cannot negate "} + TypeName(operand->type)};
        }
        type = operand->type;
      }
      auto* node = Make<BoundUnaryOp>(BoundExprType::kUnaryOp, type);
      node->op = unary->op;
      node->operand = operand;
      node->nullable = operand->nullable;
      return static_cast<BoundExpr*>(node);
    }

    case NodeType::kIsNull: {
      const auto* is_null = static_cast<const IsNullExpr*>(expr);
      SLATE_ASSIGN_OR_RETURN(BoundExpr* operand, BindExpr(is_null->operand));
      auto* node = Make<BoundIsNull>(BoundExprType::kIsNull, TypeId::kBoolean);
      node->operand = operand;
      node->negated = is_null->negated;
      node->nullable = false;   // IS NULL is never itself NULL
      return static_cast<BoundExpr*>(node);
    }

    case NodeType::kBetween: {
      const auto* between = static_cast<const BetweenExpr*>(expr);
      SLATE_ASSIGN_OR_RETURN(BoundExpr* value, BindExpr(between->value));
      SLATE_ASSIGN_OR_RETURN(BoundExpr* lower, BindExpr(between->lower));
      SLATE_ASSIGN_OR_RETURN(BoundExpr* upper, BindExpr(between->upper));
      SLATE_RETURN_IF_ERROR(ConvertLiteral(value->type, lower));
      SLATE_RETURN_IF_ERROR(ConvertLiteral(value->type, upper));
      for (const BoundExpr* bound : {lower, upper}) {
        if (CommonType(value->type, bound->type) == TypeId::kInvalid &&
            value->type != TypeId::kInvalid && bound->type != TypeId::kInvalid) {
          return Status{StatusCode::kBindError, std::string{"BETWEEN cannot compare "} +
                                                    TypeName(value->type) + " with " +
                                                    TypeName(bound->type)};
        }
      }
      auto* node = Make<BoundBetween>(BoundExprType::kBetween, TypeId::kBoolean);
      node->value = value;
      node->lower = lower;
      node->upper = upper;
      node->negated = between->negated;
      return static_cast<BoundExpr*>(node);
    }

    case NodeType::kInList: {
      const auto* in_list = static_cast<const InListExpr*>(expr);
      SLATE_ASSIGN_OR_RETURN(BoundExpr* value, BindExpr(in_list->value));
      std::vector<BoundExpr*> items;
      items.reserve(in_list->items.size());
      for (const Expr* item : in_list->items) {
        SLATE_ASSIGN_OR_RETURN(BoundExpr* bound_item, BindExpr(item));
        SLATE_RETURN_IF_ERROR(ConvertLiteral(value->type, bound_item));
        if (CommonType(value->type, bound_item->type) == TypeId::kInvalid &&
            value->type != TypeId::kInvalid && bound_item->type != TypeId::kInvalid) {
          return Status{StatusCode::kBindError, std::string{"IN list cannot compare "} +
                                                    TypeName(value->type) + " with " +
                                                    TypeName(bound_item->type)};
        }
        items.push_back(bound_item);
      }
      auto* node = Make<BoundInList>(BoundExprType::kInList, TypeId::kBoolean);
      node->value = value;
      node->items = out_->arena.MakeArray<BoundExpr*>(items.size());
      for (size_t i = 0; i < items.size(); ++i) node->items[i] = items[i];
      node->negated = in_list->negated;
      return static_cast<BoundExpr*>(node);
    }

    case NodeType::kCase: {
      const auto* case_expr = static_cast<const CaseExpr*>(expr);
      BoundExpr* operand = nullptr;
      if (case_expr->operand != nullptr) {
        SLATE_ASSIGN_OR_RETURN(operand, BindExpr(case_expr->operand));
      }
      std::vector<BoundCase::Branch> branches;
      TypeId result_type = TypeId::kInvalid;
      for (const CaseExpr::Branch& branch : case_expr->branches) {
        BoundCase::Branch bound{};
        SLATE_ASSIGN_OR_RETURN(bound.when, BindExpr(branch.when));
        SLATE_ASSIGN_OR_RETURN(bound.then, BindExpr(branch.then));
        if (operand == nullptr && bound.when->type != TypeId::kBoolean &&
            bound.when->type != TypeId::kInvalid) {
          return Status{StatusCode::kBindError,
                        std::string{"CASE WHEN requires BOOLEAN, got "} +
                            TypeName(bound.when->type)};
        }
        // Every branch must produce a compatible type, or the expression has no
        // single type and nothing downstream can allocate space for it.
        const TypeId merged = CommonType(result_type, bound.then->type);
        if (merged == TypeId::kInvalid && bound.then->type != TypeId::kInvalid) {
          return Status{StatusCode::kBindError,
                        std::string{"CASE branches have incompatible types: "} +
                            TypeName(result_type) + " and " + TypeName(bound.then->type)};
        }
        result_type = merged;
        branches.push_back(bound);
      }
      BoundExpr* else_result = nullptr;
      if (case_expr->else_result != nullptr) {
        SLATE_ASSIGN_OR_RETURN(else_result, BindExpr(case_expr->else_result));
        const TypeId merged = CommonType(result_type, else_result->type);
        if (merged == TypeId::kInvalid && else_result->type != TypeId::kInvalid) {
          return Status{StatusCode::kBindError, "CASE ELSE has an incompatible type"};
        }
        result_type = merged;
      }
      auto* node = Make<BoundCase>(BoundExprType::kCase, result_type);
      node->operand = operand;
      node->branches = out_->arena.MakeArray<BoundCase::Branch>(branches.size());
      for (size_t i = 0; i < branches.size(); ++i) node->branches[i] = branches[i];
      node->else_result = else_result;
      return static_cast<BoundExpr*>(node);
    }

    case NodeType::kStar:
      // Expanded by BindSelect before it reaches here; anywhere else is an
      // error rather than a silent wildcard.
      return Status{StatusCode::kBindError, "* is only valid in a select list"};

    default:
      return Status{StatusCode::kBindError, "unsupported expression"};
  }
}

// --- FROM ------------------------------------------------------------------

Result<std::unique_ptr<LogicalOp>> Binder::BindFrom(const TableRef* ref) {
  if (ref->type == NodeType::kTableRef) {
    const auto* base = static_cast<const BaseTableRef*>(ref);
    const std::string name{base->alias.empty() ? base->table : base->alias};

    // A WITH entry hides a real table of the same name. The latest one wins, and
    // its own query sees only those before it.
    for (size_t i = common_tables_.size(); i-- > 0;) {
      const CommonTable* common = common_tables_[i];
      if (!IEquals(common->name, base->table)) continue;
      std::vector<const CommonTable*> all = common_tables_;
      common_tables_.resize(i);
      auto derived = BindDerived(common->query, name, common->columns, Nested::kIsolated);
      common_tables_ = std::move(all);
      return derived;
    }

    if (const ViewInfo* view = catalog_->GetView(base->table)) return BindView(view, name);
    SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveTable(base->table));
    SLATE_RETURN_IF_ERROR(CheckNameIsFree(name));

    auto get = std::make_unique<LogicalGet>();
    get->table = table;
    get->table_index = static_cast<uint32_t>(scope_.size());

    ScopeEntry entry;
    entry.name = name;
    entry.table = table;
    entry.index = get->table_index;
    entry.column_offset = static_cast<column_id_t>(ScopeWidth());
    scope_.push_back(entry);
    return std::unique_ptr<LogicalOp>{std::move(get)};
  }

  if (ref->type == NodeType::kSubqueryRef) {
    const auto* subquery = static_cast<const SubqueryRef*>(ref);
    return BindDerived(subquery->query, std::string{subquery->alias}, subquery->columns,
                       Nested::kDerived);
  }

  const auto* join = static_cast<const JoinRef*>(ref);
  SLATE_ASSIGN_OR_RETURN(std::unique_ptr<LogicalOp> left, BindFrom(join->left));

  // The left side's width, captured BEFORE the right side is bound, because the
  // right side's column offsets are measured from it.
  const size_t left_columns = ScopeWidth();
  const size_t left_entries = scope_.size();

  SLATE_ASSIGN_OR_RETURN(std::unique_ptr<LogicalOp> right, BindFrom(join->right));
  const size_t right_columns = ScopeWidth() - left_columns;

  // An outer join can produce NULLs for columns declared NOT NULL, so the
  // affected side is marked before the condition is bound.
  if (join->join_type == JoinType::kLeft || join->join_type == JoinType::kFull) {
    for (size_t i = left_entries; i < scope_.size(); ++i) scope_[i].nullable_side = true;
  }
  if (join->join_type == JoinType::kRight || join->join_type == JoinType::kFull) {
    for (size_t i = 0; i < left_entries; ++i) scope_[i].nullable_side = true;
  }

  auto node = std::make_unique<LogicalJoin>();
  node->join_type = join->join_type;
  node->left_columns = left_columns;
  node->right_columns = right_columns;

  if (join->condition != nullptr) {
    // Bound with BOTH sides in scope, which is the whole point of ON: it is the
    // only place a predicate may reference two tables at once.
    SLATE_ASSIGN_OR_RETURN(node->condition, BindExpr(join->condition));
    if (node->condition->type != TypeId::kBoolean &&
        node->condition->type != TypeId::kInvalid) {
      return Status{StatusCode::kBindError, std::string{"join condition requires BOOLEAN, got "} +
                                                TypeName(node->condition->type)};
    }
  } else if (join->join_type != JoinType::kCross) {
    return Status{StatusCode::kBindError, "this join needs an ON condition"};
  }

  // Equijoin keys, if the condition has any. Their presence lets the executor
  // choose a hash join; without them it falls back to nested loops, which is
  // correct for every condition and slow for this one.
  ExtractJoinKeys(node->condition, left_columns, &node->left_keys, &node->right_keys);

  node->children.push_back(std::move(left));
  node->children.push_back(std::move(right));
  return std::unique_ptr<LogicalOp>{std::move(node)};
}

// Total columns currently visible, which is where the next table's columns
// would start.
size_t Binder::ScopeWidth() const {
  size_t width = 0;
  for (const ScopeEntry& entry : scope_) width += entry.table->schema.column_count();
  return width;
}

// --- statements ------------------------------------------------------------

void Binder::CollectEqualities(const Expr* predicate, TableInfo* table,
                               std::map<column_id_t, const Expr*>* out) const {
  if (predicate == nullptr || predicate->type != NodeType::kBinaryOp) return;
  const auto* binary = static_cast<const BinaryOpExpr*>(predicate);

  // AND splits into independent conjuncts, each of which may contribute a key
  // column. OR does NOT: a row satisfying either side could live anywhere in
  // the index, so an OR cannot narrow a lookup.
  if (binary->op == BinaryOp::kAnd) {
    CollectEqualities(binary->left, table, out);
    CollectEqualities(binary->right, table, out);
    return;
  }
  if (binary->op != BinaryOp::kEquals) return;

  // `column = value` or `value = column`; equality is symmetric.
  const auto left = OwnColumn(binary->left, table);
  const auto right = OwnColumn(binary->right, table);
  // The value must not itself be one of this table's columns, or it varies per
  // row and cannot be a lookup key.
  if (left.has_value() == right.has_value()) return;
  out->emplace(left.has_value() ? *left : *right, left.has_value() ? binary->right : binary->left);
}

void Binder::CollectRanges(const Expr* predicate, TableInfo* table,
                           std::map<column_id_t, ColumnRange>* out) const {
  if (predicate == nullptr) return;

  // BETWEEN is two bounds at once, and recognising it here is worth doing
  // because it is how people actually write ranges.
  if (predicate->type == NodeType::kBetween) {
    const auto* between = static_cast<const BetweenExpr*>(predicate);
    const auto column = OwnColumn(between->value, table);
    if (between->negated || !column.has_value()) return;
    ColumnRange& range = (*out)[*column];
    range.lower = RangeBound{between->lower, true};
    range.upper = RangeBound{between->upper, true};
    return;
  }

  if (predicate->type != NodeType::kBinaryOp) return;
  const auto* binary = static_cast<const BinaryOpExpr*>(predicate);

  if (binary->op == BinaryOp::kAnd) {
    CollectRanges(binary->left, table, out);
    CollectRanges(binary->right, table, out);
    return;
  }

  BinaryOp op = binary->op;
  const auto left = OwnColumn(binary->left, table);
  const auto right = OwnColumn(binary->right, table);
  if (left.has_value() == right.has_value()) return;
  const Expr* value_side = left.has_value() ? binary->right : binary->left;
  if (!left.has_value()) {
    // `5 < x` is `x > 5`: flipping the operands flips the operator.
    switch (op) {
      case BinaryOp::kLess:         op = BinaryOp::kGreater; break;
      case BinaryOp::kLessEqual:    op = BinaryOp::kGreaterEqual; break;
      case BinaryOp::kGreater:      op = BinaryOp::kLess; break;
      case BinaryOp::kGreaterEqual: op = BinaryOp::kLessEqual; break;
      default: return;
    }
  }
  switch (op) {
    case BinaryOp::kLess:
    case BinaryOp::kLessEqual:
    case BinaryOp::kGreater:
    case BinaryOp::kGreaterEqual: break;
    default: return;
  }

  ColumnRange& range = (*out)[left.has_value() ? *left : *right];
  switch (op) {
    case BinaryOp::kGreater:      range.lower = RangeBound{value_side, false}; break;
    case BinaryOp::kGreaterEqual: range.lower = RangeBound{value_side, true}; break;
    case BinaryOp::kLess:         range.upper = RangeBound{value_side, false}; break;
    case BinaryOp::kLessEqual:    range.upper = RangeBound{value_side, true}; break;
    default: break;
  }
}

// Does `plan` already emit rows in the order `order_by` asks for?
//
// Conservative by design: it says yes only when an index scan sits at the
// bottom and the ORDER BY is a prefix of that index's columns, all ascending.
// A wrong "yes" here returns rows in the wrong order, which is a correctness
// bug rather than a slow query -- so the rule stays one that is easy to check.
// An index scan with no bounds, chosen purely because it emits rows in the
// order the query asked for.
std::unique_ptr<LogicalOp> Binder::TryOrderedIndexScan(
    TableInfo* table, std::span<const OrderByItem> order_by) {
  if (order_by.empty()) return nullptr;

  for (IndexInfo* index : catalog_->GetTableIndexes(table->oid)) {
    if (order_by.size() > index->key_columns.size()) continue;
    // One direction for every key: an index walk goes forwards or backwards,
    // not both.
    const bool descending = order_by[0].descending;
    bool matches = true;
    for (size_t i = 0; i < order_by.size() && matches; ++i) {
      if (order_by[i].descending != descending ||
          order_by[i].expr->type != NodeType::kColumnRef) {
        matches = false;
        break;
      }
      const auto* column = static_cast<const ColumnRefExpr*>(order_by[i].expr);
      auto position = table->schema.ColumnIndex(column->column);
      if (!position.ok() || position.value() != index->key_columns[i]) matches = false;
    }
    if (!matches) continue;

    auto scan = std::make_unique<LogicalIndexScan>();
    scan->table = table;
    scan->index = index;
    scan->descending = descending;
    return scan;   // no equality prefix, no bounds: a full ordered walk
  }
  return nullptr;
}

bool Binder::SortIsRedundant(const LogicalOp* plan,
                             std::span<const OrderByItem> order_by) const {
  if (order_by.empty()) return true;

  // Look through the operators that preserve order. Filter and Projection do;
  // Aggregate, Distinct and Join do not, and finding one means stopping.
  const LogicalOp* cursor = plan;
  while (cursor != nullptr) {
    if (cursor->kind == LogicalOpType::kIndexScan) break;
    if (cursor->kind != LogicalOpType::kFilter &&
        cursor->kind != LogicalOpType::kProjection) {
      return false;
    }
    if (cursor->children.empty()) return false;
    cursor = cursor->children[0].get();
  }
  if (cursor == nullptr || cursor->kind != LogicalOpType::kIndexScan) return false;

  const auto* scan = static_cast<const LogicalIndexScan*>(cursor);
  if (order_by.size() > scan->index->key_columns.size()) return false;

  // Every key must share ONE direction. `ORDER BY a ASC, b DESC` cannot be
  // served by a single index walk in either direction -- the index stores one
  // order, and mixing them needs an index declared that way.
  const bool descending = order_by[0].descending;
  if (descending != scan->descending) return false;
  for (size_t i = 0; i < order_by.size(); ++i) {
    if (order_by[i].descending != descending) return false;
    if (order_by[i].expr->type != NodeType::kColumnRef) return false;
    const auto* column = static_cast<const ColumnRefExpr*>(order_by[i].expr);
    auto index = scan->table->schema.ColumnIndex(column->column);
    if (!index.ok() || index.value() != scan->index->key_columns[i]) return false;
  }
  return true;
}

void Binder::CollectBoundColumns(const BoundExpr* expr, std::set<column_id_t>* out) {
  if (expr == nullptr) return;
  switch (expr->kind) {
    case BoundExprType::kColumnRef:
      out->insert(static_cast<const BoundColumnRef*>(expr)->column_index);
      return;
    case BoundExprType::kBinaryOp: {
      const auto* binary = static_cast<const BoundBinaryOp*>(expr);
      CollectBoundColumns(binary->left, out);
      CollectBoundColumns(binary->right, out);
      return;
    }
    case BoundExprType::kUnaryOp:
      CollectBoundColumns(static_cast<const BoundUnaryOp*>(expr)->operand, out);
      return;
    case BoundExprType::kIsNull:
      CollectBoundColumns(static_cast<const BoundIsNull*>(expr)->operand, out);
      return;
    case BoundExprType::kBetween: {
      const auto* between = static_cast<const BoundBetween*>(expr);
      CollectBoundColumns(between->value, out);
      CollectBoundColumns(between->lower, out);
      CollectBoundColumns(between->upper, out);
      return;
    }
    case BoundExprType::kInList: {
      const auto* in_list = static_cast<const BoundInList*>(expr);
      CollectBoundColumns(in_list->value, out);
      for (const BoundExpr* item : in_list->items) CollectBoundColumns(item, out);
      return;
    }
    case BoundExprType::kCase: {
      const auto* case_expr = static_cast<const BoundCase*>(expr);
      CollectBoundColumns(case_expr->operand, out);
      for (const BoundCase::Branch& branch : case_expr->branches) {
        CollectBoundColumns(branch.when, out);
        CollectBoundColumns(branch.then, out);
      }
      CollectBoundColumns(case_expr->else_result, out);
      return;
    }
    case BoundExprType::kFunction:
      for (const BoundExpr* argument : static_cast<const BoundFunction*>(expr)->arguments) {
        CollectBoundColumns(argument, out);
      }
      return;
    case BoundExprType::kSubquery:
      // The left side of IN belongs to this query, and so does whatever the
      // subquery reads from its row.
      CollectBoundColumns(static_cast<const BoundSubquery*>(expr)->value, out);
      for (const BoundExpr* outer : static_cast<const BoundSubquery*>(expr)->outer_values) {
        CollectBoundColumns(outer, out);
      }
      return;
    case BoundExprType::kConstant:
    case BoundExprType::kParameter:
    case BoundExprType::kOuterRef:
    case BoundExprType::kAggregateRef:
      // An aggregate REFERENCE reads the aggregate's output, not a column. The
      // aggregate's inputs are collected separately, from the plan node.
      return;
  }
}

void Binder::CollectReferencedColumns(const Expr* expr, TableInfo* table,
                                      std::set<column_id_t>* out) const {
  if (expr == nullptr) return;
  switch (expr->type) {
    case NodeType::kColumnRef: {
      const auto* column = static_cast<const ColumnRefExpr*>(expr);
      if (auto index = table->schema.ColumnIndex(column->column); index.ok()) {
        out->insert(index.value());
      }
      return;
    }
    case NodeType::kStar: {
      // `*` references every column, which is exactly why `SELECT *` is almost
      // never served by an index-only scan.
      for (size_t i = 0; i < table->schema.column_count(); ++i) {
        out->insert(static_cast<column_id_t>(i));
      }
      return;
    }
    case NodeType::kBinaryOp: {
      const auto* binary = static_cast<const BinaryOpExpr*>(expr);
      CollectReferencedColumns(binary->left, table, out);
      CollectReferencedColumns(binary->right, table, out);
      return;
    }
    case NodeType::kUnaryOp:
      CollectReferencedColumns(static_cast<const UnaryOpExpr*>(expr)->operand, table, out);
      return;
    case NodeType::kIsNull:
      CollectReferencedColumns(static_cast<const IsNullExpr*>(expr)->operand, table, out);
      return;
    case NodeType::kBetween: {
      const auto* between = static_cast<const BetweenExpr*>(expr);
      CollectReferencedColumns(between->value, table, out);
      CollectReferencedColumns(between->lower, table, out);
      CollectReferencedColumns(between->upper, table, out);
      return;
    }
    case NodeType::kInList: {
      const auto* in_list = static_cast<const InListExpr*>(expr);
      CollectReferencedColumns(in_list->value, table, out);
      for (const Expr* item : in_list->items) CollectReferencedColumns(item, table, out);
      return;
    }
    case NodeType::kCase: {
      const auto* case_expr = static_cast<const CaseExpr*>(expr);
      CollectReferencedColumns(case_expr->operand, table, out);
      for (const CaseExpr::Branch& branch : case_expr->branches) {
        CollectReferencedColumns(branch.when, table, out);
        CollectReferencedColumns(branch.then, table, out);
      }
      CollectReferencedColumns(case_expr->else_result, table, out);
      return;
    }
    case NodeType::kCast:
      CollectReferencedColumns(static_cast<const CastExpr*>(expr)->operand, table, out);
      return;
    case NodeType::kFunctionCall: {
      const auto* call = static_cast<const FunctionCallExpr*>(expr);
      if (call->over != nullptr) {
        for (const Expr* key : call->over->partition_by) {
          CollectReferencedColumns(key, table, out);
        }
        for (const OrderByItem& item : call->over->order_by) {
          CollectReferencedColumns(item.expr, table, out);
        }
      }
      if (call->star) {
        // COUNT(*) references no particular column, so it does not prevent an
        // index-only scan -- which is why COUNT(*) over an indexed column is
        // one of the biggest wins this offers.
        return;
      }
      for (const Expr* argument : call->arguments) {
        CollectReferencedColumns(argument, table, out);
      }
      return;
    }
    default:
      return;
  }
}

std::unique_ptr<LogicalOp> Binder::TryIndexScan(TableInfo* table, const Expr* predicate) {
  if (predicate == nullptr) return nullptr;

  std::map<column_id_t, const Expr*> equalities;
  CollectEqualities(predicate, table, &equalities);
  std::map<column_id_t, ColumnRange> ranges;
  CollectRanges(predicate, table, &ranges);
  if (equalities.empty() && ranges.empty()) return nullptr;

  auto gathered = CostModel::Gather(table);
  if (!gathered.ok()) return nullptr;
  const TableStats stats = gathered.value();

  std::unique_ptr<LogicalIndexScan> best;
  PlanCost best_cost;

  for (IndexInfo* index : catalog_->GetTableIndexes(table->oid)) {
    if (index->key_columns.empty()) continue;

    // Consume the longest EQUALITY PREFIX, then optionally range on the next
    // column. That order is forced by how a B+ tree stores composite keys:
    // entries are sorted by the whole key, so a range on column i is contiguous
    // only once columns 0..i-1 are pinned to a single value.
    //
    // An index on (a, b) therefore serves `a = 1 AND b > 5`, and `a > 1`, but
    // NOT `b > 5` alone -- those entries are scattered across every value of a.
    std::vector<BoundExpr*> key_values;
    size_t prefix = 0;
    bool failed = false;
    while (prefix < index->key_columns.size()) {
      auto it = equalities.find(index->key_columns[prefix]);
      if (it == equalities.end()) break;
      auto bound = BindExpr(it->second);
      if (!bound.ok()) {
        failed = true;
        break;
      }
      // `id = other + 1` has no single key to look up. Stop the prefix here.
      if (!IsRowIndependent(bound.value()) ||
          !ConvertLiteral(table->schema.column(index->key_columns[prefix]).type, bound.value())
               .ok()) {
        break;
      }
      key_values.push_back(bound.value());
      ++prefix;
    }
    if (failed) continue;

    auto scan = std::make_unique<LogicalIndexScan>();
    scan->table = table;
    scan->index = index;
    scan->key_values = std::move(key_values);

    if (prefix < index->key_columns.size()) {
      auto range = ranges.find(index->key_columns[prefix]);
      if (range != ranges.end()) {
        const TypeId type = table->schema.column(index->key_columns[prefix]).type;
        if (range->second.lower.value != nullptr) {
          auto bound = BindExpr(range->second.lower.value);
          if (!bound.ok()) continue;
          if (IsRowIndependent(bound.value()) && ConvertLiteral(type, bound.value()).ok()) {
            scan->lower = bound.value();
            scan->lower_inclusive = range->second.lower.inclusive;
          }
        }
        if (range->second.upper.value != nullptr) {
          auto bound = BindExpr(range->second.upper.value);
          if (!bound.ok()) continue;
          if (IsRowIndependent(bound.value()) && ConvertLiteral(type, bound.value()).ok()) {
            scan->upper = bound.value();
            scan->upper_inclusive = range->second.upper.inclusive;
          }
        }
      }
    }

    // Neither an equality prefix nor a bound means walking every entry and then
    // fetching every row -- strictly worse than a table scan, because it visits
    // two structures instead of one.
    if (scan->key_values.empty() && scan->lower == nullptr && scan->upper == nullptr) {
      continue;
    }

    // COST, not first-fit. Several indexes may apply, and an unselective one is
    // slower than reading the table: it walks two structures and fetches rows in
    // index order rather than sequentially.
    const PlanCost cost = CostModel::IndexScan(
        stats, scan->key_values.size(),
        scan->lower != nullptr || scan->upper != nullptr,
        scan->lower != nullptr && scan->upper != nullptr);
    if (best == nullptr || cost.IsBetterThan(best_cost)) {
      best_cost = cost;
      best = std::move(scan);
    }
  }

  // An index only wins if it beats reading the table outright.
  if (best != nullptr &&
      (force_indexes_ || best_cost.IsBetterThan(CostModel::SequentialScan(stats)))) {
    return best;
  }
  return nullptr;
}

int Binder::JoinSideOf(const BoundExpr* expr, size_t left_width) {
  if (expr == nullptr) return -1;
  std::set<column_id_t> columns;
  CollectBoundColumns(expr, &columns);
  if (columns.empty()) return -1;   // a constant: belongs to neither side

  bool left = false;
  bool right = false;
  for (const column_id_t column : columns) {
    if (column < left_width) {
      left = true;
    } else {
      right = true;
    }
  }
  if (left && right) return 2;
  return left ? 0 : 1;
}

void Binder::ExtractJoinKeys(const BoundExpr* condition, size_t left_width,
                             std::vector<BoundExpr*>* left_keys,
                             std::vector<BoundExpr*>* right_keys) const {
  if (condition == nullptr || condition->kind != BoundExprType::kBinaryOp) return;
  const auto* binary = static_cast<const BoundBinaryOp*>(condition);

  // AND splits into independent conjuncts, each of which may contribute a key
  // pair. OR does not: a row satisfying either side could match anything, so
  // there is no single key to hash on.
  if (binary->op == BinaryOp::kAnd) {
    ExtractJoinKeys(binary->left, left_width, left_keys, right_keys);
    ExtractJoinKeys(binary->right, left_width, left_keys, right_keys);
    return;
  }
  if (binary->op != BinaryOp::kEquals) return;

  const int left_side = JoinSideOf(binary->left, left_width);
  const int right_side = JoinSideOf(binary->right, left_width);

  // Each side must read exactly one input, and they must differ. `a.x = a.y`
  // is a filter on one input; `a.x + b.y = 5` reads both on one side and has no
  // usable key.
  if (left_side == 0 && right_side == 1) {
    left_keys->push_back(binary->left);
    right_keys->push_back(binary->right);
  } else if (left_side == 1 && right_side == 0) {
    left_keys->push_back(binary->right);
    right_keys->push_back(binary->left);
  }
}

Result<std::unique_ptr<LogicalOp>> Binder::BindSelect(const SelectStmt* stmt) {
  if (StackIsLow()) return Status{StatusCode::kBindError, "the statement is nested too deeply"};
  const size_t visible = common_tables_.size();
  for (const CommonTable& table : stmt->with) {
    for (size_t i = visible; i < common_tables_.size(); ++i) {
      if (IEquals(common_tables_[i]->name, table.name)) {
        return Status{StatusCode::kBindError,
                      "WITH defines '" + std::string{table.name} + "' twice"};
      }
    }
    common_tables_.push_back(&table);
  }
  auto plan = stmt->set_op != SetOp::kNone ? BindSetOperation(stmt) : BindPlainSelect(stmt);
  common_tables_.resize(visible);
  return plan;
}

Result<std::unique_ptr<LogicalOp>> Binder::BindSetOperation(const SelectStmt* stmt) {
  auto node = std::make_unique<LogicalSetOp>();
  node->op = stmt->set_op;
  node->all = stmt->set_all;

  std::vector<Column> left;
  std::vector<Column> right;
  SLATE_ASSIGN_OR_RETURN(auto left_plan, BindNested(stmt->left, Nested::kDerived, &left));
  SLATE_ASSIGN_OR_RETURN(auto right_plan, BindNested(stmt->right, Nested::kDerived, &right));
  const std::string name = SetOpName(stmt->set_op);
  if (left.size() != right.size()) {
    return Status{StatusCode::kBindError, name + " needs the same number of columns on both sides, "
                                              "not " + std::to_string(left.size()) + " and " +
                                              std::to_string(right.size())};
  }
  for (size_t i = 0; i < left.size(); ++i) {
    const TypeId type = CommonType(left[i].type, right[i].type);
    if (type == TypeId::kInvalid &&
        (left[i].type != TypeId::kInvalid || right[i].type != TypeId::kInvalid)) {
      return Status{StatusCode::kBindError, name + " cannot combine " + TypeName(left[i].type) +
                                                " and " + TypeName(right[i].type) +
                                                " in column " + std::to_string(i + 1)};
    }
    left[i].type = type;
    left[i].nullable = left[i].nullable || right[i].nullable;
    node->types.push_back(type);
    node->names.push_back(left[i].name);
  }
  node->children.push_back(std::move(left_plan));
  node->children.push_back(std::move(right_plan));
  out_->output_names = node->names;
  output_columns_ = std::move(left);
  return std::unique_ptr<LogicalOp>{std::move(node)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindPlainSelect(const SelectStmt* stmt) {
  std::unique_ptr<LogicalOp> plan;
  if (stmt->from != nullptr) {
    SLATE_ASSIGN_OR_RETURN(plan, BindFrom(stmt->from));
  }

  // Resolved once, before anything reads them: the index choices below must see
  // the same keys the sort does.
  std::vector<OrderByItem> order_by(stmt->order_by.begin(), stmt->order_by.end());
  for (OrderByItem& item : order_by) {
    SLATE_ASSIGN_OR_RETURN(const Expr* target,
                           ResolveOutputReference(item.expr, stmt, /*columns_first=*/false));
    item.expr = const_cast<Expr*>(target);
  }
  std::vector<const Expr*> group_by;
  for (const Expr* key : stmt->group_by) {
    SLATE_ASSIGN_OR_RETURN(const Expr* target,
                           ResolveOutputReference(key, stmt, /*columns_first=*/true));
    group_by.push_back(target);
  }

  if (stmt->where != nullptr) {
    if (plan == nullptr) {
      return Status{StatusCode::kBindError, "WHERE requires a FROM clause"};
    }
    // Swap the scan for an index lookup when the predicate allows it. The
    // Filter stays regardless: an index narrows the rows examined, it does not
    // remove the need to check the predicate (a composite index may match on a
    // prefix, and the filter may contain terms the index does not cover).
    if (plan->kind == LogicalOpType::kGet && scope_.size() == 1) {
      if (auto index_scan = TryIndexScan(scope_[0].table, stmt->where)) {
        plan = std::move(index_scan);
      }
    }
    SLATE_ASSIGN_OR_RETURN(BoundExpr* predicate, BindExpr(stmt->where));
    if (predicate->type != TypeId::kBoolean && predicate->type != TypeId::kInvalid) {
      return Status{StatusCode::kBindError, std::string{"WHERE requires BOOLEAN, got "} +
                                                TypeName(predicate->type)};
    }
    auto filter = std::make_unique<LogicalFilter>();
    filter->predicate = predicate;
    filter->children.push_back(std::move(plan));
    plan = std::move(filter);
  }

  // A window function reads every row before the first comes out.
  bool has_window = false;
  for (const SelectItem& item : stmt->select_list) {
    if (Contains(item.expr, CallKind::kWindow)) has_window = true;
  }
  for (const OrderByItem& item : order_by) {
    if (Contains(item.expr, CallKind::kWindow)) has_window = true;
  }

  // No WHERE selected an index, but an ORDER BY might still justify one: a full
  // scan of the index returns rows already sorted, which removes the blocking
  // Sort entirely.
  //
  // This is a genuine trade rather than a free win -- walking the index and
  // fetching each row touches two structures instead of one, so it is worth it
  // when the Sort would otherwise buffer everything, and not worth it for a
  // small table. Without statistics there is no way to tell, so it is taken
  // only when a LIMIT is present, where the saving is unambiguous: the scan
  // stops after N rows instead of sorting the table to find them.
  if (plan != nullptr && plan->kind == LogicalOpType::kGet && scope_.size() == 1 &&
      !order_by.empty() && stmt->limit != nullptr && !has_window) {
    if (auto ordered = TryOrderedIndexScan(scope_[0].table, order_by)) {
      plan = std::move(ordered);
    }
  }

  // A query aggregates if it says GROUP BY, or if any select-list or HAVING
  // expression contains an aggregate. `SELECT COUNT(*) FROM t` has no GROUP BY
  // and is still one group -- the group of everything.
  bool has_aggregate = !stmt->group_by.empty() || stmt->having != nullptr;
  for (const SelectItem& item : stmt->select_list) {
    if (ContainsAggregate(item.expr)) has_aggregate = true;
  }
  for (const OrderByItem& item : order_by) {
    // `ORDER BY SUM(x)` alone does not make a query group, but OVER may hide one
    // that has to.
    if (has_window && ContainsAggregate(item.expr)) has_aggregate = true;
  }

  std::unique_ptr<LogicalAggregate> aggregate;
  if (has_aggregate) {
    if (plan == nullptr) {
      return Status{StatusCode::kBindError, "aggregates require a FROM clause"};
    }
    aggregate = std::make_unique<LogicalAggregate>();

    // Grouping keys are bound BEFORE aggregate_ is set, because a key is an
    // ordinary column reference rather than an aggregate.
    for (const Expr* key : group_by) {
      if (ContainsAggregate(key)) {
        return Status{StatusCode::kBindError, "GROUP BY cannot contain an aggregate"};
      }
      SLATE_ASSIGN_OR_RETURN(BoundExpr* bound_key, BindExpr(key));
      aggregate->group_keys.push_back(bound_key);
      group_key_forms_.push_back(ToSExpression(key));
      group_key_types_.push_back(bound_key->type);
    }
    aggregate_ = aggregate.get();
  }

  BoundExpr* having = nullptr;
  if (stmt->having != nullptr) {
    // HAVING is bound INSIDE the aggregate scope, which is why it can see
    // aggregates and WHERE cannot: WHERE runs before grouping exists.
    SLATE_ASSIGN_OR_RETURN(having, BindExpr(stmt->having));
    if (having->type != TypeId::kBoolean && having->type != TypeId::kInvalid) {
      return Status{StatusCode::kBindError, std::string{"HAVING requires BOOLEAN, got "} +
                                                TypeName(having->type)};
    }
  }

  if (aggregate != nullptr) {
    aggregate->children.push_back(std::move(plan));
    plan = std::move(aggregate);
    if (having != nullptr) {
      auto filter = std::make_unique<LogicalFilter>();
      filter->predicate = having;
      filter->children.push_back(std::move(plan));
      plan = std::move(filter);
    }
  }

  // ORDER BY is bound BEFORE the projection, against the base table's columns.
  //
  // The pipeline places Sort above Projection, so by execution time a row holds
  // projected values -- a key referring to base column 2 would index past the
  // end of a one-column projected row. Binding here and *carrying the key into
  // the projection* keeps the reference valid: ORDER BY may name a column the
  // SELECT list does not, which is legal SQL and requires the value to survive
  // the projection.
  if (has_window) {
    if (plan == nullptr) {
      return Status{StatusCode::kBindError, "window functions require a FROM clause"};
    }
    windows_.op = std::make_unique<LogicalWindow>();
  }
  std::vector<LogicalSort::SortKey> sort_keys;
  for (const OrderByItem& item : order_by) {
    SLATE_ASSIGN_OR_RETURN(BoundExpr* key, BindExpr(item.expr));
    sort_keys.push_back(LogicalSort::SortKey{key, item.descending});
  }

  // Projection, with * expanded against the scope.
  auto projection = std::make_unique<LogicalProjection>();
  for (const SelectItem& item : stmt->select_list) {
    if (item.expr->type == NodeType::kStar) {
      const auto* star = static_cast<const StarExpr*>(item.expr);
      bool expanded_any = false;
      for (const ScopeEntry& entry : scope_) {
        if (!star->table.empty() && !IEquals(entry.name, star->table)) continue;
        expanded_any = true;
        const auto columns = static_cast<column_id_t>(entry.table->schema.column_count());
        for (column_id_t i = 0; i < columns; ++i) {
          const Column& column = entry.table->schema.column(i);
          auto* node = Make<BoundColumnRef>(BoundExprType::kColumnRef, column.type);
          node->table_index = entry.index;
          node->column_index = static_cast<column_id_t>(entry.column_offset + i);
          node->nullable = column.nullable || entry.nullable_side;
          node->name = column.name;
          projection->expressions.push_back(node);
          projection->names.push_back(column.name);
        }
      }
      if (!expanded_any) {
        return Status{StatusCode::kBindError, star->table.empty()
                                                  ? "* requires a FROM clause"
                                                  : "no table named '" +
                                                        std::string{star->table} + "'"};
      }
      continue;
    }

    SLATE_ASSIGN_OR_RETURN(BoundExpr* bound, BindExpr(item.expr));
    projection->expressions.push_back(bound);
    if (!item.alias.empty()) {
      projection->names.emplace_back(item.alias);
    } else if (item.expr->type == NodeType::kColumnRef) {
      projection->names.emplace_back(static_cast<const ColumnRefExpr*>(item.expr)->column);
    } else {
      projection->names.push_back("column" + std::to_string(projection->names.size() + 1));
    }
  }
  // Results come after the columns of the rows the windows read. How many those
  // are is known only now: any expression above may have added an aggregate.
  std::unique_ptr<LogicalWindow> window = std::move(windows_.op);
  const size_t window_input = aggregate_ != nullptr
                                  ? aggregate_->group_keys.size() + aggregate_->aggregates.size()
                                  : ScopeWidth();
  for (BoundColumnRef* reference : windows_.references) {
    reference->column_index = static_cast<column_id_t>(window_input + reference->column_index);
  }
  windows_ = {};

  // Any ORDER BY key that is not already produced is appended to the
  // projection and dropped afterwards -- the standard "extra output column"
  // trick, which is why ORDER BY on an unselected column works at all.
  const size_t visible_columns = projection->expressions.size();
  std::vector<LogicalSort::SortKey> rewritten_keys;
  for (const LogicalSort::SortKey& key : sort_keys) {
    size_t position = projection->expressions.size();
    for (size_t i = 0; i < projection->expressions.size(); ++i) {
      if (ToSExpression(projection->expressions[i]) == ToSExpression(key.expr)) {
        position = i;
        break;
      }
    }
    if (position == projection->expressions.size()) {
      // The extra column would take part in DISTINCT and let duplicates through.
      if (stmt->distinct) {
        return Status{StatusCode::kBindError,
                      "with SELECT DISTINCT, ORDER BY must use columns from the select list"};
      }
      projection->expressions.push_back(key.expr);
      projection->names.push_back("__sort" + std::to_string(position));
    }
    // The sort now reads the PROJECTED row, so its key is a positional
    // reference into that row rather than into the base table.
    auto* reference = Make<BoundColumnRef>(BoundExprType::kColumnRef, key.expr->type);
    reference->table_index = 0;
    reference->column_index = static_cast<column_id_t>(position);
    reference->name = "__sort";
    rewritten_keys.push_back(LogicalSort::SortKey{reference, key.descending});
  }

  projection->visible_columns = visible_columns;

  // INDEX-ONLY: if an index scan is at the bottom and its columns cover every
  // column this query touches, the heap fetch can be skipped entirely.
  //
  // Decided HERE rather than in TryIndexScan because it needs the select list,
  // which is not bound until now -- and covering depends on every referenced
  // column, including those in WHERE and ORDER BY.
  if (plan != nullptr && scope_.size() == 1) {
    // Walk down to the scan, gathering columns from every operator passed on
    // the way. An AGGREGATE is included: its grouping keys and aggregate
    // arguments read base columns, and they are collected from the BOUND plan
    // rather than the AST so none can be overlooked.
    std::set<column_id_t> needed;
    LogicalOp* cursor = plan.get();
    while (cursor != nullptr) {
      if (cursor->kind == LogicalOpType::kFilter) {
        // The HAVING filter above an aggregate reads aggregate outputs, not
        // columns; CollectBoundColumns returns nothing for those.
        CollectBoundColumns(static_cast<LogicalFilter*>(cursor)->predicate, &needed);
      } else if (cursor->kind == LogicalOpType::kAggregate) {
        // Walking THROUGH the aggregate is what makes COUNT(*) index-only: the
        // covering check previously stopped here, so an aggregate always forced
        // a heap fetch.
        //
        // The columns are collected here as well as from the AST below. That is
        // REDUNDANT -- CollectReferencedColumns already walks kFunctionCall
        // arguments and GROUP BY keys, and a mutation test confirmed removing
        // this loop does not change any decision. It is kept because the two
        // paths can drift: a future expression form the AST walk does not
        // recognise would still be caught here, working from resolved positions
        // rather than syntax. Belt and braces on a check whose failure mode is
        // a wrong answer rather than a slow query.
        const auto* aggregate_op = static_cast<LogicalAggregate*>(cursor);
        for (const BoundExpr* key : aggregate_op->group_keys) {
          CollectBoundColumns(key, &needed);
        }
        for (const LogicalAggregate::Aggregate& item : aggregate_op->aggregates) {
          // COUNT(*) has no argument, which is exactly why any index covers it.
          CollectBoundColumns(item.argument, &needed);
        }
      } else if (cursor->kind != LogicalOpType::kProjection) {
        break;   // anything else may reorder or reshape rows; stop here
      }
      cursor = cursor->children.empty() ? nullptr : cursor->children[0].get();
    }

    if (cursor != nullptr && cursor->kind == LogicalOpType::kIndexScan) {
      auto* scan = static_cast<LogicalIndexScan*>(cursor);

      for (const SelectItem& item : stmt->select_list) {
        CollectReferencedColumns(item.expr, scan->table, &needed);
      }
      CollectReferencedColumns(stmt->where, scan->table, &needed);
      // And from the bound select list, which alone knows what its subqueries read
      // from this row. Above an aggregate its columns are slots, not columns.
      if (!has_aggregate) {
        for (const BoundExpr* bound : projection->expressions) {
          CollectBoundColumns(bound, &needed);
        }
        if (window != nullptr) {
          for (const LogicalWindow::Window& over : window->windows) {
            for (const BoundExpr* key : over.partition_by) CollectBoundColumns(key, &needed);
            for (const LogicalSort::SortKey& key : over.order_by) {
              CollectBoundColumns(key.expr, &needed);
            }
          }
          for (const LogicalWindow::Function& function : window->functions) {
            for (const BoundExpr* argument : function.arguments) {
              CollectBoundColumns(argument, &needed);
            }
          }
          // What the windows add is not the table's.
          needed.erase(needed.lower_bound(static_cast<column_id_t>(window_input)), needed.end());
        }
      }
      for (const OrderByItem& item : order_by) {
        CollectReferencedColumns(item.expr, scan->table, &needed);
      }
      CollectReferencedColumns(stmt->having, scan->table, &needed);
      for (const Expr* key : group_by) {
        CollectReferencedColumns(key, scan->table, &needed);
      }

      const bool covered =
          std::all_of(needed.begin(), needed.end(), [&](column_id_t column) {
            return std::find(scan->index->key_columns.begin(),
                             scan->index->key_columns.end(),
                             column) != scan->index->key_columns.end();
          });
      if (covered) {
        scan->index_only = true;
        // Map each of the table's columns to its position in the key, so the
        // executor can build a row from the encoded key alone.
        scan->projected_key_positions.assign(scan->table->schema.column_count(),
                                             static_cast<size_t>(-1));
        for (size_t i = 0; i < scan->index->key_columns.size(); ++i) {
          scan->projected_key_positions[scan->index->key_columns[i]] = i;
        }
      }
    }
  }

  if (window != nullptr) {
    window->children.push_back(std::move(plan));
    plan = std::move(window);
  }
  if (plan != nullptr) projection->children.push_back(std::move(plan));
  out_->output_names.assign(projection->names.begin(),
                            projection->names.begin() + static_cast<long>(visible_columns));
  std::vector<Column> output;
  for (size_t i = 0; i < visible_columns; ++i) {
    output.push_back(Column{projection->names[i], projection->expressions[i]->type, 0,
                            projection->expressions[i]->nullable, std::nullopt});
  }
  plan = std::move(projection);

  if (stmt->distinct) {
    auto distinct = std::make_unique<LogicalDistinct>();
    distinct->children.push_back(std::move(plan));
    plan = std::move(distinct);
  }

  if (!rewritten_keys.empty()) {
    // An index scan already emits rows in key order, so a Sort on that same
    // prefix is redundant. Removing it matters more than it looks: Sort is a
    // BLOCKING operator -- it buffers every input row before emitting the first
    // -- so eliminating it turns `ORDER BY id LIMIT 10` from "read and sort the
    // whole table" into "read ten rows".
    if (!SortIsRedundant(plan.get(), order_by)) {
      auto sort = std::make_unique<LogicalSort>();
      sort->keys = rewritten_keys;
      sort->children.push_back(std::move(plan));
      plan = std::move(sort);
    }
  }

  if (stmt->limit != nullptr || stmt->offset != nullptr) {
    auto limit = std::make_unique<LogicalLimit>();
    if (stmt->limit != nullptr) {
      SLATE_ASSIGN_OR_RETURN(BoundExpr* bound, BindExpr(stmt->limit));
      SLATE_ASSIGN_OR_RETURN(limit->limit, ConstantInteger(bound));
    }
    if (stmt->offset != nullptr) {
      SLATE_ASSIGN_OR_RETURN(BoundExpr* bound, BindExpr(stmt->offset));
      SLATE_ASSIGN_OR_RETURN(limit->offset, ConstantInteger(bound));
    }
    limit->children.push_back(std::move(plan));
    plan = std::move(limit);
  }
  output_columns_ = std::move(output);
  return plan;
}

Result<std::unique_ptr<LogicalOp>> Binder::BindInsert(const InsertStmt* stmt) {
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveWritableTable(stmt->table));

  const Schema& schema = table->schema;
  const auto column_count = static_cast<column_id_t>(schema.column_count());

  // Map the statement's column list onto schema positions. An omitted list
  // means every column in schema order.
  std::vector<column_id_t> targets;
  if (stmt->columns.empty()) {
    for (column_id_t i = 0; i < column_count; ++i) targets.push_back(i);
  } else {
    for (std::string_view name : stmt->columns) {
      auto index = schema.ColumnIndex(name);
      if (!index.ok()) {
        return Status{StatusCode::kBindError,
                      "no such column: " + std::string{name} + " in table " + table->name};
      }
      if (std::find(targets.begin(), targets.end(), index.value()) != targets.end()) {
        return Status{StatusCode::kBindError,
                      "column '" + std::string{name} + "' is listed twice"};
      }
      targets.push_back(index.value());
    }
  }

  auto insert = std::make_unique<LogicalInsert>();
  insert->table = table;
  insert->target_columns = targets;
  SLATE_RETURN_IF_ERROR(BindWriteRules(table, Write::kInsert));

  if (stmt->source != nullptr) {
    // INSERT ... SELECT. The source is bound in a FRESH scope, exactly like a
    // subquery: its names resolve against its own FROM clause, not the target
    // table's. Without that, `INSERT INTO t SELECT id FROM t` would be
    // ambiguous about which `id` it means.
    std::vector<Column> produced;
    SLATE_ASSIGN_OR_RETURN(auto source, BindNested(stmt->source, Nested::kIsolated, &produced));

    // Arity is checked at bind time rather than discovered mid-insert, when
    // half the rows would already be written.
    if (produced.size() != targets.size()) {
      return Status{StatusCode::kBindError,
                    "the SELECT produces " + std::to_string(produced.size()) +
                        " column(s) but " + std::to_string(targets.size()) + " were specified"};
    }
    for (size_t i = 0; i < produced.size(); ++i) {
      const Column& column = schema.column(targets[i]);
      if (!IsAssignable(produced[i].type, column.type)) {
        return Status{StatusCode::kBindError,
                      "cannot store " + std::string{TypeName(produced[i].type)} + " in column '" +
                          column.name + "' of type " + TypeName(column.type)};
      }
    }
    for (const Column& column : schema.columns()) {
      SLATE_ASSIGN_OR_RETURN(const Value value,
                             column.default_text.has_value()
                                 ? ParseValue(*column.default_text, column.type, column.max_length)
                                 : Result<Value>{Value::Null(column.type)});
      insert->defaults.push_back(value);
    }
    insert->children.push_back(std::move(source));
    return std::unique_ptr<LogicalOp>{std::move(insert)};
  }

  for (const std::span<Expr*>& row : stmt->rows) {
    if (row.size() != targets.size()) {
      return Status{StatusCode::kBindError,
                    "row has " + std::to_string(row.size()) + " values but " +
                        std::to_string(targets.size()) + " columns were specified"};
    }
    // Build a full-width row so the executor never has to consult the column
    // list again. Unmentioned columns get their DEFAULT, or NULL if they may.
    std::vector<BoundExpr*> values(column_count, nullptr);
    for (size_t i = 0; i < row.size(); ++i) {
      SLATE_ASSIGN_OR_RETURN(BoundExpr* value, BindExpr(row[i]));
      const Column& column = schema.column(targets[i]);
      if (!IsAssignable(value->type, column.type)) {
        return Status{StatusCode::kBindError, "cannot store " + std::string{TypeName(value->type)} +
                                                  " in column '" + column.name + "' of type " +
                                                  TypeName(column.type)};
      }
      values[targets[i]] = value;
    }
    for (column_id_t i = 0; i < column_count; ++i) {
      if (values[i] != nullptr) continue;
      const Column& column = schema.column(i);
      auto* constant = Make<BoundConstant>(BoundExprType::kConstant, column.type);
      if (column.default_text.has_value()) {
        SLATE_ASSIGN_OR_RETURN(constant->value, ParseValue(*column.default_text, column.type,
                                                           column.max_length));
      } else if (!column.nullable) {
        return Status{StatusCode::kBindError,
                      "column '" + column.name + "' is NOT NULL and has no value"};
      } else {
        constant->value = Value::Null(column.type);
      }
      values[i] = constant;
    }
    insert->rows.push_back(std::move(values));
  }
  return std::unique_ptr<LogicalOp>{std::move(insert)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindUpdate(const UpdateStmt* stmt) {
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveWritableTable(stmt->table));

  auto get = std::make_unique<LogicalGet>();
  get->table = table;
  get->table_index = 0;
  scope_.push_back(ScopeEntry{table->name, table, 0});
  std::unique_ptr<LogicalOp> plan = std::move(get);

  if (stmt->where != nullptr) {
    if (auto index_scan = TryIndexScan(table, stmt->where)) plan = std::move(index_scan);
    SLATE_ASSIGN_OR_RETURN(BoundExpr* predicate, BindExpr(stmt->where));
    if (predicate->type != TypeId::kBoolean && predicate->type != TypeId::kInvalid) {
      return Status{StatusCode::kBindError, "WHERE requires BOOLEAN"};
    }
    auto filter = std::make_unique<LogicalFilter>();
    filter->predicate = predicate;
    filter->children.push_back(std::move(plan));
    plan = std::move(filter);
  }

  auto update = std::make_unique<LogicalUpdate>();
  update->table = table;
  for (const UpdateStmt::Assignment& assignment : stmt->assignments) {
    auto index = table->schema.ColumnIndex(assignment.column);
    if (!index.ok()) {
      return Status{StatusCode::kBindError, "no such column: " + std::string{assignment.column}};
    }
    if (std::find(update->columns.begin(), update->columns.end(), index.value()) !=
        update->columns.end()) {
      return Status{StatusCode::kBindError,
                    "column '" + std::string{assignment.column} + "' is assigned twice"};
    }
    SLATE_ASSIGN_OR_RETURN(BoundExpr* value, BindExpr(assignment.value));
    const Column& column = table->schema.column(index.value());
    if (!IsAssignable(value->type, column.type)) {
      return Status{StatusCode::kBindError, "cannot store " + std::string{TypeName(value->type)} +
                                                " in column '" + column.name + "'"};
    }
    if (!column.nullable && value->kind == BoundExprType::kConstant &&
        static_cast<BoundConstant*>(value)->value.IsNull()) {
      return Status{StatusCode::kBindError, "column '" + column.name + "' is NOT NULL"};
    }
    update->columns.push_back(index.value());
    update->values.push_back(value);
  }
  SLATE_RETURN_IF_ERROR(BindWriteRules(table, Write::kUpdate, update->columns));
  update->children.push_back(std::move(plan));
  return std::unique_ptr<LogicalOp>{std::move(update)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindDelete(const DeleteStmt* stmt) {
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveWritableTable(stmt->table));

  auto get = std::make_unique<LogicalGet>();
  get->table = table;
  get->table_index = 0;
  scope_.push_back(ScopeEntry{table->name, table, 0});
  std::unique_ptr<LogicalOp> plan = std::move(get);

  if (stmt->where != nullptr) {
    if (auto index_scan = TryIndexScan(table, stmt->where)) plan = std::move(index_scan);
    SLATE_ASSIGN_OR_RETURN(BoundExpr* predicate, BindExpr(stmt->where));
    if (predicate->type != TypeId::kBoolean && predicate->type != TypeId::kInvalid) {
      return Status{StatusCode::kBindError, "WHERE requires BOOLEAN"};
    }
    auto filter = std::make_unique<LogicalFilter>();
    filter->predicate = predicate;
    filter->children.push_back(std::move(plan));
    plan = std::move(filter);
  }

  auto remove = std::make_unique<LogicalDelete>();
  remove->table = table;
  SLATE_RETURN_IF_ERROR(BindWriteRules(table, Write::kDelete));
  remove->children.push_back(std::move(plan));
  return std::unique_ptr<LogicalOp>{std::move(remove)};
}

Result<const BoundExpr*> Binder::BindDefault(const ColumnDef& def) {
  SLATE_ASSIGN_OR_RETURN(BoundExpr* bound, BindExpr(def.default_value));
  if (bound->kind == BoundExprType::kParameter || !IsRowIndependent(bound)) {
    return Status{StatusCode::kBindError,
                  "the DEFAULT of column '" + std::string{def.name} + "' must be a constant"};
  }
  if (!IsAssignable(bound->type, def.type)) {
    return Status{StatusCode::kBindError, "the DEFAULT of column '" + std::string{def.name} +
                                              "' is " + TypeName(bound->type) + ", not " +
                                              TypeName(def.type)};
  }
  return static_cast<const BoundExpr*>(bound);
}

Result<std::unique_ptr<LogicalOp>> Binder::BindCreateTable(const CreateTableStmt* stmt) {
  auto create = std::make_unique<LogicalCreateTable>();
  create->table = std::string{stmt->table};
  if (catalog_->GetTable(stmt->table) != nullptr || catalog_->GetView(stmt->table) != nullptr) {
    if (stmt->if_not_exists && catalog_->GetTable(stmt->table) != nullptr) {
      create->already_exists = true;
      return std::unique_ptr<LogicalOp>{std::move(create)};
    }
    return Status{StatusCode::kBindError, "table '" + std::string{stmt->table} +
                                              "' already exists"};
  }
  std::vector<Column> columns;
  columns.reserve(stmt->columns.size());
  for (const ColumnDef& def : stmt->columns) {
    Column column;
    column.name = std::string{def.name};
    column.type = def.type;
    column.max_length = def.length;
    column.nullable = def.nullable && !def.primary_key;
    columns.push_back(std::move(column));
    const BoundExpr* default_value = nullptr;
    if (def.default_value != nullptr) {
      SLATE_ASSIGN_OR_RETURN(default_value, BindDefault(def));
    }
    create->defaults.push_back(default_value);
  }

  // Schema::Create rejects duplicate names and invalid types, so the binder
  // does not repeat those checks.
  const auto add_key = [&](std::vector<column_id_t> key, bool primary, std::string_view name) {
    for (LogicalCreateTable::Key& existing : create->keys) {
      if (existing.columns == key) {   // PRIMARY KEY UNIQUE: one index does for both
        existing.primary = existing.primary || primary;
        if (existing.index.empty()) existing.index = std::string{name};
        return;
      }
    }
    create->keys.push_back(
        LogicalCreateTable::Key{std::string{name}, std::move(key), primary});
  };
  const auto resolve = [&](std::span<const std::string_view> names, const char* what,
                           bool primary, std::string_view key_name) -> Status {
    std::vector<column_id_t> key;
    for (std::string_view name : names) {
      auto it = std::find_if(columns.begin(), columns.end(),
                             [&](const Column& c) { return IEquals(c.name, name); });
      if (it == columns.end()) {
        return Status{StatusCode::kBindError, std::string{what} + " names unknown column '" +
                                                  std::string{name} + "'"};
      }
      const auto id = static_cast<column_id_t>(it - columns.begin());
      if (std::find(key.begin(), key.end(), id) != key.end()) {
        return Status{StatusCode::kBindError, std::string{what} + " names column '" +
                                                  std::string{name} + "' twice"};
      }
      key.push_back(id);
      if (primary) it->nullable = false;
    }
    add_key(std::move(key), primary, key_name);
    return Status::Ok();
  };

  bool has_primary = !stmt->primary_key.empty();
  if (has_primary) {
    SLATE_RETURN_IF_ERROR(
        resolve(stmt->primary_key, "PRIMARY KEY", true, stmt->primary_key_name));
  }
  for (size_t i = 0; i < stmt->columns.size(); ++i) {
    const ColumnDef& def = stmt->columns[i];
    if (def.primary_key) {
      if (has_primary) {
        return Status{StatusCode::kBindError,
                      "a table has only one PRIMARY KEY; for several columns write "
                      "PRIMARY KEY (a, b)"};
      }
      has_primary = true;
      add_key({static_cast<column_id_t>(i)}, true, def.key_name);
    }
    if (def.unique) add_key({static_cast<column_id_t>(i)}, false, def.key_name);
  }
  for (const CreateTableStmt::UniqueKey& key : stmt->unique_keys) {
    SLATE_RETURN_IF_ERROR(resolve(key.columns, "UNIQUE", false, key.name));
  }

  // Index names are shared by the whole database, so step around any taken.
  std::set<std::string> chosen;
  for (const LogicalCreateTable::Key& key : create->keys) {
    if (key.index.empty()) continue;
    if (catalog_->GetIndex(key.index) != nullptr || !chosen.insert(key.index).second) {
      return Status{StatusCode::kBindError, "index '" + key.index + "' already exists"};
    }
  }
  for (LogicalCreateTable::Key& key : create->keys) {
    if (!key.index.empty()) continue;
    std::string base = create->table;
    if (!key.primary) {
      for (const column_id_t column : key.columns) base += "_" + columns[column].name;
    }
    base += key.primary ? "_pkey" : "_key";
    key.index = base;
    for (int n = 1; catalog_->GetIndex(key.index) != nullptr || chosen.count(key.index) != 0;
         ++n) {
      key.index = base + std::to_string(n);
    }
    chosen.insert(key.index);
  }

  SLATE_ASSIGN_OR_RETURN(create->schema, Schema::Create(std::move(columns)));
  auto info = std::make_unique<TableInfo>();
  info->name = create->table;
  info->schema = create->schema;
  SLATE_RETURN_IF_ERROR(BindConstraints(stmt->constraints, info.get(), &create->keys,
                                        &create->checks, &create->foreign_keys));
  out_->derived_tables.push_back(std::move(info));
  return std::unique_ptr<LogicalOp>{std::move(create)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindDropTable(const DropTableStmt* stmt) {
  auto drop = std::make_unique<LogicalDropTable>();
  if (stmt->if_exists && catalog_->GetTable(stmt->table) == nullptr) {
    return std::unique_ptr<LogicalOp>{std::move(drop)};
  }
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveWritableTable(stmt->table));
  for (const ForeignKeyInfo* key : catalog_->ReferencesTo(table->oid)) {
    if (key->table == table->oid) continue;
    return Status{StatusCode::kBindError,
                  "foreign key '" + key->name + "' of table '" +
                      catalog_->GetTable(key->table)->name + "' refers to '" + table->name +
                      "'; drop that first"};
  }
  SLATE_RETURN_IF_ERROR(CheckNoViewUses(table, {}));
  drop->table = table->name;
  return std::unique_ptr<LogicalOp>{std::move(drop)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindAlterTable(const AlterTableStmt* stmt) {
  const auto error = [](std::string message) {
    return Status{StatusCode::kBindError, std::move(message)};
  };
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveWritableTable(stmt->table));
  auto alter = std::make_unique<LogicalAlterTable>();
  alter->table = table;
  alter->action = stmt->action;

  if (stmt->action == AlterAction::kRenameTable) {
    alter->new_name = std::string{stmt->new_name};
    const TableInfo* taken = catalog_->GetTable(stmt->new_name);
    if ((taken != nullptr && taken != table) ||   // changing only its case is fine
        catalog_->GetView(stmt->new_name) != nullptr) {
      return error("table '" + alter->new_name + "' already exists");
    }
    SLATE_RETURN_IF_ERROR(BindAlterConstraints(stmt, alter.get()));
    return std::unique_ptr<LogicalOp>{std::move(alter)};
  }

  std::vector<Column> columns(table->schema.columns().begin(), table->schema.columns().end());
  column_id_t target = 0;
  if (stmt->action == AlterAction::kDropColumn || stmt->action == AlterAction::kRenameColumn) {
    auto found = table->schema.ColumnIndex(stmt->old_name);
    if (!found.ok()) return error("no such column: " + std::string{stmt->old_name});
    target = found.value();
  }
  switch (stmt->action) {
    case AlterAction::kAddColumn: {
      const ColumnDef& def = stmt->column;
      if (def.primary_key) return error("a PRIMARY KEY cannot be added to an existing table");
      if (def.unique) {
        return error("ADD COLUMN does not take UNIQUE; add the column, then CREATE UNIQUE INDEX");
      }
      Column column;
      column.name = std::string{def.name};
      column.type = def.type;
      column.max_length = def.length;
      column.nullable = def.nullable;
      columns.push_back(std::move(column));
      if (def.default_value != nullptr) {
        SLATE_ASSIGN_OR_RETURN(alter->default_value, BindDefault(def));
      }
      break;
    }
    case AlterAction::kDropColumn:
      if (columns.size() == 1) return error("a table needs at least one column");
      for (const IndexInfo* index : catalog_->GetTableIndexes(table->oid)) {
        if (std::find(index->key_columns.begin(), index->key_columns.end(), target) ==
            index->key_columns.end()) {
          continue;
        }
        return error("column '" + columns[target].name + "' is used by " +
                     (index->is_primary ? "the PRIMARY KEY"
                                        : "index '" + index->name + "'; drop that first"));
      }
      alter->dropped = target;
      columns.erase(columns.begin() + target);
      break;
    case AlterAction::kRenameColumn:
      columns[target].name = std::string{stmt->new_name};
      break;
    case AlterAction::kRenameTable:
    case AlterAction::kAddConstraint:
    case AlterAction::kDropConstraint: break;
  }
  // Rejects a name that is already taken.
  SLATE_ASSIGN_OR_RETURN(alter->schema, Schema::Create(std::move(columns)));
  SLATE_RETURN_IF_ERROR(BindAlterConstraints(stmt, alter.get()));
  return std::unique_ptr<LogicalOp>{std::move(alter)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindDropIndex(const DropIndexStmt* stmt) {
  auto drop = std::make_unique<LogicalDropIndex>();
  const IndexInfo* index = catalog_->GetIndex(stmt->index);
  if (index == nullptr) {
    if (stmt->if_exists) return std::unique_ptr<LogicalOp>{std::move(drop)};
    return Status{StatusCode::kBindError, "no such index: " + std::string{stmt->index}};
  }
  if (index->is_primary) {
    return Status{StatusCode::kBindError,
                  "index '" + index->name + "' enforces a PRIMARY KEY and cannot be dropped"};
  }
  for (const ForeignKeyInfo* key : catalog_->ReferencesTo(index->table_oid)) {
    const IndexInfo* needed = catalog_->FindUniqueIndex(key->ref_table, key->ref_columns);
    std::vector<column_id_t> columns = index->key_columns;
    std::vector<column_id_t> referred = key->ref_columns;
    std::sort(columns.begin(), columns.end());
    std::sort(referred.begin(), referred.end());
    // Another index on the same columns would do, but which one is found is not
    // worth going into.
    if (index->is_unique && needed != nullptr && columns == referred) {
      return Status{StatusCode::kBindError, "foreign key '" + key->name + "' needs index '" +
                                                index->name + "'; drop that first"};
    }
  }
  out_->tables_written.insert(index->table_oid);
  drop->index = index->name;
  return std::unique_ptr<LogicalOp>{std::move(drop)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindCreateIndex(const CreateIndexStmt* stmt) {
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveWritableTable(stmt->table));
  auto create = std::make_unique<LogicalCreateIndex>();
  create->index = std::string{stmt->index};
  create->table = table;
  create->unique = stmt->unique;
  if (catalog_->GetIndex(stmt->index) != nullptr) {
    if (!stmt->if_not_exists) {
      return Status{StatusCode::kAlreadyExists,
                    "index '" + create->index + "' already exists"};
    }
    create->already_exists = true;
  }
  for (std::string_view name : stmt->columns) {
    auto index = table->schema.ColumnIndex(name);
    if (!index.ok()) {
      return Status{StatusCode::kBindError, "no such column: " + std::string{name}};
    }
    create->columns.push_back(index.value());
  }
  return std::unique_ptr<LogicalOp>{std::move(create)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindTransaction(const TransactionStmt* stmt) {
  auto transaction = std::make_unique<LogicalTransaction>();
  transaction->action = stmt->action;
  return std::unique_ptr<LogicalOp>{std::move(transaction)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindStatement(const Statement* statement) {
  if (statement == nullptr) return Status{StatusCode::kBindError, "no statement"};
  switch (statement->type) {
    case NodeType::kSelectStmt:      return BindSelect(static_cast<const SelectStmt*>(statement));
    case NodeType::kInsertStmt:      return BindInsert(static_cast<const InsertStmt*>(statement));
    case NodeType::kUpdateStmt:      return BindUpdate(static_cast<const UpdateStmt*>(statement));
    case NodeType::kDeleteStmt:      return BindDelete(static_cast<const DeleteStmt*>(statement));
    case NodeType::kCreateTableStmt: return BindCreateTable(static_cast<const CreateTableStmt*>(statement));
    case NodeType::kDropTableStmt:   return BindDropTable(static_cast<const DropTableStmt*>(statement));
    case NodeType::kDropIndexStmt:   return BindDropIndex(static_cast<const DropIndexStmt*>(statement));
    case NodeType::kAlterTableStmt:  return BindAlterTable(static_cast<const AlterTableStmt*>(statement));
    case NodeType::kCreateIndexStmt: return BindCreateIndex(static_cast<const CreateIndexStmt*>(statement));
    case NodeType::kCreateViewStmt:  return BindCreateView(static_cast<const CreateViewStmt*>(statement));
    case NodeType::kDropViewStmt:    return BindDropView(static_cast<const DropViewStmt*>(statement));
    case NodeType::kTransactionStmt: return BindTransaction(static_cast<const TransactionStmt*>(statement));
    case NodeType::kExplainStmt:
      if (static_cast<const ExplainStmt*>(statement)->analyze) {
        return Status{StatusCode::kBindError, "EXPLAIN ANALYZE is not supported; use EXPLAIN"};
      }
      out_->explain = true;
      return BindStatement(static_cast<const ExplainStmt*>(statement)->statement);
    default:
      return Status{StatusCode::kBindError, "unsupported statement"};
  }
}

}  // namespace slate
