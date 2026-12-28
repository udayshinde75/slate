#include "lexer.h"

#include "../common/macros.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <string>

namespace slate {
namespace {

struct KeywordEntry {
  std::string_view text;
  TokenType type;
};

// Sorted, so lookup is a binary search. constexpr so it costs nothing at
// runtime and cannot drift out of order without failing the static_assert.
// Size deduced: hand-counting it is a maintenance trap.
constexpr auto kKeywords = std::to_array<KeywordEntry>({
    {"and", TokenType::kAnd},           {"as", TokenType::kAs},
    {"asc", TokenType::kAsc},           {"begin", TokenType::kBegin},
    {"between", TokenType::kBetween},   {"bigint", TokenType::kBigint},
    {"blob", TokenType::kBlob},         {"boolean", TokenType::kBoolean},
    {"by", TokenType::kBy},             {"case", TokenType::kCase},
    {"check", TokenType::kCheck},       {"commit", TokenType::kCommit},
    {"constraint", TokenType::kConstraint},{"create", TokenType::kCreate},
    {"cross", TokenType::kCross},       {"date", TokenType::kDate},
    {"default", TokenType::kDefault},   {"delete", TokenType::kDelete},
    {"desc", TokenType::kDesc},         {"distinct", TokenType::kDistinct},
    {"double", TokenType::kDouble},     {"drop", TokenType::kDrop},
    {"else", TokenType::kElse},         {"end", TokenType::kEnd},
    {"except", TokenType::kExcept},     {"exists", TokenType::kExists},
    {"explain", TokenType::kExplain},   {"false", TokenType::kFalse},
    {"float", TokenType::kFloat},       {"foreign", TokenType::kForeign},
    {"from", TokenType::kFrom},         {"full", TokenType::kFull},
    {"group", TokenType::kGroup},       {"having", TokenType::kHaving},
    {"in", TokenType::kIn},             {"index", TokenType::kIndex},
    {"inner", TokenType::kInner},       {"insert", TokenType::kInsert},
    {"int", TokenType::kInt},           {"integer", TokenType::kInteger},
    {"intersect", TokenType::kIntersect},{"into", TokenType::kInto},
    {"is", TokenType::kIs},             {"join", TokenType::kJoin},
    {"key", TokenType::kKey},           {"left", TokenType::kLeft},
    {"like", TokenType::kLike},         {"limit", TokenType::kLimit},
    {"not", TokenType::kNot},           {"null", TokenType::kNull},
    {"offset", TokenType::kOffset},     {"on", TokenType::kOn},
    {"or", TokenType::kOr},             {"order", TokenType::kOrder},
    {"outer", TokenType::kOuter},       {"primary", TokenType::kPrimary},
    {"references", TokenType::kReferences},{"right", TokenType::kRight},
    {"rollback", TokenType::kRollback}, {"select", TokenType::kSelect},
    {"set", TokenType::kSet},           {"table", TokenType::kTable},
    {"text", TokenType::kText},         {"then", TokenType::kThen},
    {"timestamp", TokenType::kTimestamp},{"transaction", TokenType::kTransaction},
    {"true", TokenType::kTrue},         {"union", TokenType::kUnion},
    {"unique", TokenType::kUnique},     {"update", TokenType::kUpdate},
    {"values", TokenType::kValues},     {"varchar", TokenType::kVarchar},
    {"when", TokenType::kWhen},         {"where", TokenType::kWhere},
    {"with", TokenType::kWith},
});

constexpr bool KeywordsAreSorted() {
  for (size_t i = 1; i < kKeywords.size(); ++i) {
    if (!(kKeywords[i - 1].text < kKeywords[i].text)) return false;
  }
  return true;
}
static_assert(KeywordsAreSorted(), "kKeywords must stay sorted for binary search");

char Lower(char c) { return static_cast<char>(std::tolower(static_cast<unsigned char>(c))); }

bool IsIdentifierStart(char c) {
  return std::isalpha(static_cast<unsigned char>(c)) != 0 || c == '_';
}
bool IsIdentifierChar(char c) {
  return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_';
}

}  // namespace

const char* TokenTypeName(TokenType type) noexcept {
  switch (type) {
    case TokenType::kEof:            return "end of input";
    case TokenType::kIdentifier:     return "identifier";
    case TokenType::kNumericLiteral: return "number";
    case TokenType::kStringLiteral:  return "string";
    case TokenType::kParameter:      return "?";
    case TokenType::kLParen:         return "(";
    case TokenType::kRParen:         return ")";
    case TokenType::kComma:          return ",";
    case TokenType::kSemicolon:      return ";";
    case TokenType::kDot:            return ".";
    case TokenType::kStar:           return "*";
    case TokenType::kPlus:           return "+";
    case TokenType::kMinus:          return "-";
    case TokenType::kSlash:          return "/";
    case TokenType::kPercent:        return "%";
    case TokenType::kEq:             return "=";
    case TokenType::kNe:             return "<>";
    case TokenType::kLt:             return "<";
    case TokenType::kLe:             return "<=";
    case TokenType::kGt:             return ">";
    case TokenType::kGe:             return ">=";
    case TokenType::kConcat:         return "||";
    default: break;
  }
  for (const KeywordEntry& entry : kKeywords) {
    if (entry.type == type) return entry.text.data();
  }
  return "unknown";
}

TokenType LookupKeyword(std::string_view text) noexcept {
  if (text.empty() || text.size() > 16) return TokenType::kIdentifier;
  // Lowercase into a small stack buffer: SQL keywords are case-insensitive and
  // this must not allocate.
  char buffer[17];
  for (size_t i = 0; i < text.size(); ++i) buffer[i] = Lower(text[i]);
  const std::string_view needle{buffer, text.size()};

  const auto* it = std::lower_bound(
      kKeywords.begin(), kKeywords.end(), needle,
      [](const KeywordEntry& entry, std::string_view key) { return entry.text < key; });
  if (it != kKeywords.end() && it->text == needle) return it->type;
  return TokenType::kIdentifier;
}

void Lexer::Advance() {
  if (pos_ >= sql_.size()) return;
  if (sql_[pos_] == '\n') {
    ++line_;
    column_ = 1;
  } else {
    ++column_;
  }
  ++pos_;
}

Token Lexer::Make(TokenType type, size_t start, uint32_t line, uint32_t column) const {
  Token token;
  token.type = type;
  token.text = sql_.substr(start, pos_ - start);
  token.value = token.text;
  token.line = line;
  token.column = column;
  return token;
}

void Lexer::SkipWhitespaceAndComments() {
  for (;;) {
    while (pos_ < sql_.size() && std::isspace(static_cast<unsigned char>(sql_[pos_])) != 0) {
      Advance();
    }
    if (Peek() == '-' && Peek(1) == '-') {
      while (pos_ < sql_.size() && Peek() != '\n') Advance();
      continue;
    }
    if (Peek() == '/' && Peek(1) == '*') {
      Advance();
      Advance();
      // Not nested, deliberately: SQL does not require it and nesting makes an
      // unterminated comment much harder to report usefully.
      while (pos_ < sql_.size() && !(Peek() == '*' && Peek(1) == '/')) Advance();
      if (pos_ < sql_.size()) {
        Advance();
        Advance();
      }
      continue;
    }
    return;
  }
}

Token Lexer::LexIdentifierOrKeyword() {
  const size_t start = pos_;
  const uint32_t line = line_;
  const uint32_t column = column_;
  while (IsIdentifierChar(Peek())) Advance();
  Token token = Make(TokenType::kIdentifier, start, line, column);
  token.type = LookupKeyword(token.text);
  return token;
}

Token Lexer::LexNumber() {
  const size_t start = pos_;
  const uint32_t line = line_;
  const uint32_t column = column_;
  bool seen_dot = false;
  bool seen_exponent = false;

  while (pos_ < sql_.size()) {
    const char c = Peek();
    if (std::isdigit(static_cast<unsigned char>(c)) != 0) {
      Advance();
    } else if (c == '.' && !seen_dot && !seen_exponent) {
      seen_dot = true;
      Advance();
    } else if ((c == 'e' || c == 'E') && !seen_exponent &&
               (std::isdigit(static_cast<unsigned char>(Peek(1))) != 0 ||
                ((Peek(1) == '+' || Peek(1) == '-') &&
                 std::isdigit(static_cast<unsigned char>(Peek(2))) != 0))) {
      seen_exponent = true;
      Advance();
      if (Peek() == '+' || Peek() == '-') Advance();
    } else {
      break;
    }
  }
  return Make(TokenType::kNumericLiteral, start, line, column);
}

Result<Token> Lexer::LexString(char quote) {
  const size_t start = pos_;
  const uint32_t line = line_;
  const uint32_t column = column_;
  Advance();   // opening quote

  std::string decoded;
  bool needs_decoding = false;
  const size_t body_start = pos_;

  for (;;) {
    if (pos_ >= sql_.size()) {
      return Status{StatusCode::kSyntaxError,
                    "unterminated string starting at line " + std::to_string(line) +
                        ", column " + std::to_string(column)};
    }
    if (Peek() == quote) {
      // A doubled quote is an escaped quote, not the end. Getting this wrong
      // silently truncates every value containing an apostrophe.
      if (Peek(1) == quote) {
        if (!needs_decoding) {
          decoded.assign(sql_.substr(body_start, pos_ - body_start));
          needs_decoding = true;
        }
        decoded.push_back(quote);
        Advance();
        Advance();
        continue;
      }
      break;
    }
    if (needs_decoding) decoded.push_back(Peek());
    Advance();
  }

  const size_t body_end = pos_;
  Advance();   // closing quote

  Token token = Make(quote == '"' ? TokenType::kIdentifier : TokenType::kStringLiteral,
                     start, line, column);
  if (needs_decoding) {
    token.value = arena_->CopyString(decoded);
  } else {
    token.value = sql_.substr(body_start, body_end - body_start);
  }
  return token;
}

Token Lexer::Next() {
  SkipWhitespaceAndComments();
  const size_t start = pos_;
  const uint32_t line = line_;
  const uint32_t column = column_;

  if (pos_ >= sql_.size()) return Make(TokenType::kEof, start, line, column);

  const char c = Peek();
  if (IsIdentifierStart(c)) return LexIdentifierOrKeyword();
  if (std::isdigit(static_cast<unsigned char>(c)) != 0) return LexNumber();
  if (c == '.' && std::isdigit(static_cast<unsigned char>(Peek(1))) != 0) return LexNumber();

  if (c == '\'' || c == '"') {
    auto token = LexString(c);
    if (!token.ok()) {
      error_ = std::move(token).status();
      return Make(TokenType::kEof, start, line, column);
    }
    return std::move(token).value();
  }

  // Multi-character operators first: maximal munch.
  const char next = Peek(1);
  if (c == '<' && next == '=') { Advance(); Advance(); return Make(TokenType::kLe, start, line, column); }
  if (c == '>' && next == '=') { Advance(); Advance(); return Make(TokenType::kGe, start, line, column); }
  if (c == '<' && next == '>') { Advance(); Advance(); return Make(TokenType::kNe, start, line, column); }
  if (c == '!' && next == '=') { Advance(); Advance(); return Make(TokenType::kNe, start, line, column); }
  if (c == '|' && next == '|') { Advance(); Advance(); return Make(TokenType::kConcat, start, line, column); }

  Advance();
  switch (c) {
    case '(': return Make(TokenType::kLParen, start, line, column);
    case ')': return Make(TokenType::kRParen, start, line, column);
    case ',': return Make(TokenType::kComma, start, line, column);
    case ';': return Make(TokenType::kSemicolon, start, line, column);
    case '.': return Make(TokenType::kDot, start, line, column);
    case '*': return Make(TokenType::kStar, start, line, column);
    case '+': return Make(TokenType::kPlus, start, line, column);
    case '-': return Make(TokenType::kMinus, start, line, column);
    case '/': return Make(TokenType::kSlash, start, line, column);
    case '%': return Make(TokenType::kPercent, start, line, column);
    case '=': return Make(TokenType::kEq, start, line, column);
    case '<': return Make(TokenType::kLt, start, line, column);
    case '>': return Make(TokenType::kGt, start, line, column);
    case '?': return Make(TokenType::kParameter, start, line, column);
    default: break;
  }

  error_ = Status{StatusCode::kSyntaxError,
                  std::string{"unexpected character '"} + c + "' at line " +
                      std::to_string(line) + ", column " + std::to_string(column)};
  return Make(TokenType::kEof, start, line, column);
}

Result<std::vector<Token>> Lexer::Tokenize() {
  std::vector<Token> tokens;
  for (;;) {
    Token token = Next();
    if (!error_.ok()) return error_;
    tokens.push_back(token);
    if (token.type == TokenType::kEof) break;
    if (tokens.size() > 1'000'000) {
      return Status{StatusCode::kSyntaxError, "statement has too many tokens"};
    }
  }
  return tokens;
}

std::string Lexer::Describe(const Token& token) {
  return "line " + std::to_string(token.line) + ", column " + std::to_string(token.column);
}

}  // namespace slate
