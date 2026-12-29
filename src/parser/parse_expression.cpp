#include "../common/decimal.h"
#include "../common/macros.h"
#include "parser.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

namespace slate {
namespace {

// Binding powers. Higher binds tighter. The gaps leave room to insert a level
// without renumbering.
constexpr int kBpOr = 10;
constexpr int kBpAnd = 20;
constexpr int kBpNot = 30;
constexpr int kBpCompare = 40;   // = <> < <= > >= IS IN BETWEEN LIKE
constexpr int kBpConcat = 45;
constexpr int kBpAdd = 50;
constexpr int kBpMul = 60;
constexpr int kBpUnary = 70;

struct InfixPower {
  int left_bp;
  int right_bp;
};

// left_bp is what the loop compares against min_bp; right_bp is what the
// recursive call receives. left+1 == right gives left associativity, which is
// what every operator here needs: a - b - c must be (a - b) - c.
InfixPower InfixBindingPower(TokenType type) {
  switch (type) {
    case TokenType::kOr:      return {kBpOr, kBpOr + 1};
    case TokenType::kAnd:     return {kBpAnd, kBpAnd + 1};
    case TokenType::kEq:
    case TokenType::kNe:
    case TokenType::kLt:
    case TokenType::kLe:
    case TokenType::kGt:
    case TokenType::kGe:
    case TokenType::kIs:
    case TokenType::kIn:
    case TokenType::kLike:
    case TokenType::kBetween: return {kBpCompare, kBpCompare + 1};
    case TokenType::kNot:     return {kBpCompare, kBpCompare + 1};  // NOT IN / NOT LIKE
    case TokenType::kConcat:  return {kBpConcat, kBpConcat + 1};
    case TokenType::kPlus:
    case TokenType::kMinus:   return {kBpAdd, kBpAdd + 1};
    case TokenType::kStar:
    case TokenType::kSlash:
    case TokenType::kPercent: return {kBpMul, kBpMul + 1};
    default:                  return {0, 0};
  }
}

BinaryOp BinaryOpFor(TokenType type) {
  switch (type) {
    case TokenType::kPlus:    return BinaryOp::kAdd;
    case TokenType::kMinus:   return BinaryOp::kSubtract;
    case TokenType::kStar:    return BinaryOp::kMultiply;
    case TokenType::kSlash:   return BinaryOp::kDivide;
    case TokenType::kPercent: return BinaryOp::kModulo;
    case TokenType::kConcat:  return BinaryOp::kConcat;
    case TokenType::kEq:      return BinaryOp::kEquals;
    case TokenType::kNe:      return BinaryOp::kNotEquals;
    case TokenType::kLt:      return BinaryOp::kLess;
    case TokenType::kLe:      return BinaryOp::kLessEqual;
    case TokenType::kGt:      return BinaryOp::kGreater;
    case TokenType::kGe:      return BinaryOp::kGreaterEqual;
    case TokenType::kAnd:     return BinaryOp::kAnd;
    case TokenType::kOr:      return BinaryOp::kOr;
    case TokenType::kLike:    return BinaryOp::kLike;
    default:                  return BinaryOp::kAdd;
  }
}

bool IEquals(std::string_view a, std::string_view lower) {
  return a.size() == lower.size() &&
         std::equal(a.begin(), a.end(), lower.begin(), [](char x, char y) {
           return (x >= 'A' && x <= 'Z' ? static_cast<char>(x + 32) : x) == y;
         });
}

// DATE '2026-12-28' and TIMESTAMP '...' are how standard SQL writes these.
bool IsTypedLiteral(const Token& type, const Token& next) {
  return (type.type == TokenType::kDate || type.type == TokenType::kTimestamp) &&
         next.type == TokenType::kStringLiteral;
}

}  // namespace

const char* BinaryOpName(BinaryOp op) noexcept {
  switch (op) {
    case BinaryOp::kAdd:          return "+";
    case BinaryOp::kSubtract:     return "-";
    case BinaryOp::kMultiply:     return "*";
    case BinaryOp::kDivide:       return "/";
    case BinaryOp::kModulo:       return "%";
    case BinaryOp::kConcat:       return "||";
    case BinaryOp::kEquals:       return "=";
    case BinaryOp::kNotEquals:    return "<>";
    case BinaryOp::kLess:         return "<";
    case BinaryOp::kLessEqual:    return "<=";
    case BinaryOp::kGreater:      return ">";
    case BinaryOp::kGreaterEqual: return ">=";
    case BinaryOp::kAnd:          return "AND";
    case BinaryOp::kOr:           return "OR";
    case BinaryOp::kLike:         return "LIKE";
  }
  return "?";
}

const char* UnaryOpName(UnaryOp op) noexcept {
  return op == UnaryOp::kNegate ? "-" : "NOT";
}

Result<Expr*> Parser::ParseExpr(int min_bp) {
  const Nesting nesting(this);
  if (nesting.too_deep()) return ErrorAt(Peek(), "the expression is nested too deeply");
  SLATE_ASSIGN_OR_RETURN(Expr* left, ParsePrefix());
  int chained = 0;

  for (;;) {
    const Token& op = Peek();
    const InfixPower power = InfixBindingPower(op.type);
    if (power.left_bp == 0 || power.left_bp < min_bp) break;
    // `DEFAULT 5 NOT NULL`: this NOT belongs to the column, not to the 5.
    if (op.type == TokenType::kNot && Peek(1).type == TokenType::kNull) break;

    Advance();
    // `a OR b OR c ...` nests to the left without recursing here, but everything
    // that later walks the tree does recurse.
    if (++chained > kMaxChain || static_cast<size_t>(chained) > StackRemaining() / 1024) return ErrorAt(op, "the expression has too many terms");
    SLATE_ASSIGN_OR_RETURN(left, ParseInfix(left, op, power.right_bp));
  }
  return left;
}

Result<std::span<OrderByItem>> Parser::ParseOrderBy() {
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
  return Intern(order);
}

Status Parser::ParseFrameBound(WindowFrame::Bound* bound, Expr** offset) {
  using Bound = WindowFrame::Bound;
  const Token start = Peek();
  const bool unbounded = MatchWord("unbounded");
  if (!unbounded) {
    if (MatchWord("current")) {
      if (!MatchWord("row")) return ErrorAt(Peek(), "expected ROW after CURRENT");
      *bound = Bound::kCurrentRow;
      return Status::Ok();
    }
    // Stops before the AND of `BETWEEN 1 PRECEDING AND ...`.
    SLATE_ASSIGN_OR_RETURN(*offset, ParseExpr(kBpAdd));
  }
  if (MatchWord("preceding")) {
    *bound = unbounded ? Bound::kUnboundedPreceding : Bound::kPreceding;
  } else if (MatchWord("following")) {
    *bound = unbounded ? Bound::kUnboundedFollowing : Bound::kFollowing;
  } else {
    return ErrorAt(start, "expected CURRENT ROW, or UNBOUNDED or a number before PRECEDING "
                          "or FOLLOWING");
  }
  return Status::Ok();
}

Result<WindowSpec*> Parser::ParseWindow() {
  using Bound = WindowFrame::Bound;
  SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, "OVER").status());
  WindowSpec* window = result_->arena.Make<WindowSpec>();
  if (Check(TokenType::kIdentifier) && Peek(1).type == TokenType::kBy && MatchWord("partition")) {
    Advance();
    std::vector<Expr*> keys;
    do {
      SLATE_ASSIGN_OR_RETURN(Expr* key, ParseExpr(0));
      keys.push_back(key);
    } while (Match(TokenType::kComma));
    window->partition_by = Intern(keys);
  }
  if (Match(TokenType::kOrder)) {
    SLATE_ASSIGN_OR_RETURN(window->order_by, ParseOrderBy());
  }
  WindowFrame& frame = window->frame;
  const Token start = Peek();
  frame.rows = MatchWord("rows");
  if (frame.rows || MatchWord("range")) {
    if (Match(TokenType::kBetween)) {
      SLATE_RETURN_IF_ERROR(ParseFrameBound(&frame.start, &frame.start_offset));
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kAnd, "BETWEEN").status());
      SLATE_RETURN_IF_ERROR(ParseFrameBound(&frame.end, &frame.end_offset));
    } else {
      SLATE_RETURN_IF_ERROR(ParseFrameBound(&frame.start, &frame.start_offset));
    }
    if (frame.start == Bound::kUnboundedFollowing || frame.end == Bound::kUnboundedPreceding ||
        frame.start > frame.end) {
      return ErrorAt(start, "the window's frame would end before it starts");
    }
    if (!frame.rows && (frame.start_offset != nullptr || frame.end_offset != nullptr)) {
      return ErrorAt(start, "RANGE cannot count; use ROWS with n PRECEDING or n FOLLOWING");
    }
  }
  if (!Check(TokenType::kRParen)) {
    return ErrorAt(Peek(), "expected PARTITION BY, ORDER BY, ROWS, RANGE or ')' in OVER");
  }
  Advance();
  return window;
}

