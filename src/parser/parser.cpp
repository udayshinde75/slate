#include "parser.h"

#include "../common/macros.h"

#include <string>
#include <vector>

namespace slate {

const char* JoinTypeName(JoinType type) noexcept {
  switch (type) {
    case JoinType::kInner: return "INNER";
    case JoinType::kLeft:  return "LEFT";
    case JoinType::kRight: return "RIGHT";
    case JoinType::kFull:  return "FULL";
    case JoinType::kCross: return "CROSS";
  }
  return "?";
}

Result<ParseResult> Parser::Parse(std::string_view sql) {
  ParseResult result;
  result.sql = std::make_unique<std::string>(sql);
  Parser parser(&result);
  SLATE_RETURN_IF_ERROR(parser.Run(*result.sql));
  return result;
}

Status Parser::Run(std::string_view sql) {
  Lexer lexer(sql, &result_->arena);
  SLATE_ASSIGN_OR_RETURN(tokens_, lexer.Tokenize());

  if (Check(TokenType::kEof)) {
    return Status{StatusCode::kSyntaxError, "empty statement"};
  }
  SLATE_ASSIGN_OR_RETURN(result_->statement, ParseStatement());

  Match(TokenType::kSemicolon);
  if (!Check(TokenType::kEof)) {
    // Refusing trailing input rather than ignoring it. Quietly dropping the
    // second half of "SELECT 1; DROP TABLE t" is how injection stops looking
    // like an error.
    return ErrorAt(Peek(), "unexpected input after the end of the statement");
  }
  return Status::Ok();
}

// --- token plumbing --------------------------------------------------------

const Token& Parser::Peek(size_t ahead) const {
  const size_t index = pos_ + ahead;
  return index < tokens_.size() ? tokens_[index] : tokens_.back();
}

bool Parser::Match(TokenType type) {
  if (!Check(type)) return false;
  Advance();
  return true;
}

const Token& Parser::Advance() {
  const Token& token = Peek();
  if (pos_ + 1 < tokens_.size()) ++pos_;
  return token;
}

Result<Token> Parser::Expect(TokenType type, std::string_view context) {
  if (Check(type)) return Advance();
  return ErrorAt(Peek(), std::string{"expected "} + TokenTypeName(type) + " in " +
                             std::string{context} + " but found " +
                             TokenTypeName(Peek().type));
}

Status Parser::ErrorAt(const Token& token, std::string_view message) const {
  return Status{StatusCode::kSyntaxError,
                std::string{message} + " (line " + std::to_string(token.line) + ", column " +
                    std::to_string(token.column) + ")"};
}

// --- statements ------------------------------------------------------------

Result<Statement*> Parser::ParseStatement() {
  switch (Peek().type) {
    case TokenType::kSelect:   return ParseSelect();
    case TokenType::kInsert:   return ParseInsert();
    case TokenType::kUpdate:   return ParseUpdate();
    case TokenType::kDelete:   return ParseDelete();
    case TokenType::kCreate:   return ParseCreate();
    case TokenType::kDrop:     return ParseDrop();
    case TokenType::kExplain:  return ParseExplain();
    case TokenType::kBegin:
    case TokenType::kCommit:
    case TokenType::kRollback: return ParseTransaction();
    default:
      return ErrorAt(Peek(), std::string{"expected a statement but found "} +
                                 TokenTypeName(Peek().type));
  }
}

Result<Statement*> Parser::ParseSelect() {
  const Token& start = Advance();   // SELECT
  auto* stmt = MakeNode<SelectStmt>(NodeType::kSelectStmt, start);
  stmt->distinct = Match(TokenType::kDistinct);

  std::vector<SelectItem> items;
  do {
    SelectItem item{};
    SLATE_ASSIGN_OR_RETURN(item.expr, ParseExpr(0));
    if (Match(TokenType::kAs)) {
      SLATE_ASSIGN_OR_RETURN(const Token alias, Expect(TokenType::kIdentifier, "column alias"));
      item.alias = alias.value;
    } else if (Check(TokenType::kIdentifier)) {
      item.alias = Advance().value;   // alias without AS
    }
    items.push_back(item);
  } while (Match(TokenType::kComma));
  stmt->select_list = Intern(items);

  if (Match(TokenType::kFrom)) {
    SLATE_ASSIGN_OR_RETURN(stmt->from, ParseFromClause());
  }
  if (Match(TokenType::kWhere)) {
    SLATE_ASSIGN_OR_RETURN(stmt->where, ParseExpr(0));
  }
  if (Match(TokenType::kGroup)) {
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kBy, "GROUP BY").status());
    std::vector<Expr*> group;
    do {
      SLATE_ASSIGN_OR_RETURN(Expr* expr, ParseExpr(0));
      group.push_back(expr);
    } while (Match(TokenType::kComma));
    stmt->group_by = Intern(group);
  }
  if (Match(TokenType::kHaving)) {
    SLATE_ASSIGN_OR_RETURN(stmt->having, ParseExpr(0));
  }
  if (Match(TokenType::kOrder)) {
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kBy, "ORDER BY").status());
    std::vector<OrderByItem> order;
    do {
      OrderByItem item{};
      SLATE_ASSIGN_OR_RETURN(item.expr, ParseExpr(0));
      if (Match(TokenType::kDesc)) {
        item.descending = true;
        item.nulls_first = false;   // SQL default: NULLS LAST for DESC
      } else {
        Match(TokenType::kAsc);
      }
      order.push_back(item);
    } while (Match(TokenType::kComma));
    stmt->order_by = Intern(order);
  }
  if (Match(TokenType::kLimit)) {
    SLATE_ASSIGN_OR_RETURN(stmt->limit, ParseExpr(0));
  }
  if (Match(TokenType::kOffset)) {
    SLATE_ASSIGN_OR_RETURN(stmt->offset, ParseExpr(0));
  }
  return static_cast<Statement*>(stmt);
}

