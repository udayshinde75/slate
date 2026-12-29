// CHECK, FOREIGN KEY and views: the parts of the schema that are kept as SQL, or
// that tie one table to another.
#include "../common/macros.h"
#include "../common/value_cast.h"
#include "binder.h"

#include <algorithm>
#include <cctype>
#include <string>
#include <utility>

namespace slate {
namespace {

constexpr size_t kMaxViewDepth = 50;

Status BindError(std::string message) {
  return Status{StatusCode::kBindError, std::move(message)};
}

std::string Lower(std::string_view text) {
  std::string out{text};
  for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return out;
}

// The tokens of SQL that has parsed before.
Result<std::vector<Token>> Tokens(std::string_view sql, Arena* arena) {
  return Lexer{sql, arena}.Tokenize();
}

std::string QuoteName(std::string_view name) {
  std::string out = "\"";
  for (const char c : name) {
    if (c == '"') out += '"';
    out += c;
  }
  return out + "\"";
}

// `sql` with every mention of one name replaced: a table's where it qualifies a
// column (`t.x`), a column's anywhere else.
Result<std::string> Rename(const std::string& sql, bool is_table, std::string_view from,
                           std::string_view to) {
  Arena arena;
  SLATE_ASSIGN_OR_RETURN(const std::vector<Token> tokens, Tokens(sql, &arena));
  std::string out;
  size_t copied = 0;
  for (size_t i = 0; i + 1 < tokens.size(); ++i) {   // the last one is the end
    const Token& token = tokens[i];
    const TokenType next = tokens[i + 1].type;
    if (token.type != TokenType::kIdentifier || Lower(token.value) != Lower(from)) continue;
    if ((next == TokenType::kDot) != is_table) continue;
    if (next == TokenType::kLParen) continue;                          // a function
    if (i > 0 && tokens[i - 1].type == TokenType::kAs) continue;       // CAST's type
    const auto at = static_cast<size_t>(token.text.data() - sql.data());
    out += sql.substr(copied, at - copied) + QuoteName(to);
    copied = at + token.text.size();
  }
  return out + sql.substr(copied);
}

Result<bool> Mentions(const std::string& sql, std::string_view name) {
  Arena arena;
  SLATE_ASSIGN_OR_RETURN(const std::vector<Token> tokens, Tokens(sql, &arena));
  return std::any_of(tokens.begin(), tokens.end(), [&](const Token& token) {
    return token.type == TokenType::kIdentifier && Lower(token.value) == Lower(name);
  });
}

bool Overlap(const std::vector<column_id_t>& a, const std::vector<column_id_t>& b) {
  return std::any_of(a.begin(), a.end(),
                     [&](column_id_t c) { return std::find(b.begin(), b.end(), c) != b.end(); });
}

}  // namespace

// --- CHECK -----------------------------------------------------------------

Result<BoundCheck> Binder::BindCheck(TableInfo* table, const CheckInfo& check) {
  const std::string what = "CHECK constraint '" + check.name + "'";
  SLATE_ASSIGN_OR_RETURN(ParseResult parsed, Parser::Parse("SELECT " + check.text));
  const auto* select = static_cast<const SelectStmt*>(parsed.statement);
  if (parsed.parameter_count != 0) return BindError(what + " cannot use a parameter");
  if (ContainsAggregate(select->select_list[0].expr)) {
    return BindError(what + " cannot use an aggregate");
  }

  // Nothing but the table's own row is in sight.
  QueryState state;
  SwapState(&state);
  Correlation* const enclosing = std::exchange(correlation_, nullptr);
  scope_.push_back(ScopeEntry{table->name, table, 0});
  const size_t subqueries = out_->subquery_plans.size();
  auto condition = BindExpr(select->select_list[0].expr);
  correlation_ = enclosing;
  SwapState(&state);

  if (!condition.ok()) return BindError(what + ": " + std::string{condition.status().message()});
  if (out_->subquery_plans.size() != subqueries) {
    return BindError(what + " cannot contain a subquery");
  }
  const TypeId type = condition.value()->type;
  if (type != TypeId::kBoolean && type != TypeId::kInvalid) {
    return BindError(what + " requires BOOLEAN, got " + TypeName(type));
  }
  out_->parsed.push_back(std::make_unique<ParseResult>(std::move(parsed)));
  return BoundCheck{check.name, condition.value()};
}

// --- what a write brings with it ---------------------------------------------

Status Binder::BindWriteRules(TableInfo* table, Write write,
                              const std::vector<column_id_t>& columns) {
  // Foreign keys can lead back here: to this table, or around a circle of them.
  std::vector<column_id_t>& seen = rules_seen_[{table->oid, write}];
  const bool first = out_->checks.count(table->oid) == 0;
  bool anything_new = write != Write::kUpdate && !std::exchange(write_seen_[{table->oid, write}],
                                                                true);
  for (const column_id_t column : columns) {
    if (std::find(seen.begin(), seen.end(), column) != seen.end()) continue;
    seen.push_back(column);
    anything_new = true;
  }
  if (!anything_new) return Status::Ok();

  out_->tables_written.insert(table->oid);
  if (first) {
    std::vector<BoundCheck>& checks = out_->checks[table->oid];
    for (const CheckInfo& check : table->checks) {
      SLATE_ASSIGN_OR_RETURN(BoundCheck bound, BindCheck(table, check));
      checks.push_back(std::move(bound));
    }
  }

  if (write != Write::kDelete) {
    for (const ForeignKeyInfo& key : table->foreign_keys) {
      if (write == Write::kInsert || Overlap(key.columns, columns)) {
        out_->tables_read.insert(key.ref_table);
      }
    }
  }
  if (write == Write::kInsert) return Status::Ok();
  for (const ForeignKeyInfo* key : catalog_->ReferencesTo(table->oid)) {
    if (write == Write::kUpdate && !Overlap(key->ref_columns, columns)) continue;
    const ForeignKeyAction action = write == Write::kDelete ? key->on_delete : key->on_update;
    TableInfo* child = catalog_->GetTable(key->table);
    switch (action) {
      case ForeignKeyAction::kNoAction:
      case ForeignKeyAction::kRestrict:
        out_->tables_read.insert(key->table);
        break;
      case ForeignKeyAction::kCascade:
        SLATE_RETURN_IF_ERROR(BindWriteRules(child, write, write == Write::kDelete
                                                               ? std::vector<column_id_t>{}
                                                               : key->columns));
        break;
      case ForeignKeyAction::kSetNull:
      case ForeignKeyAction::kSetDefault:
        SLATE_RETURN_IF_ERROR(BindWriteRules(child, Write::kUpdate, key->columns));
        break;
    }
  }
  return Status::Ok();
}

// --- declaring constraints ---------------------------------------------------

Status Binder::BindConstraints(std::span<const ConstraintDef> definitions, TableInfo* table,
                               const std::vector<LogicalCreateTable::Key>* own_keys,
                               std::vector<CheckInfo>* checks,
                               std::vector<ForeignKeyInfo>* foreign_keys) {
  const auto taken = [&](const std::string& name) {
    const auto same = [&](const auto& other) { return Lower(other.name) == Lower(name); };
    return std::any_of(checks->begin(), checks->end(), same) ||
           std::any_of(foreign_keys->begin(), foreign_keys->end(), same);
  };
  for (const ConstraintDef& definition : definitions) {
    std::string name{definition.name};
    if (name.empty()) {
      std::string base = table->name;
      for (std::string_view column : definition.columns) base += "_" + std::string{column};
      base += definition.check.empty() ? "_fkey" : "_check";
      name = base;
      for (int n = 1; taken(name); ++n) name = base + std::to_string(n);
    } else if (taken(name)) {
      return BindError("table '" + table->name + "' already has a constraint '" + name + "'");
    }
    if (!definition.check.empty()) {
      CheckInfo check{name, std::string{definition.check}};
      SLATE_RETURN_IF_ERROR(BindCheck(table, check).status());
      checks->push_back(std::move(check));
      continue;
    }
    SLATE_ASSIGN_OR_RETURN(ForeignKeyInfo key,
                           BindForeignKey(definition, std::move(name), table, own_keys));
    foreign_keys->push_back(std::move(key));
  }
  return Status::Ok();
}

Result<ForeignKeyInfo> Binder::BindForeignKey(
    const ConstraintDef& definition, std::string name, TableInfo* table,
    const std::vector<LogicalCreateTable::Key>* own_keys) {
  const std::string what = "foreign key '" + name + "'";
  ForeignKeyInfo key;
  key.name = std::move(name);
  key.table = table->oid;
  key.on_delete = definition.on_delete;
  key.on_update = definition.on_update;

  // A table being created is not in the catalog yet, but may refer to itself.
  const bool to_itself = Lower(definition.ref_table) == Lower(table->name);
  TableInfo* target = table;
  if (!to_itself) {
    SLATE_ASSIGN_OR_RETURN(target, ResolveTable(definition.ref_table));
    if (IsSystemTable(target->name)) return BindError(what + " cannot refer to a system table");
  }
  key.ref_table = target->oid;

  const auto resolve = [&](std::span<const std::string_view> names, const TableInfo& in,
                           std::vector<column_id_t>* out) -> Status {
    for (std::string_view column : names) {
      const auto found = in.schema.ColumnIndex(column);
      if (!found.ok()) {
        return BindError(what + ": table '" + in.name + "' has no column '" +
                         std::string{column} + "'");
      }
      if (std::find(out->begin(), out->end(), found.value()) != out->end()) {
        return BindError(what + " names column '" + std::string{column} + "' twice");
      }
      out->push_back(found.value());
    }
    return Status::Ok();
  };
  SLATE_RETURN_IF_ERROR(resolve(definition.columns, *table, &key.columns));
  SLATE_RETURN_IF_ERROR(resolve(definition.ref_columns, *target, &key.ref_columns));

  const bool being_created = to_itself && own_keys != nullptr;
  if (key.ref_columns.empty()) {
    if (being_created) {
      for (const LogicalCreateTable::Key& own : *own_keys) {
        if (own.primary) key.ref_columns = own.columns;
      }
    } else {
      for (const IndexInfo* index : catalog_->GetTableIndexes(target->oid)) {
        if (index->is_primary) key.ref_columns = index->key_columns;
      }
    }
    if (key.ref_columns.empty()) {
      return BindError(what + ": table '" + target->name + "' has no PRIMARY KEY; name the columns");
    }
  }
  if (key.columns.size() != key.ref_columns.size()) {
    return BindError(what + " has " + std::to_string(key.columns.size()) +
                     " column(s) but refers to " + std::to_string(key.ref_columns.size()));
  }

  std::vector<column_id_t> wanted = key.ref_columns;
  std::sort(wanted.begin(), wanted.end());
  const bool unique =
      being_created ? std::any_of(own_keys->begin(), own_keys->end(),
                                  [&](const LogicalCreateTable::Key& own) {
                                    std::vector<column_id_t> have = own.columns;
                                    std::sort(have.begin(), have.end());
                                    return have == wanted;
                                  })
                    : catalog_->FindUniqueIndex(target->oid, wanted) != nullptr;
  if (!unique) {
    return BindError(what + ": the columns it refers to in '" + target->name +
                     "' are not a PRIMARY KEY or UNIQUE");
  }

  for (size_t i = 0; i < key.columns.size(); ++i) {
    const Column& from = table->schema.column(key.columns[i]);
    const Column& to = target->schema.column(key.ref_columns[i]);
    const auto is_string = [](TypeId t) { return t == TypeId::kVarchar || t == TypeId::kText; };
    if (from.type != to.type && !(IsNumeric(from.type) && IsNumeric(to.type)) &&
        !(is_string(from.type) && is_string(to.type))) {
      return BindError(what + ": column '" + from.name + "' is " + TypeName(from.type) +
                       " but '" + to.name + "' is " + TypeName(to.type));
    }
    for (const ForeignKeyAction action : {key.on_delete, key.on_update}) {
      if (action == ForeignKeyAction::kSetNull && !from.nullable) {
        return BindError(what + " says SET NULL, but column '" + from.name + "' is NOT NULL");
      }
    }
  }
  return key;
}

// --- views -------------------------------------------------------------------

Result<std::unique_ptr<LogicalOp>> Binder::BindView(const ViewInfo* view, std::string name) {
  // Running a query uses the stack for every level as well.
  if (view_depth_ >= kMaxViewDepth) {
    return BindError("views are nested more than " + std::to_string(kMaxViewDepth) + " deep");
  }
  SLATE_ASSIGN_OR_RETURN(ParseResult parsed, Parser::Parse(view->definition));
  out_->parsed.push_back(std::make_unique<ParseResult>(std::move(parsed)));
  const auto* stmt = static_cast<const CreateViewStmt*>(out_->parsed.back()->statement);
  out_->views_read.insert(view->oid);

  // The WITH entries around it are not the view's to see.
  std::vector<const CommonTable*> visible = std::exchange(common_tables_, {});
  ++view_depth_;
  auto plan = BindDerived(stmt->query, std::move(name), stmt->columns, Nested::kIsolated);
  --view_depth_;
  common_tables_ = std::move(visible);
  if (!plan.ok()) {
    return Status{plan.status().code(),
                  "view '" + view->name + "': " + std::string{plan.status().message()}};
  }
  return plan;
}

Result<std::unique_ptr<LogicalOp>> Binder::BindCreateView(const CreateViewStmt* stmt) {
  auto create = std::make_unique<LogicalCreateView>();
  create->view = std::string{stmt->view};
  create->definition = std::string{stmt->text};
  if (catalog_->GetView(stmt->view) != nullptr || catalog_->GetTable(stmt->view) != nullptr) {
    if (!stmt->if_not_exists || catalog_->GetView(stmt->view) == nullptr) {
      return BindError("'" + create->view + "' already exists");
    }
    create->already_exists = true;
    return std::unique_ptr<LogicalOp>{std::move(create)};
  }
  if (out_->parameter_count != 0) return BindError("a view cannot use a parameter");
  // Only to see that it works, and what comes out.
  ++view_depth_;
  SLATE_RETURN_IF_ERROR(
      BindDerived(stmt->query, create->view, stmt->columns, Nested::kIsolated).status());
  --view_depth_;
  std::set<std::string> names;
  for (const Column& column : scope_.back().table->schema.columns()) {
    if (!names.insert(Lower(column.name)).second) {
      return BindError("the view would have two columns called '" + column.name +
                       "'; give them names with AS, or list them after the view's name");
    }
  }
  scope_.pop_back();
  return std::unique_ptr<LogicalOp>{std::move(create)};
}

Result<std::unique_ptr<LogicalOp>> Binder::BindDropView(const DropViewStmt* stmt) {
  auto drop = std::make_unique<LogicalDropView>();
  const ViewInfo* view = catalog_->GetView(stmt->view);
  if (view == nullptr) {
    if (catalog_->GetTable(stmt->view) != nullptr) {
      return BindError("'" + std::string{stmt->view} + "' is a table; use DROP TABLE");
    }
    if (stmt->if_exists) return std::unique_ptr<LogicalOp>{std::move(drop)};
    return BindError("no such view: " + std::string{stmt->view});
  }
  for (const ViewInfo* other : catalog_->Views()) {
    if (other == view) continue;
    SLATE_ASSIGN_OR_RETURN(const BoundStatement bound, BindViewAlone(other, catalog_));
    if (bound.views_read.count(view->oid) != 0) {
      return BindError("view '" + other->name + "' uses '" + view->name + "'; drop that first");
    }
  }
  drop->view = view->name;
  return std::unique_ptr<LogicalOp>{std::move(drop)};
}

Result<BoundStatement> Binder::BindViewAlone(const ViewInfo* view, Catalog* catalog) {
  BoundStatement out;
  Binder binder(&out, catalog);
  SLATE_ASSIGN_OR_RETURN(out.plan, binder.BindView(view, view->name));
  return out;
}

Status Binder::CheckViews(Catalog* catalog) {
  for (const ViewInfo* view : catalog->Views()) {
    const auto bound = BindViewAlone(view, catalog);
    if (!bound.ok()) {
      return BindError("that would break " + std::string{bound.status().message()});
    }
  }
  return Status::Ok();
}

Status Binder::CheckNoViewUses(const TableInfo* table, std::string_view name) {
  for (const ViewInfo* view : catalog_->Views()) {
    SLATE_ASSIGN_OR_RETURN(const BoundStatement bound, BindViewAlone(view, catalog_));
    if (bound.tables_read.count(table->oid) == 0) continue;
    if (!name.empty()) {
      SLATE_ASSIGN_OR_RETURN(const bool mentioned, Mentions(view->definition, name));
      if (!mentioned) continue;
    }
    return BindError("view '" + view->name + "' uses '" +
                     (name.empty() ? table->name : std::string{name}) + "'; drop the view first");
  }
  return Status::Ok();
}

// --- ALTER TABLE -------------------------------------------------------------

Status Binder::BindAlterConstraints(const AlterTableStmt* stmt, LogicalAlterTable* alter) {
  TableInfo* table = alter->table;
  alter->checks = table->checks;
  alter->foreign_keys = table->foreign_keys;

  switch (stmt->action) {
    case AlterAction::kAddColumn:
    case AlterAction::kAddConstraint: {
      // As the table will be. Known by its present oid, so that a foreign key can
      // point back at it.
      auto altered = std::make_unique<TableInfo>();
      altered->oid = table->oid;
      altered->name = table->name;
      altered->schema = alter->schema;
      const size_t old_checks = alter->checks.size();
      alter->old_foreign_keys = alter->foreign_keys.size();
      SLATE_RETURN_IF_ERROR(BindConstraints(stmt->constraints, altered.get(), nullptr,
                                            &alter->checks, &alter->foreign_keys));
      for (size_t i = old_checks; i < alter->checks.size(); ++i) {
        SLATE_ASSIGN_OR_RETURN(BoundCheck bound, BindCheck(altered.get(), alter->checks[i]));
        alter->new_checks.push_back(std::move(bound));
      }
      out_->derived_tables.push_back(std::move(altered));
      return Status::Ok();
    }

    case AlterAction::kDropConstraint: {
      const auto named = [&](const auto& constraint) {
        return Lower(constraint.name) == Lower(stmt->old_name);
      };
      if (std::erase_if(alter->checks, named) + std::erase_if(alter->foreign_keys, named) == 0) {
        return BindError("table '" + table->name + "' has no CHECK or FOREIGN KEY called '" +
                         std::string{stmt->old_name} + "'");
      }
      alter->old_foreign_keys = alter->foreign_keys.size();
      return Status::Ok();
    }

    case AlterAction::kDropColumn: {
      const std::string& column = table->schema.column(alter->dropped).name;
      for (const CheckInfo& check : table->checks) {
        SLATE_ASSIGN_OR_RETURN(const BoundCheck bound, BindCheck(table, check));
        std::set<column_id_t> used;
        CollectBoundColumns(bound.condition, &used);
        if (used.count(alter->dropped) != 0) {
          return BindError("column '" + column + "' is used by CHECK constraint '" + check.name +
                           "'; drop that first");
        }
      }
      for (ForeignKeyInfo& key : alter->foreign_keys) {
        for (column_id_t& at : key.columns) {
          if (at == alter->dropped) {
            return BindError("column '" + column + "' is used by foreign key '" + key.name +
                             "'; drop that first");
          }
          if (at > alter->dropped) --at;
        }
      }
      alter->old_foreign_keys = alter->foreign_keys.size();
      return CheckNoViewUses(table, column);
    }

    case AlterAction::kRenameColumn:
    case AlterAction::kRenameTable: {
      const bool is_table = stmt->action == AlterAction::kRenameTable;
      for (CheckInfo& check : alter->checks) {
        SLATE_ASSIGN_OR_RETURN(check.text,
                               Rename(check.text, is_table, is_table ? table->name : stmt->old_name,
                                      stmt->new_name));
      }
      alter->old_foreign_keys = alter->foreign_keys.size();
      return CheckNoViewUses(table, is_table ? std::string_view{} : stmt->old_name);
    }
  }
  return Status::Ok();
}

}  // namespace slate
