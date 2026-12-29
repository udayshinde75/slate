#include "parser.h"

#include "../common/decimal.h"
#include "../common/macros.h"

#include <cctype>
#include <charconv>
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
    case TokenType::kWith:
    case TokenType::kLParen:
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
    default: {
      const Token& start = Peek();
      if (MatchWord("alter")) return ParseAlter(start);
      return ErrorAt(Peek(), std::string{"expected a statement but found "} +
                                 TokenTypeName(Peek().type));
    }
  }
}

const char* SetOpName(SetOp op) noexcept {
  switch (op) {
    case SetOp::kUnion:     return "UNION";
    case SetOp::kIntersect: return "INTERSECT";
    case SetOp::kExcept:    return "EXCEPT";
    case SetOp::kNone:      break;
  }
  return "?";
}

bool Parser::MatchWord(std::string_view lower) {
  const std::string_view word = Peek().value;
  if (!Check(TokenType::kIdentifier) || word.size() != lower.size()) return false;
  for (size_t i = 0; i < word.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(word[i])) != lower[i]) return false;
  }
  Advance();
  return true;
}

Result<SelectStmt*> Parser::ParseSetOperation(int min_precedence) {
  SelectStmt* left = nullptr;
  if (Check(TokenType::kLParen)) {   // with an ORDER BY or LIMIT of its own
    Advance();
    SLATE_ASSIGN_OR_RETURN(Statement* inner, ParseSelect());
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "parenthesised query").status());
    left = static_cast<SelectStmt*>(inner);
  } else {
    SLATE_ASSIGN_OR_RETURN(left, ParseSelectCore());
  }
  for (;;) {
    const Token& token = Peek();
    SetOp op = SetOp::kNone;
    if (token.type == TokenType::kUnion) op = SetOp::kUnion;
    if (token.type == TokenType::kIntersect) op = SetOp::kIntersect;
    if (token.type == TokenType::kExcept) op = SetOp::kExcept;
    // INTERSECT binds tighter than the other two, which are read left to right.
    const int precedence = op == SetOp::kIntersect ? 2 : 1;
    if (op == SetOp::kNone || precedence < min_precedence) return left;
    Advance();
    auto* node = MakeNode<SelectStmt>(NodeType::kSelectStmt, token);
    node->set_op = op;
    node->set_all = MatchWord("all");
    if (node->set_all && op != SetOp::kUnion) {
      return ErrorAt(token, std::string{SetOpName(op)} + " ALL is not supported");
    }
    if (!node->set_all) Match(TokenType::kDistinct);   // what it means anyway
    node->left = left;
    SLATE_ASSIGN_OR_RETURN(node->right, ParseSetOperation(precedence + 1));
    left = node;
  }
}