Result<Expr*> Parser::ParsePrefix() {
  const Token& token = Peek();

  if (IsTypedLiteral(token, Peek(1))) {
    Advance();
    auto* text = MakeNode<LiteralExpr>(NodeType::kLiteral, Peek());
    text->value = Value::Varchar(Advance().value);
    auto* cast = MakeNode<CastExpr>(NodeType::kCast, token);
    cast->operand = text;
    cast->target = token.type == TokenType::kDate ? TypeId::kDate : TypeId::kTimestamp;
    return static_cast<Expr*>(cast);
  }

  switch (token.type) {
    case TokenType::kNumericLiteral: {
      Advance();
      auto* node = MakeNode<LiteralExpr>(NodeType::kLiteral, token);
      const std::string_view text = token.text;
      int64_t integer = 0;
      const auto [ptr, ec] = std::from_chars(text.data(), text.data() + text.size(), integer);
      if (ec == std::errc{} && ptr == text.data() + text.size()) {
        node->value = Value::BigInt(integer);
        return static_cast<Expr*>(node);
      }
      // 19.99 is a DECIMAL and 1999e-2 a DOUBLE, as the standard has it. So is a
      // number with too many digits for a DECIMAL.
      if (text.find_first_of("eE") == std::string_view::npos) {
        if (const std::optional<Value> exact = DecimalParseExact(text)) {
          node->value = *exact;
          return static_cast<Expr*>(node);
        }
      }
      const double number = std::strtod(std::string{text}.c_str(), nullptr);
      if (!std::isfinite(number)) {
        return ErrorAt(token, "the number " + std::string{text} + " is too large");
      }
      node->value = Value::Double(number);
      return static_cast<Expr*>(node);
    }

    case TokenType::kStringLiteral: {
      Advance();
      auto* node = MakeNode<LiteralExpr>(NodeType::kLiteral, token);
      node->value = Value::Varchar(token.value);
      return static_cast<Expr*>(node);
    }

    case TokenType::kTrue:
    case TokenType::kFalse: {
      Advance();
      auto* node = MakeNode<LiteralExpr>(NodeType::kLiteral, token);
      node->value = Value::Boolean(token.type == TokenType::kTrue);
      return static_cast<Expr*>(node);
    }

    case TokenType::kNull: {
      Advance();
      auto* node = MakeNode<LiteralExpr>(NodeType::kLiteral, token);
      node->value = Value{};   // typed later, by the binder
      return static_cast<Expr*>(node);
    }

    case TokenType::kParameter: {
      Advance();
      auto* node = MakeNode<ParameterExpr>(NodeType::kParameter, token);
      node->index = ++result_->parameter_count;
      return static_cast<Expr*>(node);
    }

    case TokenType::kStar: {
      Advance();
      return static_cast<Expr*>(MakeNode<StarExpr>(NodeType::kStar, token));
    }

    case TokenType::kMinus: {
      Advance();
      // Unary minus binds tighter than any binary operator, so -a * b is
      // (-a) * b and -a + b is (-a) + b.
      SLATE_ASSIGN_OR_RETURN(Expr* operand, ParseExpr(kBpUnary));
      auto* node = MakeNode<UnaryOpExpr>(NodeType::kUnaryOp, token);
      node->op = UnaryOp::kNegate;
      node->operand = operand;
      return static_cast<Expr*>(node);
    }

    case TokenType::kPlus: {
      Advance();   // unary plus is a no-op
      return ParseExpr(kBpUnary);
    }

    case TokenType::kNot: {
      Advance();
      SLATE_ASSIGN_OR_RETURN(Expr* operand, ParseExpr(kBpNot));
      auto* node = MakeNode<UnaryOpExpr>(NodeType::kUnaryOp, token);
      node->op = UnaryOp::kNot;
      node->operand = operand;
      return static_cast<Expr*>(node);
    }

    case TokenType::kExists: {
      Advance();
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, "EXISTS").status());
      SLATE_ASSIGN_OR_RETURN(Statement* inner, ParseSelect());
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "EXISTS").status());
      auto* node = MakeNode<ExistsExpr>(NodeType::kExists, token);
      node->query = static_cast<SelectStmt*>(inner);
      return static_cast<Expr*>(node);
    }

    case TokenType::kLParen: {
      // A parenthesised SELECT is a scalar subquery; anything else is grouping.
      if (AtSelect(1)) {
        Advance();
        SLATE_ASSIGN_OR_RETURN(Statement* inner, ParseSelect());
        SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "scalar subquery").status());
        auto* node = MakeNode<SubqueryExpr>(NodeType::kSubquery, token);
        node->query = static_cast<SelectStmt*>(inner);
        return static_cast<Expr*>(node);
      }
      Advance();
      SLATE_ASSIGN_OR_RETURN(Expr* inner, ParseExpr(0));
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "parenthesised expression").status());
      return inner;
    }

    case TokenType::kCase: {
      Advance();
      auto* node = MakeNode<CaseExpr>(NodeType::kCase, token);
      if (!Check(TokenType::kWhen)) {
        SLATE_ASSIGN_OR_RETURN(node->operand, ParseExpr(0));
      }
      std::vector<CaseExpr::Branch> branches;
      while (Match(TokenType::kWhen)) {
        CaseExpr::Branch branch{};
        SLATE_ASSIGN_OR_RETURN(branch.when, ParseExpr(0));
        SLATE_RETURN_IF_ERROR(Expect(TokenType::kThen, "CASE branch").status());
        SLATE_ASSIGN_OR_RETURN(branch.then, ParseExpr(0));
        branches.push_back(branch);
      }
      if (branches.empty()) return ErrorAt(token, "CASE needs at least one WHEN branch");
      if (Match(TokenType::kElse)) {
        SLATE_ASSIGN_OR_RETURN(node->else_result, ParseExpr(0));
      }
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kEnd, "CASE expression").status());
      node->branches = Intern(branches);
      return static_cast<Expr*>(node);
    }

    case TokenType::kIdentifier: {
      Advance();

      // A '(' straight after an identifier makes it a function call.
      if (Check(TokenType::kLParen)) {
        Advance();
        if (IEquals(token.value, "cast")) {   // not reserved, so not a keyword
          auto* cast = MakeNode<CastExpr>(NodeType::kCast, token);
          SLATE_ASSIGN_OR_RETURN(cast->operand, ParseExpr(0));
          SLATE_RETURN_IF_ERROR(Expect(TokenType::kAs, "CAST").status());
          SLATE_ASSIGN_OR_RETURN(cast->target, ParseTypeName(&cast->length));
          SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "CAST").status());
          return static_cast<Expr*>(cast);
        }
        auto* node = MakeNode<FunctionCallExpr>(NodeType::kFunctionCall, token);
        node->name = token.value;
        node->distinct = Match(TokenType::kDistinct);

        if (Check(TokenType::kStar)) {
          Advance();
          node->star = true;
        } else if (!Check(TokenType::kRParen)) {
          std::vector<Expr*> arguments;
          do {
            SLATE_ASSIGN_OR_RETURN(Expr* argument, ParseExpr(0));
            arguments.push_back(argument);
          } while (Match(TokenType::kComma));
          node->arguments = Intern(arguments);
        }
        SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "function call").status());
        // Not a keyword: `COUNT(*) over` without a parenthesis is an alias.
        if (Peek(1).type == TokenType::kLParen && MatchWord("over")) {
          SLATE_ASSIGN_OR_RETURN(node->over, ParseWindow());
        }
        return static_cast<Expr*>(node);
      }

      // Qualified: t.c, or t.* in a select list.
      if (Check(TokenType::kDot)) {
        Advance();
        if (Check(TokenType::kStar)) {
          const Token& star = Advance();
          auto* node = MakeNode<StarExpr>(NodeType::kStar, star);
          node->table = token.value;
          return static_cast<Expr*>(node);
        }
        SLATE_ASSIGN_OR_RETURN(const Token column,
                               Expect(TokenType::kIdentifier, "qualified column name"));
        auto* node = MakeNode<ColumnRefExpr>(NodeType::kColumnRef, token);
        node->table = token.value;
        node->column = column.value;
        return static_cast<Expr*>(node);
      }
      auto* node = MakeNode<ColumnRefExpr>(NodeType::kColumnRef, token);
      node->column = token.value;
      return static_cast<Expr*>(node);
    }

    default:
      return ErrorAt(token, std::string{"expected an expression but found "} +
                                TokenTypeName(token.type));
  }
}

