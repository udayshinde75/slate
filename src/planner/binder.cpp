#include "binder.h"

#include "../common/macros.h"
#include "cost_model.h"

#include <algorithm>
#include <cctype>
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
    return Status{StatusCode::kBindError, "no such table: " + std::string{name}};
  }
  return table;
}

// --- type rules ------------------------------------------------------------

TypeId Binder::CommonType(TypeId left, TypeId right) {
  if (left == right) return left;
  // A NULL literal has no type of its own; it takes the other side's.
  if (left == TypeId::kInvalid) return right;
  if (right == TypeId::kInvalid) return left;

  // Numeric promotion lattice: INTEGER -> BIGINT -> FLOAT -> DOUBLE.
  auto rank = [](TypeId type) -> int {
    switch (type) {
      case TypeId::kBoolean: return 1;
      case TypeId::kInteger: return 2;
      case TypeId::kDate:    return 2;
      case TypeId::kBigInt:  return 3;
      case TypeId::kTimestamp: return 3;
      case TypeId::kFloat:   return 4;
      case TypeId::kDouble:  return 5;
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

Result<BoundExpr*> Binder::BindColumnRef(const ColumnRefExpr* expr) {
  const ScopeEntry* found = nullptr;
  column_id_t column_index = 0;
  size_t matches = 0;

  for (const ScopeEntry& entry : scope_) {
    // Qualified references only consider the named table.
    if (!expr->table.empty() && !IEquals(entry.name, expr->table)) continue;

    auto index = entry.table->schema.ColumnIndex(expr->column);
    if (!index.ok()) continue;
    ++matches;
    found = &entry;
    column_index = index.value();
  }

  if (matches == 0) {
    if (!expr->table.empty()) {
      // Distinguish "no such table in this query" from "no such column in it".
      const bool table_in_scope = std::any_of(
          scope_.begin(), scope_.end(),
          [&](const ScopeEntry& e) { return IEquals(e.name, expr->table); });
      if (!table_in_scope) {
        return Status{StatusCode::kBindError,
                      "no table named '" + std::string{expr->table} + "' in this query"};
      }
    }
    return Status{StatusCode::kBindError, "no such column: " + std::string{expr->column}};
  }
  if (matches > 1) {
    // Naming the candidates is the difference between a usable error and a
    // puzzle.
    std::string candidates;
    for (const ScopeEntry& entry : scope_) {
      if (entry.table->schema.ColumnIndex(expr->column).ok()) {
        if (!candidates.empty()) candidates += " and ";
        candidates += entry.name;
      }
    }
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
  return static_cast<BoundExpr*>(node);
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

bool Binder::ContainsAggregate(const Expr* expr) {
  if (expr == nullptr) return false;
  switch (expr->type) {
    case NodeType::kFunctionCall:
      return true;   // every function slate knows is an aggregate, for now
    case NodeType::kBinaryOp: {
      const auto* binary = static_cast<const BinaryOpExpr*>(expr);
      return ContainsAggregate(binary->left) || ContainsAggregate(binary->right);
    }
    case NodeType::kUnaryOp:
      return ContainsAggregate(static_cast<const UnaryOpExpr*>(expr)->operand);
    case NodeType::kIsNull:
      return ContainsAggregate(static_cast<const IsNullExpr*>(expr)->operand);
    case NodeType::kBetween: {
      const auto* between = static_cast<const BetweenExpr*>(expr);
      return ContainsAggregate(between->value) || ContainsAggregate(between->lower) ||
             ContainsAggregate(between->upper);
    }
    case NodeType::kInList: {
      const auto* in_list = static_cast<const InListExpr*>(expr);
      if (ContainsAggregate(in_list->value)) return true;
      for (const Expr* item : in_list->items) {
        if (ContainsAggregate(item)) return true;
      }
      return false;
    }
    case NodeType::kCase: {
      const auto* case_expr = static_cast<const CaseExpr*>(expr);
      if (ContainsAggregate(case_expr->operand)) return true;
      for (const CaseExpr::Branch& branch : case_expr->branches) {
        if (ContainsAggregate(branch.when) || ContainsAggregate(branch.then)) return true;
      }
      return ContainsAggregate(case_expr->else_result);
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

Result<BoundExpr*> Binder::BindFunctionCall(const FunctionCallExpr* expr) {
  if (aggregate_ == nullptr) {
    return Status{StatusCode::kBindError,
                  "aggregate " + std::string{expr->name} +
                      " is not allowed here (aggregates require a query that groups)"};
  }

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
    in_aggregate_argument_ = true;
    auto argument = BindExpr(expr->arguments[0]);
    in_aggregate_argument_ = false;
    SLATE_RETURN_IF_ERROR(argument.status());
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
      aggregate.type = TypeId::kDouble;   // the average of integers is not an integer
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
    // The left side of IN belongs to the OUTER query, so it is bound before the
    // scope is swapped.
    SLATE_ASSIGN_OR_RETURN(bound_value, BindExpr(value));
  }

  // A fresh scope: the inner query's names resolve against its own FROM clause.
  // Saving and restoring rather than nesting is what makes this uncorrelated --
  // an inner reference to an outer column simply fails to resolve, which is the
  // correct error until correlated subqueries are supported.
  std::vector<ScopeEntry> outer_scope;
  outer_scope.swap(scope_);
  LogicalAggregate* outer_aggregate = aggregate_;
  aggregate_ = nullptr;

  auto plan = BindSelect(query);

  scope_.swap(outer_scope);
  aggregate_ = outer_aggregate;
  SLATE_RETURN_IF_ERROR(plan.status());

  // Cardinality rules, enforced here because only the binder knows the shape.
  const auto* projection = plan.value().get();
  while (projection != nullptr && projection->kind != LogicalOpType::kProjection) {
    projection = projection->children.empty() ? nullptr : projection->children[0].get();
  }
  if (projection != nullptr) {
    const auto* proj = static_cast<const LogicalProjection*>(projection);
    const size_t columns = proj->visible_columns == 0 ? proj->expressions.size()
                                                      : proj->visible_columns;
    if (kind != SubqueryKind::kExists && columns != 1) {
      return Status{StatusCode::kBindError,
                    "a subquery used as a value must return exactly one column, not " +
                        std::to_string(columns)};
    }
  }

  auto* node = Make<BoundSubquery>(BoundExprType::kSubquery,
                                   kind == SubqueryKind::kScalar ? TypeId::kInvalid
                                                                 : TypeId::kBoolean);
  node->subquery_kind = kind;
  node->value = bound_value;
  node->negated = negated;
  node->plan = plan.value().get();
  out_->subquery_plans.push_back(std::move(plan).value());
  return static_cast<BoundExpr*>(node);
}

Result<BoundExpr*> Binder::BindExpr(const Expr* expr) {
  if (expr == nullptr) return Status{StatusCode::kBindError, "missing expression"};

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
        // by construction rather than by a rewrite afterwards.
        const std::string form = ToSExpression(expr);
        for (size_t i = 0; i < group_key_forms_.size(); ++i) {
          if (group_key_forms_[i] != form) continue;
          auto* slot = Make<BoundColumnRef>(BoundExprType::kColumnRef,
                                            group_key_types_[i]);
          slot->column_index = static_cast<column_id_t>(i);
          slot->name = static_cast<const ColumnRefExpr*>(expr)->column;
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
      } else if (IsComparisonOp(binary->op)) {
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
        if (binary->op == BinaryOp::kConcat) {
          result_type = TypeId::kVarchar;
        } else if (IsVariableLength(common)) {
          return Status{StatusCode::kBindError, std::string{"cannot apply "} +
                                                    BinaryOpName(binary->op) + " to strings"};
        } else {
          result_type = common;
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
    SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveTable(base->table));

    const std::string name{base->alias.empty() ? base->table : base->alias};
    // Two entries with the same visible name make every unqualified reference
    // ambiguous and every qualified one arbitrary.
    for (const ScopeEntry& entry : scope_) {
      if (IEquals(entry.name, name)) {
        return Status{StatusCode::kBindError,
                      "table name '" + name + "' appears twice; use an alias"};
      }
    }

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
  const Expr* column_side = binary->left;
  const Expr* value_side = binary->right;
  if (column_side->type != NodeType::kColumnRef) {
    std::swap(column_side, value_side);
  }
  if (column_side->type != NodeType::kColumnRef) return;
  // The value must not itself reference a column, or it varies per row and
  // cannot be a lookup key.
  if (value_side->type == NodeType::kColumnRef) return;

  const auto* column = static_cast<const ColumnRefExpr*>(column_side);
  auto index = table->schema.ColumnIndex(column->column);
  if (!index.ok()) return;
  out->emplace(index.value(), value_side);
}

void Binder::CollectRanges(const Expr* predicate, TableInfo* table,
                           std::map<column_id_t, ColumnRange>* out) const {
  if (predicate == nullptr) return;

  // BETWEEN is two bounds at once, and recognising it here is worth doing
  // because it is how people actually write ranges.
  if (predicate->type == NodeType::kBetween) {
    const auto* between = static_cast<const BetweenExpr*>(predicate);
    if (between->negated || between->value->type != NodeType::kColumnRef) return;
    const auto* column = static_cast<const ColumnRefExpr*>(between->value);
    auto index = table->schema.ColumnIndex(column->column);
    if (!index.ok()) return;
    ColumnRange& range = (*out)[index.value()];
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
  const Expr* column_side = binary->left;
  const Expr* value_side = binary->right;
  if (column_side->type != NodeType::kColumnRef) {
    // `5 < x` is `x > 5`: flipping the operands flips the operator.
    std::swap(column_side, value_side);
    switch (op) {
      case BinaryOp::kLess:         op = BinaryOp::kGreater; break;
      case BinaryOp::kLessEqual:    op = BinaryOp::kGreaterEqual; break;
      case BinaryOp::kGreater:      op = BinaryOp::kLess; break;
      case BinaryOp::kGreaterEqual: op = BinaryOp::kLessEqual; break;
      default: return;
    }
  }
  if (column_side->type != NodeType::kColumnRef) return;
  if (value_side->type == NodeType::kColumnRef) return;

  const auto* column = static_cast<const ColumnRefExpr*>(column_side);
  auto index = table->schema.ColumnIndex(column->column);
  if (!index.ok()) return;

  ColumnRange& range = (*out)[index.value()];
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
    case BoundExprType::kSubquery:
      // The left side of IN belongs to this query; the subquery's own plan does
      // not read this table's columns through this scan.
      CollectBoundColumns(static_cast<const BoundSubquery*>(expr)->value, out);
      return;
    case BoundExprType::kConstant:
    case BoundExprType::kParameter:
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
    case NodeType::kFunctionCall: {
      const auto* call = static_cast<const FunctionCallExpr*>(expr);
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
        if (range->second.lower.value != nullptr) {
          auto bound = BindExpr(range->second.lower.value);
          if (!bound.ok()) continue;
          scan->lower = bound.value();
          scan->lower_inclusive = range->second.lower.inclusive;
        }
        if (range->second.upper.value != nullptr) {
          auto bound = BindExpr(range->second.upper.value);
          if (!bound.ok()) continue;
          scan->upper = bound.value();
          scan->upper_inclusive = range->second.upper.inclusive;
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
  std::unique_ptr<LogicalOp> plan;
  if (stmt->from != nullptr) {
    SLATE_ASSIGN_OR_RETURN(plan, BindFrom(stmt->from));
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
      !stmt->order_by.empty() && stmt->limit != nullptr) {
    if (auto ordered = TryOrderedIndexScan(scope_[0].table, stmt->order_by)) {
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

  std::unique_ptr<LogicalAggregate> aggregate;
  if (has_aggregate) {
    if (plan == nullptr) {
      return Status{StatusCode::kBindError, "aggregates require a FROM clause"};
    }
    aggregate = std::make_unique<LogicalAggregate>();

    // Grouping keys are bound BEFORE aggregate_ is set, because a key is an
    // ordinary column reference rather than an aggregate.
    for (const Expr* key : stmt->group_by) {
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
  std::vector<LogicalSort::SortKey> sort_keys;
  for (const OrderByItem& item : stmt->order_by) {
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
      for (const OrderByItem& item : stmt->order_by) {
        CollectReferencedColumns(item.expr, scan->table, &needed);
      }
      CollectReferencedColumns(stmt->having, scan->table, &needed);
      for (const Expr* key : stmt->group_by) {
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

  if (plan != nullptr) projection->children.push_back(std::move(plan));
  out_->output_names.assign(projection->names.begin(),
                            projection->names.begin() + static_cast<long>(visible_columns));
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
    if (!SortIsRedundant(plan.get(), stmt->order_by)) {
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
  return plan;
}

Result<std::unique_ptr<LogicalOp>> Binder::BindInsert(const InsertStmt* stmt) {
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveTable(stmt->table));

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

  if (stmt->source != nullptr) {
    // INSERT ... SELECT. The source is bound in a FRESH scope, exactly like a
    // subquery: its names resolve against its own FROM clause, not the target
    // table's. Without that, `INSERT INTO t SELECT id FROM t` would be
    // ambiguous about which `id` it means.
    std::vector<ScopeEntry> outer_scope;
    outer_scope.swap(scope_);
    auto source = BindSelect(stmt->source);
    scope_.swap(outer_scope);
    SLATE_RETURN_IF_ERROR(source.status());

    // Arity is checked at bind time rather than discovered mid-insert, when
    // half the rows would already be written.
    const LogicalOp* cursor = source.value().get();
    while (cursor != nullptr && cursor->kind != LogicalOpType::kProjection) {
      cursor = cursor->children.empty() ? nullptr : cursor->children[0].get();
    }
    if (cursor != nullptr) {
      const auto* projection = static_cast<const LogicalProjection*>(cursor);
      const size_t produced = projection->visible_columns == 0
                                  ? projection->expressions.size()
                                  : projection->visible_columns;
      if (produced != targets.size()) {
        return Status{StatusCode::kBindError,
                      "the SELECT produces " + std::to_string(produced) +
                          " column(s) but " + std::to_string(targets.size()) +
                          " were specified"};
      }
    }
    insert->children.push_back(std::move(source).value());
    return std::unique_ptr<LogicalOp>{std::move(insert)};
  }

  for (const std::span<Expr*>& row : stmt->rows) {
    if (row.size() != targets.size()) {
      return Status{StatusCode::kBindError,
                    "row has " + std::to_string(row.size()) + " values but " +
                        std::to_string(targets.size()) + " columns were specified"};
    }
    // Build a full-width row so the executor never has to consult the column
    // list again. Unmentioned columns become NULL here, which the NOT NULL
    // check below then catches.
    std::vector<BoundExpr*> values(column_count, nullptr);
    for (size_t i = 0; i < row.size(); ++i) {
      SLATE_ASSIGN_OR_RETURN(BoundExpr* value, BindExpr(row[i]));
      const Column& column = schema.column(targets[i]);
      if (CommonType(column.type, value->type) == TypeId::kInvalid &&
          value->type != TypeId::kInvalid) {
        return Status{StatusCode::kBindError, "cannot store " + std::string{TypeName(value->type)} +
                                                  " in column '" + column.name + "' of type " +
                                                  TypeName(column.type)};
      }
      values[targets[i]] = value;
    }
    for (column_id_t i = 0; i < column_count; ++i) {
      if (values[i] != nullptr) continue;
      if (!schema.column(i).nullable) {
        return Status{StatusCode::kBindError,
                      "column '" + schema.column(i).name + "' is NOT NULL and has no value"};
      }
      auto* null = Make<BoundConstant>(BoundExprType::kConstant, schema.column(i).type);
      null->value = Value::Null(schema.column(i).type);
      values[i] = null;
    }
    insert->rows.push_back(std::move(values));
  }
  return std::unique_ptr<LogicalOp>{std::move(insert)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindUpdate(const UpdateStmt* stmt) {
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveTable(stmt->table));

  auto get = std::make_unique<LogicalGet>();
  get->table = table;
  get->table_index = 0;
  scope_.push_back(ScopeEntry{table->name, table, 0});
  std::unique_ptr<LogicalOp> plan = std::move(get);

  if (stmt->where != nullptr) {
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
    if (CommonType(column.type, value->type) == TypeId::kInvalid &&
        value->type != TypeId::kInvalid) {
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
  update->children.push_back(std::move(plan));
  return std::unique_ptr<LogicalOp>{std::move(update)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindDelete(const DeleteStmt* stmt) {
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveTable(stmt->table));

  auto get = std::make_unique<LogicalGet>();
  get->table = table;
  get->table_index = 0;
  scope_.push_back(ScopeEntry{table->name, table, 0});
  std::unique_ptr<LogicalOp> plan = std::move(get);

  if (stmt->where != nullptr) {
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
  remove->children.push_back(std::move(plan));
  return std::unique_ptr<LogicalOp>{std::move(remove)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindCreateTable(const CreateTableStmt* stmt) {
  if (catalog_->GetTable(stmt->table) != nullptr) {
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
    column.nullable = def.nullable;
    columns.push_back(std::move(column));
  }
  // Table-level PRIMARY KEY (a, b) makes those columns NOT NULL, matching what
  // a column-level PRIMARY KEY already does.
  for (std::string_view name : stmt->primary_key) {
    auto it = std::find_if(columns.begin(), columns.end(),
                           [&](const Column& c) { return IEquals(c.name, name); });
    if (it == columns.end()) {
      return Status{StatusCode::kBindError,
                    "PRIMARY KEY names unknown column '" + std::string{name} + "'"};
    }
    it->nullable = false;
  }

  // Schema::Create rejects duplicate names and invalid types, so the binder
  // does not repeat those checks.
  SLATE_ASSIGN_OR_RETURN(Schema schema, Schema::Create(std::move(columns)));
  auto create = std::make_unique<LogicalCreateTable>();
  create->table = std::string{stmt->table};
  create->schema = std::move(schema);
  return std::unique_ptr<LogicalOp>{std::move(create)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindDropTable(const DropTableStmt* stmt) {
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveTable(stmt->table));
  auto drop = std::make_unique<LogicalDropTable>();
  drop->table = table->name;
  return std::unique_ptr<LogicalOp>{std::move(drop)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindCreateIndex(const CreateIndexStmt* stmt) {
  SLATE_ASSIGN_OR_RETURN(TableInfo* table, ResolveTable(stmt->table));
  auto create = std::make_unique<LogicalCreateIndex>();
  create->index = std::string{stmt->index};
  create->table = table;
  create->unique = stmt->unique;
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
    case NodeType::kCreateIndexStmt: return BindCreateIndex(static_cast<const CreateIndexStmt*>(statement));
    case NodeType::kTransactionStmt: return BindTransaction(static_cast<const TransactionStmt*>(statement));
    case NodeType::kExplainStmt:
      return BindStatement(static_cast<const ExplainStmt*>(statement)->statement);
    default:
      return Status{StatusCode::kBindError, "unsupported statement"};
  }
}

}  // namespace slate