Result<TableRef*> Parser::ParseFromClause() {
  SLATE_ASSIGN_OR_RETURN(TableRef* left, ParseTableRef());

  for (;;) {
    JoinType join_type = JoinType::kInner;
    bool has_join = false;

    if (Match(TokenType::kComma)) {
      join_type = JoinType::kCross;   // implicit cross join
      has_join = true;
    } else if (Check(TokenType::kJoin)) {
      Advance();
      has_join = true;
    } else if (Check(TokenType::kInner) || Check(TokenType::kLeft) ||
               Check(TokenType::kRight) || Check(TokenType::kFull) ||
               Check(TokenType::kCross)) {
      const TokenType kind = Advance().type;
      switch (kind) {
        case TokenType::kLeft:  join_type = JoinType::kLeft; break;
        case TokenType::kRight: join_type = JoinType::kRight; break;
        case TokenType::kFull:  join_type = JoinType::kFull; break;
        case TokenType::kCross: join_type = JoinType::kCross; break;
        default:                join_type = JoinType::kInner; break;
      }
      Match(TokenType::kOuter);   // OUTER is noise: LEFT and LEFT OUTER are identical
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kJoin, "join clause").status());
      has_join = true;
    }
    if (!has_join) break;

    const Token& join_token = Peek();
    SLATE_ASSIGN_OR_RETURN(TableRef* right, ParseTableRef());
    auto* node = MakeNode<JoinRef>(NodeType::kJoinRef, join_token);
    node->join_type = join_type;
    node->left = left;
    node->right = right;
    if (join_type != JoinType::kCross) {
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kOn, "join condition").status());
      SLATE_ASSIGN_OR_RETURN(node->condition, ParseExpr(0));
    } else if (Match(TokenType::kOn)) {
      SLATE_ASSIGN_OR_RETURN(node->condition, ParseExpr(0));
    }
    left = static_cast<TableRef*>(node);
  }
  return left;
}

Result<TableRef*> Parser::ParseTableRef() {
  SLATE_ASSIGN_OR_RETURN(const Token name, Expect(TokenType::kIdentifier, "table name"));
  auto* node = MakeNode<BaseTableRef>(NodeType::kTableRef, name);
  node->table = name.value;

  if (Match(TokenType::kAs)) {
    SLATE_ASSIGN_OR_RETURN(const Token alias, Expect(TokenType::kIdentifier, "table alias"));
    node->alias = alias.value;
  } else if (Check(TokenType::kIdentifier)) {
    node->alias = Advance().value;
  }
  return static_cast<TableRef*>(node);
}