Result<Expr*> Parser::ParseInfix(Expr* left, const Token& op, int right_bp) {
  switch (op.type) {
    case TokenType::kIs: {
      // IS NULL / IS NOT NULL. Postfix, so it consumes no right operand.
      const bool negated = Match(TokenType::kNot);
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kNull, "IS [NOT] NULL").status());
      auto* node = MakeNode<IsNullExpr>(NodeType::kIsNull, op);
      node->operand = left;
      node->negated = negated;
      return static_cast<Expr*>(node);
    }

    case TokenType::kBetween: {
      // The trap: `a BETWEEN x AND y` contains an AND that is part of BETWEEN,
      // not a boolean operator. Parsing the upper bound at kBpAnd + 1 stops
      // ParseExpr consuming that AND, so the bound ends where it should.
      auto* node = MakeNode<BetweenExpr>(NodeType::kBetween, op);
      node->value = left;
      SLATE_ASSIGN_OR_RETURN(node->lower, ParseExpr(kBpAnd + 1));
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kAnd, "BETWEEN ... AND ...").status());
      SLATE_ASSIGN_OR_RETURN(node->upper, ParseExpr(kBpAnd + 1));
      return static_cast<Expr*>(node);
    }

    case TokenType::kIn: {
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kLParen, "IN list").status());

      // `IN (SELECT ...)` is membership in a query result, not in a list.
      if (AtSelect()) {
        SLATE_ASSIGN_OR_RETURN(Statement* inner, ParseSelect());
        SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "IN subquery").status());
        auto* node = MakeNode<InSubqueryExpr>(NodeType::kInSubquery, op);
        node->value = left;
        node->query = static_cast<SelectStmt*>(inner);
        return static_cast<Expr*>(node);
      }

      std::vector<Expr*> items;
      if (!Check(TokenType::kRParen)) {
        do {
          SLATE_ASSIGN_OR_RETURN(Expr* item, ParseExpr(0));
          items.push_back(item);
        } while (Match(TokenType::kComma));
      }
      SLATE_RETURN_IF_ERROR(Expect(TokenType::kRParen, "IN list").status());
      auto* node = MakeNode<InListExpr>(NodeType::kInList, op);
      node->value = left;
      node->items = Intern(items);
      return static_cast<Expr*>(node);
    }

    case TokenType::kNot: {
      // NOT as an infix token means NOT IN or NOT LIKE; the negation belongs to
      // the operator that follows.
      if (Check(TokenType::kIn)) {
        const Token& in = Advance();
        SLATE_ASSIGN_OR_RETURN(Expr* node, ParseInfix(left, in, right_bp));
        // NOT IN applies to whichever shape the IN turned out to be.
        if (node->type == NodeType::kInSubquery) {
          static_cast<InSubqueryExpr*>(node)->negated = true;
        } else {
          static_cast<InListExpr*>(node)->negated = true;
        }
        return node;
      }
      if (Check(TokenType::kBetween)) {
        const Token& between = Advance();
        SLATE_ASSIGN_OR_RETURN(Expr* node, ParseInfix(left, between, right_bp));
        static_cast<BetweenExpr*>(node)->negated = true;
        return node;
      }
      if (Check(TokenType::kLike)) {
        const Token& like = Advance();
        SLATE_ASSIGN_OR_RETURN(Expr* inner, ParseInfix(left, like, right_bp));
        auto* node = MakeNode<UnaryOpExpr>(NodeType::kUnaryOp, op);
        node->op = UnaryOp::kNot;
        node->operand = inner;
        return static_cast<Expr*>(node);
      }
      return ErrorAt(op, "expected IN, LIKE or BETWEEN after NOT");
    }

    default: {
      SLATE_ASSIGN_OR_RETURN(Expr* right, ParseExpr(right_bp));
      auto* node = MakeNode<BinaryOpExpr>(NodeType::kBinaryOp, op);
      node->op = BinaryOpFor(op.type);
      node->left = left;
      node->right = right;
      return static_cast<Expr*>(node);
    }
  }
}

}  // namespace slate