Result<Statement*> Parser::ParseSelect() {
  const Nesting nesting(this);
  if (nesting.too_deep()) return ErrorAt(Peek(), "the statement is nested too deeply");
  const Token& start = Peek();
  std::vector<CommonTable> with;
  if (Match(TokenType::kWith)) {
    if (Check(TokenType::kIdentifier) && Peek(1).type == TokenType::kIdentifier &&
        MatchWord("recursive")) {
      return ErrorAt(start, "WITH RECURSIVE is not supported");
    }
    do {
      CommonTable table{};
      SLATE_ASSIGN_OR_RETURN(const Token name, Expect(TokenType::kIdentifier, "WITH"));
      table.name = name.value;
      if (Check(TokenType::kLParen)) {
        SLATE_ASSIGN_OR_RETURN(table.columns, ParseColumnNames("WITH column list"));
      }
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kAs, "WITH").status());
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, "WITH").status());
      SLATE_ASSIGN_OR_RETURN(Statement* query, ParseSelect());
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "WITH").status());
      table.query = static_cast<SelectStmt*>(query);
      with.push_back(table);
    } while (Match(TokenType::kComma));
  }

  const bool parenthesised = Check(TokenType::kLParen);
  SLATE_ASSIGN_OR_RETURN(SelectStmt * stmt, ParseSetOperation(1));
  const bool more = Check(TokenType::kOrder) || Check(TokenType::kLimit) ||
                    Check(TokenType::kOffset);
  if ((stmt->set_op != SetOp::kNone && more) ||
      (parenthesised && (more || !with.empty()))) {
    auto* from = MakeNode<SubqueryRef>(NodeType::kSubqueryRef, start);
    from->query = stmt;
    std::vector<SelectItem> items{
        SelectItem{MakeNode<StarExpr>(NodeType::kStar, start), std::string_view{}}};
    stmt = MakeNode<SelectStmt>(NodeType::kSelectStmt, start);
    stmt->select_list = Intern(items);
    stmt->from = from;
  }
  if (!with.empty()) stmt->with = Intern(with);
  if (Match(TokenType::kOrder)) {
    SLATE_ASSIGN_OR_RETURN(stmt->order_by, ParseOrderBy());
  }
  if (Match(TokenType::kLimit)) {
    SLATE_ASSIGN_OR_RETURN(stmt->limit, ParseExpr(0));
  }
  if (Match(TokenType::kOffset)) {
    SLATE_ASSIGN_OR_RETURN(stmt->offset, ParseExpr(0));
  }
  return static_cast<Statement*>(stmt);
}

Result<SelectStmt*> Parser::ParseSelectCore() {
  SLATE_ASSIGN_OR_RETURN(const Token start, Expect(TokenType::kSelect, "query"));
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
  return stmt;
}

Result<TableRef*> Parser::ParseFromClause() {
  const Nesting nesting(this);
  if (nesting.too_deep()) return ErrorAt(Peek(), "the statement is nested too deeply");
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
  if (Check(TokenType::kLParen)) {
    const Token& open = Advance();
    if (!AtSelect() && !Check(TokenType::kLParen)) {   // FROM a JOIN (b JOIN c ON ...) ON ...
      SLATE_ASSIGN_OR_RETURN(TableRef* inner, ParseFromClause());
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "parenthesised join").status());
      return inner;
    }
    auto* node = MakeNode<SubqueryRef>(NodeType::kSubqueryRef, open);
    SLATE_ASSIGN_OR_RETURN(Statement* query, ParseSelect());
    node->query = static_cast<SelectStmt*>(query);
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "subquery in FROM").status());
    if (Match(TokenType::kAs) || Check(TokenType::kIdentifier)) {
      SLATE_ASSIGN_OR_RETURN(const Token alias, Expect(TokenType::kIdentifier, "table alias"));
      node->alias = alias.value;
      if (Check(TokenType::kLParen)) {
        SLATE_ASSIGN_OR_RETURN(node->columns, ParseColumnNames("column aliases"));
      }
    }
    return static_cast<TableRef*>(node);
  }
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

  if (AtSelect()) {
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

Result<uint32_t> Parser::ParseSize(const char* context) {
  SLATE_ASSIGN_OR_RETURN(const Token size, Expect(TokenType::kNumericLiteral, context));
  int32_t value = 0;
  const char* const end = size.text.data() + size.text.size();
  const auto [stopped, error] = std::from_chars(size.text.data(), end, value);
  if (error != std::errc{} || stopped != end) {
    return ErrorAt(size, std::string{context} + " must be a whole number up to 2147483647");
  }
  return static_cast<uint32_t>(value);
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
    case TokenType::kIdentifier: {
      // SMALLINT and REAL get a type at least as wide.
      std::string name{token.value};
      for (char& c : name) c = (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c;
      if (name == "smallint") type = TypeId::kInteger;
      if (name == "real") type = TypeId::kFloat;
      if (name == "decimal" || name == "numeric" || name == "dec") type = TypeId::kDecimal;
      if (name == "bool") type = TypeId::kBoolean;
      if (name == "char" || name == "character") type = TypeId::kVarchar;
      if (type != TypeId::kInvalid) break;
      return ErrorAt(token, "no such type: " + std::string{token.value});
    }
    default:
      return ErrorAt(token, std::string{"expected a type name but found "} +
                                TokenTypeName(token.type));
  }
  if (Match(TokenType::kLParen)) {
    SLATE_ASSIGN_OR_RETURN(*length, ParseSize("type length"));
    if (type == TypeId::kDecimal) {
      uint32_t scale = 0;
      if (Match(TokenType::kComma)) {
        SLATE_ASSIGN_OR_RETURN(scale, ParseSize("DECIMAL scale"));
      }
      if (*length < 1 || *length > kMaxDecimalDigits || scale > *length) {
        return ErrorAt(token, "DECIMAL(p, s) needs p from 1 to 38 and s from 0 to p");
      }
      *length = DecimalLength(*length, scale);
    }
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "type length").status());
  }
  return type;
}