Result<Statement*> Parser::ParseInsert() {
  const Token& start = Advance();   // INSERT
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kInto, "INSERT").status());
  SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "INSERT target"));

  auto* stmt = MakeNode<InsertStmt>(NodeType::kInsertStmt, start);
  stmt->table = table.value;

  if (Match(TokenType::kLParen)) {
    std::vector<std::string_view> columns;
    do {
      SLATE_ASSIGN_OR_RETURN(const Token column, Expect(TokenType::kIdentifier, "column list"));
      columns.push_back(column.value);
    } while (Match(TokenType::kComma));
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "column list").status());
    stmt->columns = Intern(columns);
  }

  if (Check(TokenType::kSelect)) {
    SLATE_ASSIGN_OR_RETURN(Statement* source, ParseSelect());
    stmt->source = static_cast<SelectStmt*>(source);
    return static_cast<Statement*>(stmt);
  }

  SLATE_RETURN_IF_ERROR(Expect(TokenType::kValues, "INSERT").status());
  std::vector<std::span<Expr*>> rows;
  do {
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, "VALUES row").status());
    std::vector<Expr*> row;
    do {
      SLATE_ASSIGN_OR_RETURN(Expr* value, ParseExpr(0));
      row.push_back(value);
    } while (Match(TokenType::kComma));
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "VALUES row").status());
    rows.push_back(Intern(row));
  } while (Match(TokenType::kComma));
  stmt->rows = Intern(rows);
  return static_cast<Statement*>(stmt);
}

Result<Statement*> Parser::ParseUpdate() {
  const Token& start = Advance();   // UPDATE
  SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "UPDATE target"));
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kSet, "UPDATE").status());

  auto* stmt = MakeNode<UpdateStmt>(NodeType::kUpdateStmt, start);
  stmt->table = table.value;

  std::vector<UpdateStmt::Assignment> assignments;
  do {
    UpdateStmt::Assignment assignment{};
    SLATE_ASSIGN_OR_RETURN(const Token column, Expect(TokenType::kIdentifier, "SET clause"));
    assignment.column = column.value;
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kEq, "SET clause").status());
    SLATE_ASSIGN_OR_RETURN(assignment.value, ParseExpr(0));
    assignments.push_back(assignment);
  } while (Match(TokenType::kComma));
  stmt->assignments = Intern(assignments);

  if (Match(TokenType::kWhere)) {
    SLATE_ASSIGN_OR_RETURN(stmt->where, ParseExpr(0));
  }
  return static_cast<Statement*>(stmt);
}

Result<Statement*> Parser::ParseDelete() {
  const Token& start = Advance();   // DELETE
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kFrom, "DELETE").status());
  SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "DELETE target"));

  auto* stmt = MakeNode<DeleteStmt>(NodeType::kDeleteStmt, start);
  stmt->table = table.value;
  if (Match(TokenType::kWhere)) {
    SLATE_ASSIGN_OR_RETURN(stmt->where, ParseExpr(0));
  }
  return static_cast<Statement*>(stmt);
}

Result<TypeId> Parser::ParseTypeName(uint32_t* length) {
  *length = 0;
  const Token& token = Advance();
  TypeId type = TypeId::kInvalid;
  switch (token.type) {
    case TokenType::kInt:
    case TokenType::kInteger:   type = TypeId::kInteger; break;
    case TokenType::kBigint:    type = TypeId::kBigInt; break;
    case TokenType::kFloat:     type = TypeId::kFloat; break;
    case TokenType::kDouble:    type = TypeId::kDouble; break;
    case TokenType::kBoolean:   type = TypeId::kBoolean; break;
    case TokenType::kText:      type = TypeId::kText; break;
    case TokenType::kBlob:      type = TypeId::kBlob; break;
    case TokenType::kDate:      type = TypeId::kDate; break;
    case TokenType::kTimestamp: type = TypeId::kTimestamp; break;
    case TokenType::kVarchar:   type = TypeId::kVarchar; break;
    default:
      return ErrorAt(token, std::string{"expected a type name but found "} +
                                TokenTypeName(token.type));
  }
  if (Match(TokenType::kLParen)) {
    SLATE_ASSIGN_OR_RETURN(const Token size, Expect(TokenType::kNumericLiteral, "type length"));
    *length = static_cast<uint32_t>(std::stoul(std::string{size.text}));
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "type length").status());
  }
  return type;
}

