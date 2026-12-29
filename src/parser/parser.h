// Recursive descent for statements, Pratt for expressions.
//
// WHY HAND-WRITTEN. Error messages and recovery stay under our control, which
// generated parsers are famously bad at; SQL is not LALR-friendly in its ugly
// corners; there is no build-step dependency and no generated code in the repo;
// and it is the thing you can explain on a whiteboard.
//
// WHY PRATT FOR EXPRESSIONS. SQL's operator zoo -- IS NULL (postfix), BETWEEN a
// AND b (ternary, where the inner AND must NOT parse as boolean AND), IN (list),
// LIKE, unary minus versus binary minus -- collapses into one function and a
// binding-power table. Recursive descent would need a cascade of
// ParseOr -> ParseAnd -> ParseComparison -> ParseAdditive -> ... and every new
// precedence level would mean a new function.
#pragma once

#include <slate/status.h>

#include "../common/arena.h"
#include "ast/ast.h"
#include "../common/stack_guard.h"
#include "lexer.h"

#include <memory>
#include <string>
#include <vector>

namespace slate {

// Owns everything the parse produced. Nodes point into `arena`, and string
// views point into `sql`, so both must outlive any use of `statement`.
struct ParseResult {
  Arena arena;

  // The owned SQL, held INDIRECTLY.
  //
  // Every string_view in the tree points into this buffer, and ParseResult is
  // returned by value -- so a plain std::string member would be moved, and a
  // short string moved under SSO RELOCATES its buffer. Every view then dangles.
  //
  // The symptom was memorable: identifiers came back as random bytes, because
  // short names like "t" and "a" are exactly what SSO covers while long ones
  // survived. A unique_ptr moves the pointer, not the characters.
  std::unique_ptr<std::string> sql;

  Statement* statement = nullptr;
  uint32_t parameter_count = 0;
};

class Parser {
 public:
  // Parses exactly one statement, with an optional trailing semicolon. Anything
  // after it is an error rather than being silently ignored -- quietly dropping
  // half a statement is how SQL injection stops looking like an error.
  static Result<ParseResult> Parse(std::string_view sql);

 private:
  explicit Parser(ParseResult* result) : result_(result) {}

  Status Run(std::string_view sql);

  // --- statements ---------------------------------------------------------
  Result<Statement*> ParseStatement();
  // A whole query: WITH, set operations, ORDER BY and LIMIT included.
  Result<Statement*> ParseSelect();
  Result<SelectStmt*> ParseSetOperation(int min_precedence);
  // One SELECT, up to and including HAVING.
  Result<SelectStmt*> ParseSelectCore();
  [[nodiscard]] bool AtSelect(size_t ahead = 0) const {
    return Peek(ahead).type == TokenType::kSelect || Peek(ahead).type == TokenType::kWith;
  }
  Result<Statement*> ParseInsert();
  Result<Statement*> ParseUpdate();
  Result<Statement*> ParseDelete();
  Result<Statement*> ParseCreate();
  Result<Statement*> ParseDrop();
  Result<Statement*> ParseAlter(const Token& start);   // the word ALTER is consumed
  // Appends any CHECK and REFERENCES that come with the column.
  Result<ColumnDef> ParseColumnDef(std::vector<ConstraintDef>* constraints);
  // From CHECK or FOREIGN on.
  Result<ConstraintDef> ParseTableConstraint(std::string_view name);
  Result<std::string_view> ParseCheck();
  Status ParseReferences(ConstraintDef* constraint);
  // CONSTRAINT name, or nothing.
  Result<std::string_view> ParseConstraintName();
  Result<Statement*> ParseCreateView(const Token& start);
  // The SQL from one token to the last one consumed.
  [[nodiscard]] std::string_view TextSince(const Token& first) const;
  Result<Statement*> ParseTransaction();
  Result<Statement*> ParseExplain();

  Result<TableRef*> ParseFromClause();
  Result<TableRef*> ParseTableRef();
  Result<TypeId> ParseTypeName(uint32_t* length);
  Result<uint32_t> ParseSize(const char* context);
  // Consumes IF [NOT] EXISTS when it comes next. IF is not reserved, so a table
  // may still be called that.
  bool MatchIfExists(bool negated);
  // Consumes an identifier that is a word only here, such as ALL.
  bool MatchWord(std::string_view lower);
  // (a, b, c)
  Result<std::span<std::string_view>> ParseColumnNames(const char* context);

  // --- expressions (Pratt) ------------------------------------------------
  //
  // `min_bp` is the minimum binding power this call will consume. An operator
  // binding less tightly terminates the loop and is left for the caller.
  Result<Expr*> ParseExpr(int min_bp = 0);
  // From BY on.
  Result<std::span<OrderByItem>> ParseOrderBy();
  // From the parenthesis after OVER on.
  Result<WindowSpec*> ParseWindow();
  Status ParseFrameBound(WindowFrame::Bound* bound, Expr** offset);
  Result<Expr*> ParsePrefix();
  Result<Expr*> ParseInfix(Expr* left, const Token& op, int right_bp);

  // --- token plumbing -----------------------------------------------------
  [[nodiscard]] const Token& Peek(size_t ahead = 0) const;
  [[nodiscard]] bool Check(TokenType type) const { return Peek().type == type; }
  bool Match(TokenType type);                    // consume if it matches
  const Token& Advance();
  Result<Token> Expect(TokenType type, std::string_view context);

  // Errors carry the position and, where it helps, what was expected. A parser
  // that only says "syntax error" is the first thing anyone notices.
  [[nodiscard]] Status ErrorAt(const Token& token, std::string_view message) const;

  template <typename T>
  T* MakeNode(NodeType type, const Token& token) {
    T* node = result_->arena.Make<T>();
    node->type = type;
    node->loc = SourceLocation{token.line, token.column};
    return node;
  }

  // Copies a temporary vector into the arena, so AST nodes hold spans rather
  // than containers and stay trivially destructible.
  template <typename T>
  std::span<T> Intern(const std::vector<T>& items) {
    if (items.empty()) return {};
    std::span<T> out = result_->arena.MakeArray<T>(items.size());
    for (size_t i = 0; i < items.size(); ++i) out[i] = items[i];
    return out;
  }

  // Parsing recurses, and so does everything that walks the result. Without a
  // limit, a few thousand opening parentheses overflow the stack.
  static constexpr int kMaxNesting = 1000;
  static constexpr int kMaxChain = 2000;
  class Nesting {
   public:
    explicit Nesting(Parser* parser) : parser_(parser) { ++parser_->nesting_; }
    ~Nesting() { --parser_->nesting_; }
    Nesting(const Nesting&) = delete;
    Nesting& operator=(const Nesting&) = delete;
    [[nodiscard]] bool too_deep() const { return parser_->nesting_ > kMaxNesting || StackIsLow(); }

   private:
    Parser* parser_;
  };
  int nesting_ = 0;

  ParseResult* result_;
  std::vector<Token> tokens_;
  size_t pos_ = 0;
};

// Renders an AST as an S-expression. Debugging infrastructure, and the
// mechanism for golden tests: `parse(print(parse(sql))) == parse(sql)`.
std::string ToSExpression(const Statement* statement);
std::string ToSExpression(const Expr* expr);

}  // namespace slate