bool Parser::MatchIfExists(bool negated) {
  const Token& word = Peek();
  const bool is_if = word.type == TokenType::kIdentifier && word.value.size() == 2 &&
                     (word.value[0] | 0x20) == 'i' && (word.value[1] | 0x20) == 'f';
  if (!is_if) return false;
  if (negated && Peek(1).type != TokenType::kNot) return false;
  if (Peek(negated ? 2 : 1).type != TokenType::kExists) return false;
  for (int i = 0; i < (negated ? 3 : 2); ++i) Advance();
  return true;
}

Result<std::span<std::string_view>> Parser::ParseColumnNames(const char* context) {
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, context).status());
  std::vector<std::string_view> names;
  do {
    SLATE_ASSIGN_OR_RETURN(const Token column, Expect(TokenType::kIdentifier, context));
    names.push_back(column.value);
  } while (Match(TokenType::kComma));
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, context).status());
  return Intern(names);
}

std::string_view Parser::TextSince(const Token& first) const {
  const Token& last = tokens_[pos_ - 1];
  return {first.text.data(),
          static_cast<size_t>(last.text.data() + last.text.size() - first.text.data())};
}

Result<std::string_view> Parser::ParseConstraintName() {
  if (!Match(TokenType::kConstraint)) return std::string_view{};
  SLATE_ASSIGN_OR_RETURN(const Token name, Expect(TokenType::kIdentifier, "CONSTRAINT"));
  return name.value;
}

Result<std::string_view> Parser::ParseCheck() {
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kCheck, "CHECK").status());
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, "CHECK").status());
  const Token first = Peek();
  SLATE_RETURN_IF_ERROR(ParseExpr(0).status());
  const std::string_view text = TextSince(first);
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "CHECK").status());
  return text;
}

Status Parser::ParseReferences(ConstraintDef* constraint) {
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kReferences, "FOREIGN KEY").status());
  SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "REFERENCES"));
  constraint->ref_table = table.value;
  if (Check(TokenType::kLParen)) {
    SLATE_ASSIGN_OR_RETURN(constraint->ref_columns, ParseColumnNames("REFERENCES"));
  }
  while (Match(TokenType::kOn)) {
    const bool deleting = Match(TokenType::kDelete);
    if (!deleting) SLATE_RETURN_IF_ERROR(Expect(TokenType::kUpdate, "ON").status());
    ForeignKeyAction action = ForeignKeyAction::kNoAction;
    if (Match(TokenType::kSet)) {
      const bool to_default = Match(TokenType::kDefault);
      if (!to_default) SLATE_RETURN_IF_ERROR(Expect(TokenType::kNull, "SET").status());
      action = to_default ? ForeignKeyAction::kSetDefault : ForeignKeyAction::kSetNull;
    } else if (MatchWord("cascade")) {
      action = ForeignKeyAction::kCascade;
    } else if (MatchWord("restrict")) {
      action = ForeignKeyAction::kRestrict;
    } else if (!MatchWord("no") || !MatchWord("action")) {
      return ErrorAt(Peek(), "expected CASCADE, RESTRICT, SET NULL, SET DEFAULT or NO ACTION");
    }
    (deleting ? constraint->on_delete : constraint->on_update) = action;
  }
  return Status::Ok();
}

