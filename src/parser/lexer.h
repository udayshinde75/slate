// Hand-written SQL lexer: single pass, table-driven, no regex, no generator.
#pragma once

#include <slate/status.h>

#include "../common/arena.h"
#include "token.h"

#include <string_view>
#include <vector>

namespace slate {

class Lexer {
 public:
  // `sql` must outlive the returned tokens and everything derived from them.
  // `arena` holds only the decoded text of string literals that needed
  // unescaping; every other token points straight into `sql`.
  Lexer(std::string_view sql, Arena* arena) : sql_(sql), arena_(arena) {}

  // Stops at the first error. Errors carry line and column so the caller can
  // point at the offending text.
  Result<std::vector<Token>> Tokenize();

  // Human-readable position, for error messages.
  [[nodiscard]] static std::string Describe(const Token& token);

 private:
  Token Next();
  void SkipWhitespaceAndComments();
  Token LexIdentifierOrKeyword();
  Token LexNumber();
  Result<Token> LexString(char quote);
  Token Make(TokenType type, size_t start, uint32_t line, uint32_t column) const;

  [[nodiscard]] char Peek(size_t ahead = 0) const {
    return pos_ + ahead < sql_.size() ? sql_[pos_ + ahead] : '\0';
  }
  void Advance();

  std::string_view sql_;
  Arena* arena_;
  size_t pos_ = 0;
  uint32_t line_ = 1;
  uint32_t column_ = 1;
  Status error_;
};

// Case-insensitive keyword lookup. Returns kIdentifier when `text` is not a
// keyword.
TokenType LookupKeyword(std::string_view text) noexcept;

}  // namespace slate
