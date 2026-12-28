#include "parser/lexer.h"

#include <gtest/gtest.h>

#include <random>
#include <string>
#include <vector>

namespace slate {
namespace {

class LexerTest : public ::testing::Test {
 protected:
  std::vector<Token> Lex(std::string_view sql) {
    Lexer lexer(sql, &arena_);
    auto tokens = lexer.Tokenize();
    EXPECT_TRUE(tokens.ok()) << tokens.status().ToString();
    return tokens.ok() ? std::move(tokens).value() : std::vector<Token>{};
  }
  Status LexError(std::string_view sql) {
    Lexer lexer(sql, &arena_);
    auto tokens = lexer.Tokenize();
    return tokens.ok() ? Status::Ok() : tokens.status();
  }
  std::vector<TokenType> Types(std::string_view sql) {
    std::vector<TokenType> types;
    for (const Token& t : Lex(sql)) types.push_back(t.type);
    return types;
  }
  Arena arena_;
};

TEST_F(LexerTest, EmptyInputYieldsOnlyEof) {
  const auto tokens = Lex("");
  ASSERT_EQ(tokens.size(), 1u);
  EXPECT_EQ(tokens[0].type, TokenType::kEof);
  EXPECT_EQ(Lex("   \n\t  ").size(), 1u);
}

TEST_F(LexerTest, TokenisesASimpleSelect) {
  EXPECT_EQ(Types("SELECT name FROM users"),
            (std::vector<TokenType>{TokenType::kSelect, TokenType::kIdentifier,
                                    TokenType::kFrom, TokenType::kIdentifier,
                                    TokenType::kEof}));
}

TEST_F(LexerTest, KeywordsAreCaseInsensitiveButIdentifiersPreserveCase) {
  for (std::string_view sql : {"select", "SELECT", "SeLeCt"}) {
    ASSERT_EQ(Lex(sql)[0].type, TokenType::kSelect) << sql;
  }
  const auto tokens = Lex("MyTable");
  ASSERT_EQ(tokens[0].type, TokenType::kIdentifier);
  EXPECT_EQ(tokens[0].text, "MyTable") << "identifier case must be preserved";
}

// A quoted identifier is an identifier even when it spells a keyword. Without
// this, a column legitimately named "select" is unusable.
TEST_F(LexerTest, QuotedIdentifiersAreNeverKeywords) {
  const auto tokens = Lex(R"("select" "from")");
  ASSERT_GE(tokens.size(), 2u);
  EXPECT_EQ(tokens[0].type, TokenType::kIdentifier);
  EXPECT_EQ(tokens[0].value, "select");
  EXPECT_EQ(tokens[1].type, TokenType::kIdentifier);
}

// The doubled-quote rule. Getting it wrong silently truncates every value
// containing an apostrophe -- which is most human names.
TEST_F(LexerTest, DoubledQuotesEscapeWithinStrings) {
  const auto tokens = Lex("'it''s'");
  ASSERT_GE(tokens.size(), 1u);
  EXPECT_EQ(tokens[0].type, TokenType::kStringLiteral);
  EXPECT_EQ(tokens[0].value, "it's");

  EXPECT_EQ(Lex("''")[0].value, "") << "an empty string is not an error";
  EXPECT_EQ(Lex("''''")[0].value, "'");
  EXPECT_EQ(Lex("'a''b''c'")[0].value, "a'b'c");
}

TEST_F(LexerTest, StringsBorrowFromTheSqlWhenNoEscapingIsNeeded) {
  const std::string sql = "'plain'";
  Lexer lexer(sql, &arena_);
  const auto tokens = lexer.Tokenize().value();
  // The value should point INTO sql, not into the arena: the common case must
  // not allocate.
  EXPECT_GE(tokens[0].value.data(), sql.data());
  EXPECT_LT(tokens[0].value.data(), sql.data() + sql.size());
}

TEST_F(LexerTest, UnterminatedStringIsAnError) {
  const Status s = LexError("'no closing quote");
  EXPECT_FALSE(s.ok());
  EXPECT_EQ(s.code(), StatusCode::kSyntaxError);
  EXPECT_NE(s.message().find("unterminated"), std::string_view::npos);
}

TEST_F(LexerTest, NumericLiterals) {
  EXPECT_EQ(Lex("42")[0].text, "42");
  EXPECT_EQ(Lex("3.14")[0].text, "3.14");
  EXPECT_EQ(Lex(".5")[0].text, ".5");
  EXPECT_EQ(Lex("1e10")[0].text, "1e10");
  EXPECT_EQ(Lex("1E-5")[0].text, "1E-5");
  EXPECT_EQ(Lex("1.5e+3")[0].text, "1.5e+3");

  // "1.2.3" must not lex as one number. It becomes 1.2 then .3, which the
  // parser rejects -- the lexer's job is only to not swallow it whole.
  const auto tokens = Lex("1.2.3");
  EXPECT_GT(tokens.size(), 2u);
  EXPECT_EQ(tokens[0].text, "1.2");
}

// Maximal munch: "<=" is one token, not "<" followed by "=".
TEST_F(LexerTest, MultiCharacterOperators) {
  EXPECT_EQ(Types("<= >= <> != ||"),
            (std::vector<TokenType>{TokenType::kLe, TokenType::kGe, TokenType::kNe,
                                    TokenType::kNe, TokenType::kConcat, TokenType::kEof}));
  EXPECT_EQ(Types("< = >"),
            (std::vector<TokenType>{TokenType::kLt, TokenType::kEq, TokenType::kGt,
                                    TokenType::kEof}));
}

TEST_F(LexerTest, Comments) {
  EXPECT_EQ(Types("SELECT -- everything after this is gone\n1"),
            (std::vector<TokenType>{TokenType::kSelect, TokenType::kNumericLiteral,
                                    TokenType::kEof}));
  EXPECT_EQ(Types("SELECT /* inline */ 1"),
            (std::vector<TokenType>{TokenType::kSelect, TokenType::kNumericLiteral,
                                    TokenType::kEof}));
  EXPECT_EQ(Types("SELECT /* spans\nlines */ 1").size(), 3u);
  // An unterminated block comment consumes the rest, which is what every SQL
  // implementation does.
  EXPECT_EQ(Types("SELECT /* never closed").size(), 2u);
  // A comment marker inside a string is just text.
  EXPECT_EQ(Lex("'-- not a comment'")[0].value, "-- not a comment");
}

TEST_F(LexerTest, TracksLineAndColumnForErrorMessages) {
  const auto tokens = Lex("SELECT\n  name\nFROM t");
  ASSERT_GE(tokens.size(), 4u);
  EXPECT_EQ(tokens[0].line, 1u);
  EXPECT_EQ(tokens[0].column, 1u);
  EXPECT_EQ(tokens[1].line, 2u) << "the identifier is on line 2";
  EXPECT_EQ(tokens[1].column, 3u);
  EXPECT_EQ(tokens[2].line, 3u);
}

TEST_F(LexerTest, RejectsUnexpectedCharacters) {
  const Status s = LexError("SELECT # FROM t");
  EXPECT_FALSE(s.ok());
  EXPECT_NE(s.message().find("unexpected character"), std::string_view::npos);
  EXPECT_NE(s.message().find("line 1"), std::string_view::npos) << "errors must locate themselves";
}

TEST_F(LexerTest, LexesAFullStatementOfEachKind) {
  EXPECT_GT(Lex("CREATE TABLE t (id INTEGER PRIMARY KEY, name VARCHAR(64) NOT NULL)").size(), 15u);
  EXPECT_GT(Lex("INSERT INTO t VALUES (1, 'a'), (2, 'b')").size(), 12u);
  EXPECT_GT(Lex("SELECT a, b FROM t WHERE a >= 10 AND b <> 'x' ORDER BY a DESC LIMIT 5").size(),
            18u);
  EXPECT_GT(Lex("UPDATE t SET a = a + 1 WHERE id = ?").size(), 10u);
}

// ===========================================================================
// The property that makes the parser fuzzable: arbitrary bytes must either
// tokenise or produce a clean error, never crash and never hang. This is the
// whole reason slate_parser depends on nothing but slate_common.
// ===========================================================================
TEST_F(LexerTest, SurvivesArbitraryBytes) {
  std::mt19937_64 rng(20260801);
  for (int trial = 0; trial < 20000; ++trial) {
    std::string junk;
    junk.reserve(64);
    const size_t length = rng() % 64;
    for (size_t i = 0; i < length; ++i) junk.push_back(static_cast<char>(rng()));

    Arena arena;
    Lexer lexer(junk, &arena);
    auto tokens = lexer.Tokenize();
    if (!tokens.ok()) continue;
    // If it tokenised, every token must be well formed and point into the
    // input (or the arena), which ASan verifies by construction.
    for (const Token& token : tokens.value()) {
      (void)TokenTypeName(token.type);
      (void)token.text.size();
      (void)token.value.size();
    }
  }
}

TEST_F(LexerTest, SurvivesPathologicalButValidInput) {
  Arena arena;
  // Deeply nested comments, long identifiers, many quotes -- each has bitten a
  // real lexer at some point.
  const std::string long_identifier(4000, 'a');
  EXPECT_EQ(Lex(long_identifier)[0].text.size(), 4000u);
  EXPECT_TRUE(LexError(std::string(2000, '(')).ok());
  EXPECT_TRUE(LexError("/*" + std::string(5000, '*')).ok());

  std::string many_quotes;
  for (int i = 0; i < 500; ++i) many_quotes += "''";
  EXPECT_TRUE(LexError("'" + many_quotes + "'").ok());
}

TEST_F(LexerTest, EveryKeywordRoundTrips) {
  // Each keyword must lex as itself, not as an identifier -- a missing entry in
  // the table is silent until a query using it fails to parse.
  for (std::string_view keyword :
       {"select", "from", "where", "insert", "into", "values", "update", "set", "delete",
        "create", "drop", "table", "index", "on", "as", "distinct", "order", "by", "asc",
        "desc", "limit", "offset", "group", "having", "join", "inner", "left", "right",
        "outer", "full", "cross", "and", "or", "not", "null", "is", "in", "between",
        "like", "exists", "case", "when", "then", "else", "end", "begin", "commit",
        "rollback", "transaction", "primary", "foreign", "key", "unique", "check",
        "default", "references", "constraint", "true", "false", "explain", "int",
        "integer", "bigint", "float", "double", "boolean", "varchar", "text", "date",
        "timestamp", "blob"}) {
    const TokenType type = LookupKeyword(keyword);
    EXPECT_NE(type, TokenType::kIdentifier) << keyword << " is missing from the keyword table";
    EXPECT_TRUE(IsKeyword(type)) << keyword << " is not in the keyword range";
  }
  EXPECT_EQ(LookupKeyword("selectx"), TokenType::kIdentifier);
  EXPECT_EQ(LookupKeyword(""), TokenType::kIdentifier);
}

}  // namespace
}  // namespace slate