Result<ConstraintDef> Parser::ParseTableConstraint(std::string_view name) {
  ConstraintDef constraint{};
  constraint.name = name;
  if (Check(TokenType::kCheck)) {
    SLATE_ASSIGN_OR_RETURN(constraint.check, ParseCheck());
    return constraint;
  }
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kForeign, "a constraint").status());
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kKey, "FOREIGN KEY").status());
  SLATE_ASSIGN_OR_RETURN(constraint.columns, ParseColumnNames("FOREIGN KEY"));
  SLATE_RETURN_IF_ERROR(ParseReferences(&constraint));
  return constraint;
}

Result<ColumnDef> Parser::ParseColumnDef(std::vector<ConstraintDef>* constraints) {
  ColumnDef column{};
  SLATE_ASSIGN_OR_RETURN(const Token name, Expect(TokenType::kIdentifier, "column definition"));
  column.name = name.value;
  const Token type = Peek();
  SLATE_ASSIGN_OR_RETURN(column.type, ParseTypeName(&column.length));
  // The standard makes a bare DECIMAL a whole number, which would quietly drop
  // the cents.
  if (column.type == TypeId::kDecimal && column.length == 0) {
    return ErrorAt(type, "say how many digits the column holds and how many come after the "
                         "point, such as DECIMAL(12, 2)");
  }

  for (;;) {
    const Token start = Peek();
    SLATE_ASSIGN_OR_RETURN(const std::string_view constraint_name, ParseConstraintName());
    if (Match(TokenType::kNot)) {
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kNull, "NOT NULL").status());
      column.nullable = false;
    } else if (Match(TokenType::kNull)) {
      column.nullable = true;
    } else if (Match(TokenType::kPrimary)) {
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kKey, "PRIMARY KEY").status());
      column.primary_key = true;
      column.nullable = false;   // PRIMARY KEY implies NOT NULL
      if (!constraint_name.empty()) column.key_name = constraint_name;
    } else if (Match(TokenType::kUnique)) {
      column.unique = true;
      if (!constraint_name.empty()) column.key_name = constraint_name;
    } else if (Check(TokenType::kCheck) || Check(TokenType::kReferences)) {
      ConstraintDef constraint{};
      constraint.name = constraint_name;
      constraint.columns = Intern(std::vector<std::string_view>{column.name});
      if (Check(TokenType::kCheck)) {
        SLATE_ASSIGN_OR_RETURN(constraint.check, ParseCheck());
      } else {
        SLATE_RETURN_IF_ERROR(ParseReferences(&constraint));
      }
      constraints->push_back(constraint);
    } else if (!constraint_name.empty()) {
      return ErrorAt(start, "expected a constraint after CONSTRAINT and its name");
    } else if (Match(TokenType::kDefault)) {
      SLATE_ASSIGN_OR_RETURN(column.default_value, ParseExpr(0));
    } else {
      break;
    }
  }
  return column;
}

