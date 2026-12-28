// SQL tokens.
//
// A token's text is a std::string_view into the ORIGINAL sql buffer, so the
// lexer allocates nothing. The requirement that the SQL outlive the tokens is
// naturally satisfied for one statement's compilation, and is enforced by
// Parser taking the SQL by string_view and the arena owning a copy when a plan
// is cached.
#pragma once

#include <cstdint>
#include <string_view>

namespace slate {

enum class TokenType : uint16_t {
  kEof = 0,
  kIdentifier,
  kNumericLiteral,
  kStringLiteral,
  kParameter,          // ?

  // Keywords. Contiguous so IsKeyword() is a range check.
  kSelect, kFrom, kWhere, kInsert, kInto, kValues, kUpdate, kSet, kDelete,
  kCreate, kDrop, kTable, kIndex, kOn, kAs, kDistinct,
  kOrder, kBy, kAsc, kDesc, kLimit, kOffset, kGroup, kHaving,
  kJoin, kInner, kLeft, kRight, kOuter, kFull, kCross,
  kAnd, kOr, kNot, kNull, kIs, kIn, kBetween, kLike, kExists,
  kCase, kWhen, kThen, kElse, kEnd,
  kBegin, kCommit, kRollback, kTransaction,
  kPrimary, kForeign, kKey, kUnique, kCheck, kDefault, kReferences, kConstraint,
  kTrue, kFalse, kExplain,
  kUnion, kIntersect, kExcept, kWith,
  // Type names.
  kInt, kInteger, kBigint, kFloat, kDouble, kBoolean, kVarchar, kText,
  kDate, kTimestamp, kBlob,
  kKeywordEnd,         // sentinel, never produced

  // Punctuation and operators.
  kLParen, kRParen, kComma, kSemicolon, kDot, kStar,
  kPlus, kMinus, kSlash, kPercent,
  kEq, kNe, kLt, kLe, kGt, kGe, kConcat,
};

const char* TokenTypeName(TokenType type) noexcept;

constexpr bool IsKeyword(TokenType type) noexcept {
  return type >= TokenType::kSelect && type < TokenType::kKeywordEnd;
}

struct Token {
  TokenType type = TokenType::kEof;
  std::string_view text;   // a view into the caller's SQL; never owned
  uint32_t line = 1;
  uint32_t column = 1;

  // For string literals: the decoded value, with '' unescaped. Points into the
  // lexer's arena when unescaping was needed, otherwise into the SQL itself.
  std::string_view value;
};

}  // namespace slate