Result<Statement*> Parser::ParseCreate() {
  const Token& start = Advance();   // CREATE
  const bool unique = Match(TokenType::kUnique);

  if (Match(TokenType::kIndex)) {
    SLATE_ASSIGN_OR_RETURN(const Token index, Expect(TokenType::kIdentifier, "index name"));
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kOn, "CREATE INDEX").status());
    SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "CREATE INDEX"));
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, "CREATE INDEX").status());

    auto* stmt = MakeNode<CreateIndexStmt>(NodeType::kCreateIndexStmt, start);
    stmt->index = index.value;
    stmt->table = table.value;
    stmt->unique = unique;
    std::vector<std::string_view> columns;
    do {
      SLATE_ASSIGN_OR_RETURN(const Token column, Expect(TokenType::kIdentifier, "index columns"));
      columns.push_back(column.value);
    } while (Match(TokenType::kComma));
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "CREATE INDEX").status());
    stmt->columns = Intern(columns);
    return static_cast<Statement*>(stmt);
  }

  if (unique) return ErrorAt(start, "UNIQUE is only valid for CREATE INDEX");
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kTable, "CREATE").status());
  SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "CREATE TABLE"));
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, "CREATE TABLE").status());

  auto* stmt = MakeNode<CreateTableStmt>(NodeType::kCreateTableStmt, start);
  stmt->table = table.value;

  std::vector<ColumnDef> columns;
  std::vector<std::string_view> primary_key;
  do {
    // Table-level PRIMARY KEY (a, b), as opposed to a column definition.
    if (Check(TokenType::kPrimary)) {
      Advance();
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kKey, "PRIMARY KEY").status());
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, "PRIMARY KEY").status());
      do {
        SLATE_ASSIGN_OR_RETURN(const Token column, Expect(TokenType::kIdentifier, "PRIMARY KEY"));
        primary_key.push_back(column.value);
      } while (Match(TokenType::kComma));
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "PRIMARY KEY").status());
      continue;
    }

    ColumnDef column{};
    SLATE_ASSIGN_OR_RETURN(const Token name, Expect(TokenType::kIdentifier, "column definition"));
    column.name = name.value;
    SLATE_ASSIGN_OR_RETURN(column.type, ParseTypeName(&column.length));

    for (;;) {
      if (Match(TokenType::kNot)) {
        SLATE_RETURN_IF_ERROR(Expect(TokenType::kNull, "NOT NULL").status());
        column.nullable = false;
      } else if (Match(TokenType::kNull)) {
        column.nullable = true;
      } else if (Match(TokenType::kPrimary)) {
        SLATE_RETURN_IF_ERROR(Expect(TokenType::kKey, "PRIMARY KEY").status());
        column.primary_key = true;
        column.nullable = false;   // PRIMARY KEY implies NOT NULL
      } else if (Match(TokenType::kUnique)) {
        column.unique = true;
      } else if (Match(TokenType::kDefault)) {
        SLATE_ASSIGN_OR_RETURN(column.default_value, ParseExpr(0));
      } else {
        break;
      }
    }
    columns.push_back(column);
  } while (Match(TokenType::kComma));

  SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "CREATE TABLE").status());
  if (columns.empty()) return ErrorAt(start, "a table needs at least one column");
  stmt->columns = Intern(columns);
  stmt->primary_key = Intern(primary_key);
  return static_cast<Statement*>(stmt);
}

Result<Statement*> Parser::ParseDrop() {
  const Token& start = Advance();   // DROP
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kTable, "DROP").status());
  SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "DROP TABLE"));
  auto* stmt = MakeNode<DropTableStmt>(NodeType::kDropTableStmt, start);
  stmt->table = table.value;
  return static_cast<Statement*>(stmt);
}

Result<Statement*> Parser::ParseTransaction() {
  const Token& start = Advance();
  auto* stmt = MakeNode<TransactionStmt>(NodeType::kTransactionStmt, start);
  switch (start.type) {
    case TokenType::kBegin:    stmt->action = TransactionAction::kBegin; break;
    case TokenType::kCommit:   stmt->action = TransactionAction::kCommit; break;
    default:                   stmt->action = TransactionAction::kRollback; break;
  }
  Match(TokenType::kTransaction);   // optional noise word
  return static_cast<Statement*>(stmt);
}

Result<Statement*> Parser::ParseExplain() {
  const Token& start = Advance();   // EXPLAIN
  auto* stmt = MakeNode<ExplainStmt>(NodeType::kExplainStmt, start);
  if (Check(TokenType::kIdentifier) && Peek().value == "ANALYZE") {
    Advance();
    stmt->analyze = true;
  }
  SLATE_ASSIGN_OR_RETURN(stmt->statement, ParseStatement());
  return static_cast<Statement*>(stmt);
}

}  // namespace slate