Result<Statement*> Parser::ParseCreate() {
  const Token& start = Advance();   // CREATE
  const bool unique = Match(TokenType::kUnique);

  if (Match(TokenType::kIndex)) {
    const bool if_not_exists = MatchIfExists(/*negated=*/true);
    SLATE_ASSIGN_OR_RETURN(const Token index, Expect(TokenType::kIdentifier, "index name"));
    SLATE_RETURN_IF_ERROR(Expect(TokenType::kOn, "CREATE INDEX").status());
    SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "CREATE INDEX"));

    auto* stmt = MakeNode<CreateIndexStmt>(NodeType::kCreateIndexStmt, start);
    stmt->index = index.value;
    stmt->table = table.value;
    stmt->unique = unique;
    stmt->if_not_exists = if_not_exists;
    SLATE_ASSIGN_OR_RETURN(stmt->columns, ParseColumnNames("CREATE INDEX"));
    return static_cast<Statement*>(stmt);
  }

  if (unique) return ErrorAt(start, "UNIQUE is only valid for CREATE INDEX");
  if (MatchWord("view")) return ParseCreateView(start);
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kTable, "CREATE").status());
  const bool if_not_exists = MatchIfExists(/*negated=*/true);
  SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "CREATE TABLE"));
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, "CREATE TABLE").status());

  auto* stmt = MakeNode<CreateTableStmt>(NodeType::kCreateTableStmt, start);
  stmt->table = table.value;
  stmt->if_not_exists = if_not_exists;

  std::vector<ColumnDef> columns;
  std::vector<CreateTableStmt::UniqueKey> unique_keys;
  std::vector<ConstraintDef> constraints;
  do {
    SLATE_ASSIGN_OR_RETURN(const std::string_view name, ParseConstraintName());
    // Table-level PRIMARY KEY (a, b), as opposed to a column definition.
    if (Check(TokenType::kPrimary)) {
      Advance();
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kKey, "PRIMARY KEY").status());
      if (!stmt->primary_key.empty()) return ErrorAt(start, "a table has only one PRIMARY KEY");
      SLATE_ASSIGN_OR_RETURN(stmt->primary_key, ParseColumnNames("PRIMARY KEY"));
      stmt->primary_key_name = name;
      continue;
    }
    if (Match(TokenType::kUnique)) {
      SLATE_ASSIGN_OR_RETURN(auto key, ParseColumnNames("UNIQUE"));
      unique_keys.push_back(CreateTableStmt::UniqueKey{name, key});
      continue;
    }
    if (!name.empty() || Check(TokenType::kCheck) || Check(TokenType::kForeign)) {
      SLATE_ASSIGN_OR_RETURN(const ConstraintDef constraint, ParseTableConstraint(name));
      constraints.push_back(constraint);
      continue;
    }

    SLATE_ASSIGN_OR_RETURN(const ColumnDef column, ParseColumnDef(&constraints));
    columns.push_back(column);
  } while (Match(TokenType::kComma));

  SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "CREATE TABLE").status());
  if (columns.empty()) return ErrorAt(start, "a table needs at least one column");
  stmt->columns = Intern(columns);
  stmt->unique_keys = Intern(unique_keys);
  stmt->constraints = Intern(constraints);
  return static_cast<Statement*>(stmt);
}

Result<Statement*> Parser::ParseCreateView(const Token& start) {
  const Token first = start;
  auto* stmt = MakeNode<CreateViewStmt>(NodeType::kCreateViewStmt, first);
  stmt->if_not_exists = MatchIfExists(/*negated=*/true);
  SLATE_ASSIGN_OR_RETURN(const Token view, Expect(TokenType::kIdentifier, "CREATE VIEW"));
  stmt->view = view.value;
  if (Check(TokenType::kLParen)) {
    SLATE_ASSIGN_OR_RETURN(stmt->columns, ParseColumnNames("CREATE VIEW"));
  }
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kAs, "CREATE VIEW").status());
  if (!AtSelect() && !Check(TokenType::kLParen)) {
    return ErrorAt(Peek(), "expected a query after CREATE VIEW ... AS");
  }
  SLATE_ASSIGN_OR_RETURN(Statement* query, ParseSelect());
  stmt->query = static_cast<SelectStmt*>(query);
  stmt->text = TextSince(first);
  return static_cast<Statement*>(stmt);
}

// The words here are not reserved, so that columns may still be called "add" or
// "to". COLUMN is optional: it is one only if a name follows.
Result<Statement*> Parser::ParseAlter(const Token& start) {
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kTable, "ALTER").status());
  SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "ALTER TABLE"));
  auto* stmt = MakeNode<AlterTableStmt>(NodeType::kAlterTableStmt, start);
  stmt->table = table.value;
  const auto skip_column = [&] {
    if (Peek(1).type == TokenType::kIdentifier) MatchWord("column");
  };

  if (MatchWord("add")) {
    std::vector<ConstraintDef> constraints;
    SLATE_ASSIGN_OR_RETURN(const std::string_view name, ParseConstraintName());
    if (Check(TokenType::kUnique) || Check(TokenType::kPrimary)) {
      return ErrorAt(Peek(), "keys cannot be added to an existing table; use CREATE UNIQUE INDEX");
    }
    if (!name.empty() || Check(TokenType::kCheck) || Check(TokenType::kForeign)) {
      stmt->action = AlterAction::kAddConstraint;
      SLATE_ASSIGN_OR_RETURN(const ConstraintDef constraint, ParseTableConstraint(name));
      constraints.push_back(constraint);
    } else {
      skip_column();
      stmt->action = AlterAction::kAddColumn;
      SLATE_ASSIGN_OR_RETURN(stmt->column, ParseColumnDef(&constraints));
    }
    stmt->constraints = Intern(constraints);
    return static_cast<Statement*>(stmt);
  }
  if (Match(TokenType::kDrop)) {
    if (Match(TokenType::kConstraint)) {
      stmt->action = AlterAction::kDropConstraint;
      SLATE_ASSIGN_OR_RETURN(const Token name, Expect(TokenType::kIdentifier, "DROP CONSTRAINT"));
      stmt->old_name = name.value;
      return static_cast<Statement*>(stmt);
    }
    skip_column();
    stmt->action = AlterAction::kDropColumn;
    SLATE_ASSIGN_OR_RETURN(const Token name, Expect(TokenType::kIdentifier, "DROP COLUMN"));
    stmt->old_name = name.value;
    return static_cast<Statement*>(stmt);
  }
  if (MatchWord("rename")) {
    if (Peek(2).type != TokenType::kIdentifier && MatchWord("to")) {
      stmt->action = AlterAction::kRenameTable;
    } else {
      skip_column();
      stmt->action = AlterAction::kRenameColumn;
      SLATE_ASSIGN_OR_RETURN(const Token old_name, Expect(TokenType::kIdentifier, "RENAME"));
      stmt->old_name = old_name.value;
      if (!MatchWord("to")) return ErrorAt(Peek(), "expected TO and the new name");
    }
    SLATE_ASSIGN_OR_RETURN(const Token new_name, Expect(TokenType::kIdentifier, "RENAME"));
    stmt->new_name = new_name.value;
    return static_cast<Statement*>(stmt);
  }
  return ErrorAt(Peek(), "expected ADD, DROP or RENAME after ALTER TABLE");
}

Result<Statement*> Parser::ParseDrop() {
  const Token& start = Advance();   // DROP
  if (Match(TokenType::kIndex)) {
    const bool if_exists = MatchIfExists(/*negated=*/false);
    SLATE_ASSIGN_OR_RETURN(const Token index, Expect(TokenType::kIdentifier, "DROP INDEX"));
    auto* stmt = MakeNode<DropIndexStmt>(NodeType::kDropIndexStmt, start);
    stmt->index = index.value;
    stmt->if_exists = if_exists;
    return static_cast<Statement*>(stmt);
  }
  if (MatchWord("view")) {
    auto* stmt = MakeNode<DropViewStmt>(NodeType::kDropViewStmt, start);
    stmt->if_exists = MatchIfExists(/*negated=*/false);
    SLATE_ASSIGN_OR_RETURN(const Token view, Expect(TokenType::kIdentifier, "DROP VIEW"));
    stmt->view = view.value;
    return static_cast<Statement*>(stmt);
  }
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kTable, "DROP").status());
  const bool if_exists = MatchIfExists(/*negated=*/false);
  SLATE_ASSIGN_OR_RETURN(const Token table, Expect(TokenType::kIdentifier, "DROP TABLE"));
  auto* stmt = MakeNode<DropTableStmt>(NodeType::kDropTableStmt, start);
  stmt->table = table.value;
  stmt->if_exists = if_exists;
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
