#include "cfront/lexer.hpp"

#include <cmath>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{

using cfront::Diagnostic;
using cfront::LexResult;
using cfront::Lexer;
using cfront::LiteralValue;
using cfront::SourcePosition;
using cfront::Token;
using cfront::TokenKind;

struct Failure : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

void check(bool condition, const std::string &message)
{
    if (!condition)
        throw Failure(message);
}

std::string describeToken(const Token &token)
{
    std::ostringstream out;
    out << "kind=" << cfront::tokenKindName(token.kind)
        << " lexeme='" << token.lexeme << "'"
        << " span=" << token.span.start.byteOffset
        << ".." << token.span.end.byteOffset
        << " (" << token.span.start.line << ":" << token.span.start.column
        << ".." << token.span.end.line << ":" << token.span.end.column << ")";
    return out.str();
}

void expectTokens(const LexResult &result,
                  const std::vector<std::pair<TokenKind, std::string>> &expected)
{
    if (result.hasErrors())
    {
        const Diagnostic &diagnostic = result.diagnostics.front();
        throw Failure(
            "unexpected lexical diagnostic " + diagnostic.code + " at byte " +
            std::to_string(diagnostic.span.start.byteOffset) + ": " +
            diagnostic.message);
    }
    check(result.tokens.size() == expected.size() + 1,
          "unexpected token count");
    check(result.tokens.back().kind == TokenKind::END_OF_FILE,
          "last token must be END_OF_FILE");
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        const Token &token = result.tokens[i];
        check(token.kind == expected[i].first,
              "kind mismatch at token " + std::to_string(i) + ": " +
                  describeToken(token));
        check(token.lexeme == expected[i].second,
              "lexeme mismatch at token " + std::to_string(i) + ": " +
                  describeToken(token));
    }
}

void expectOneDiagnostic(const LexResult &result, const Token &token,
                         std::size_t diagnosticIndex,
                         const std::string &code,
                         std::size_t startOffset,
                         std::size_t endOffset)
{
    check(diagnosticIndex < result.diagnostics.size(),
          "missing diagnostic " + code + " for token " + describeToken(token));
    const Diagnostic &diagnostic = result.diagnostics[diagnosticIndex];
    check(diagnostic.code == code,
          "diagnostic code mismatch: got " + diagnostic.code +
              ", expected " + code);
    check(diagnostic.severity == cfront::DiagnosticSeverity::Error,
          "diagnostic severity must be Error");
    check(!diagnostic.message.empty(), "diagnostic message must not be empty");
    check(diagnostic.span.start.byteOffset == startOffset &&
              diagnostic.span.end.byteOffset == endOffset,
          "diagnostic byte span mismatch for " + code +
              ": got " +
              std::to_string(diagnostic.span.start.byteOffset) + ".." +
              std::to_string(diagnostic.span.end.byteOffset));
}

template <typename T>
T literalAs(const Token &token)
{
    const T *value = std::get_if<T>(&token.literalValue);
    if (value == nullptr)
        throw Failure("literal value has unexpected alternative for " +
                      describeToken(token));
    return *value;
}

LexResult lexOne(const std::string &source, TokenKind kind,
                 const std::string &expectedCode)
{
    const LexResult result = Lexer(source).tokenize();
    check(result.diagnostics.size() == 1,
          "expected exactly one diagnostic for '" + source + "', got " +
              std::to_string(result.diagnostics.size()));
    check(result.tokens.size() == 1 &&
              result.tokens.front().kind == TokenKind::END_OF_FILE,
          "invalid literal must not emit a token for '" + source + "'");
    (void)kind;
    check(result.diagnostics.front().code == expectedCode,
          "wrong diagnostic for '" + source + "': got " +
              result.diagnostics.front().code + ", expected " + expectedCode);
    return result;
}

void testKeywordsAndIdentifiers()
{
    const std::string source =
        "int float char void if else while do for break continue return "
        "alpha _x x1 intx if_ while9 Int IF";
    const LexResult result = Lexer(source).tokenize();
    const std::vector<std::pair<TokenKind, std::string>> expected{
        {TokenKind::KW_INT, "int"},
        {TokenKind::KW_FLOAT, "float"},
        {TokenKind::KW_CHAR, "char"},
        {TokenKind::KW_VOID, "void"},
        {TokenKind::KW_IF, "if"},
        {TokenKind::KW_ELSE, "else"},
        {TokenKind::KW_WHILE, "while"},
        {TokenKind::KW_DO, "do"},
        {TokenKind::KW_FOR, "for"},
        {TokenKind::KW_BREAK, "break"},
        {TokenKind::KW_CONTINUE, "continue"},
        {TokenKind::KW_RETURN, "return"},
        {TokenKind::IDENTIFIER, "alpha"},
        {TokenKind::IDENTIFIER, "_x"},
        {TokenKind::IDENTIFIER, "x1"},
        {TokenKind::IDENTIFIER, "intx"},
        {TokenKind::IDENTIFIER, "if_"},
        {TokenKind::IDENTIFIER, "while9"},
        {TokenKind::IDENTIFIER, "Int"},
        {TokenKind::IDENTIFIER, "IF"}
    };
    expectTokens(result, expected);
}

void testIntegerLiterals()
{
    const LexResult result = Lexer(
        "0 123 077 0x10 0X2A 9223372036854775807 "
        "0x7fffffffffffffff").tokenize();
    expectTokens(result, {
        {TokenKind::INT_LITERAL, "0"},
        {TokenKind::INT_LITERAL, "123"},
        {TokenKind::INT_LITERAL, "077"},
        {TokenKind::INT_LITERAL, "0x10"},
        {TokenKind::INT_LITERAL, "0X2A"},
        {TokenKind::INT_LITERAL, "9223372036854775807"},
        {TokenKind::INT_LITERAL, "0x7fffffffffffffff"}
    });
    const std::uint64_t expected[]{
        0, 123, 63, 16, 42,
        std::uint64_t{std::numeric_limits<std::int64_t>::max()},
        std::uint64_t{std::numeric_limits<std::int64_t>::max()}
    };
    for (std::size_t i = 0; i < 7; ++i)
        check(literalAs<cfront::IntegerLiteralValue>(result.tokens[i]).magnitude ==
                  expected[i],
              "integer value mismatch at index " + std::to_string(i));
}

void testIntegerMagnitudeBoundaries()
{
    const LexResult valid = Lexer(
        "9223372036854775807 9223372036854775808 "
        "0x7fffffffffffffff 0x8000000000000000 "
        "0777777777777777777777 01000000000000000000000 "
        "-9223372036854775808 +9223372036854775808").tokenize();
    expectTokens(valid, {
        {TokenKind::INT_LITERAL, "9223372036854775807"},
        {TokenKind::INT_LITERAL, "9223372036854775808"},
        {TokenKind::INT_LITERAL, "0x7fffffffffffffff"},
        {TokenKind::INT_LITERAL, "0x8000000000000000"},
        {TokenKind::INT_LITERAL, "0777777777777777777777"},
        {TokenKind::INT_LITERAL, "01000000000000000000000"},
        {TokenKind::MINUS, "-"},
        {TokenKind::INT_LITERAL, "9223372036854775808"},
        {TokenKind::PLUS, "+"},
        {TokenKind::INT_LITERAL, "9223372036854775808"}
    });
    const std::uint64_t expected[]{
        std::uint64_t{std::numeric_limits<std::int64_t>::max()},
        std::uint64_t{std::numeric_limits<std::int64_t>::max()} + 1U,
        std::uint64_t{std::numeric_limits<std::int64_t>::max()},
        std::uint64_t{std::numeric_limits<std::int64_t>::max()} + 1U,
        std::uint64_t{std::numeric_limits<std::int64_t>::max()},
        std::uint64_t{std::numeric_limits<std::int64_t>::max()} + 1U,
        std::uint64_t{std::numeric_limits<std::int64_t>::max()} + 1U,
        std::uint64_t{std::numeric_limits<std::int64_t>::max()} + 1U
    };
    const std::size_t tokenIndices[]{0, 1, 2, 3, 4, 5, 7, 9};
    for (std::size_t i = 0; i < 8; ++i)
    {
        check(literalAs<cfront::IntegerLiteralValue>(
                  valid.tokens[tokenIndices[i]]).magnitude == expected[i],
              "integer magnitude boundary mismatch at index " +
                  std::to_string(i));
    }

    lexOne("9223372036854775809", TokenKind::INT_LITERAL,
           "E_LEX_INTEGER_OVERFLOW");
    lexOne("0x8000000000000001", TokenKind::INT_LITERAL,
           "E_LEX_INTEGER_OVERFLOW");
    lexOne("01000000000000000000001", TokenKind::INT_LITERAL,
           "E_LEX_INTEGER_OVERFLOW");
}

void testInvalidIntegers()
{
    lexOne("08", TokenKind::INT_LITERAL, "E_LEX_INVALID_NUMBER");
    lexOne("09", TokenKind::INT_LITERAL, "E_LEX_INVALID_NUMBER");
    lexOne("0789", TokenKind::INT_LITERAL, "E_LEX_INVALID_NUMBER");
    lexOne("0x", TokenKind::INT_LITERAL, "E_LEX_INVALID_NUMBER");
    lexOne("0xG", TokenKind::INT_LITERAL, "E_LEX_INVALID_NUMBER");
    lexOne("0x10G", TokenKind::INT_LITERAL, "E_LEX_INVALID_NUMBER");
    lexOne("123abc", TokenKind::INT_LITERAL, "E_LEX_INVALID_NUMBER");
}

void testFloatingLiterals()
{
    const LexResult result = Lexer(
        "1.0 1. 0.5 .5 1e3 1E+3 1.e-2 .5e2 0e999999 5e-324").tokenize();
    expectTokens(result, {
        {TokenKind::FLOAT_LITERAL, "1.0"},
        {TokenKind::FLOAT_LITERAL, "1."},
        {TokenKind::FLOAT_LITERAL, "0.5"},
        {TokenKind::FLOAT_LITERAL, ".5"},
        {TokenKind::FLOAT_LITERAL, "1e3"},
        {TokenKind::FLOAT_LITERAL, "1E+3"},
        {TokenKind::FLOAT_LITERAL, "1.e-2"},
        {TokenKind::FLOAT_LITERAL, ".5e2"},
        {TokenKind::FLOAT_LITERAL, "0e999999"},
        {TokenKind::FLOAT_LITERAL, "5e-324"}
    });
    const double expected[]{
        1.0, 1.0, 0.5, 0.5, 1000.0, 1000.0, 0.01, 50.0, 0.0,
        std::numeric_limits<double>::denorm_min()
    };
    for (std::size_t i = 0; i < 10; ++i)
    {
        const double actual = literalAs<double>(result.tokens[i]);
        const bool matches =
            i == 9 ? actual > 0.0 && actual == expected[i]
                   : std::fabs(actual - expected[i]) <= 1e-15;
        check(matches,
              "float value mismatch at index " + std::to_string(i));
    }
}

void testInvalidFloatingLiterals()
{
    lexOne("1e", TokenKind::FLOAT_LITERAL, "E_LEX_INVALID_FLOAT");
    lexOne("1e+", TokenKind::FLOAT_LITERAL, "E_LEX_INVALID_FLOAT");
    lexOne(".e2", TokenKind::FLOAT_LITERAL, "E_LEX_INVALID_FLOAT");
    lexOne("1.2e-", TokenKind::FLOAT_LITERAL, "E_LEX_INVALID_FLOAT");
    lexOne("1.2.3", TokenKind::FLOAT_LITERAL, "E_LEX_INVALID_FLOAT");
    lexOne("1e2x", TokenKind::FLOAT_LITERAL, "E_LEX_INVALID_FLOAT");
    lexOne("1.0f", TokenKind::FLOAT_LITERAL, "E_LEX_INVALID_FLOAT");
    lexOne("1e309", TokenKind::FLOAT_LITERAL, "E_LEX_FLOAT_OVERFLOW");
    lexOne("1e-4000", TokenKind::FLOAT_LITERAL, "E_LEX_FLOAT_UNDERFLOW");
    lexOne("1e-324", TokenKind::FLOAT_LITERAL, "E_LEX_FLOAT_UNDERFLOW");
    lexOne("0x1p2", TokenKind::INT_LITERAL, "E_LEX_INVALID_NUMBER");
}

void testCharacterLiterals()
{
    std::string source =
        "'a' '\\0' '\\n' '\\t' '\\r' '\\\\' '\\'' "
        "'\\x41' '\\xFF' '";
    source.push_back(static_cast<char>(0xC3));
    source.push_back(static_cast<char>(0xA9));
    source += "'";

    const LexResult result = Lexer(source).tokenize();
    expectTokens(result, {
        {TokenKind::CHAR_LITERAL, "'a'"},
        {TokenKind::CHAR_LITERAL, "'\\0'"},
        {TokenKind::CHAR_LITERAL, "'\\n'"},
        {TokenKind::CHAR_LITERAL, "'\\t'"},
        {TokenKind::CHAR_LITERAL, "'\\r'"},
        {TokenKind::CHAR_LITERAL, "'\\\\'"},
        {TokenKind::CHAR_LITERAL, "'\\''"},
        {TokenKind::CHAR_LITERAL, "'\\x41'"},
        {TokenKind::CHAR_LITERAL, "'\\xFF'"},
        {TokenKind::CHAR_LITERAL, source.substr(source.size() - 4)}
    });
    const std::uint8_t expected[]{'a', 0, '\n', '\t', '\r', '\\', '\'', 0x41, 0xFF, 0xE9};
    for (std::size_t i = 0; i < 10; ++i)
        check(literalAs<std::uint8_t>(result.tokens[i]) == expected[i],
              "character value mismatch at index " + std::to_string(i));
}

void testInvalidCharacterLiterals()
{
    lexOne("''", TokenKind::CHAR_LITERAL, "E_LEX_INVALID_CHAR_LITERAL");
    lexOne("'ab'", TokenKind::CHAR_LITERAL, "E_LEX_INVALID_CHAR_LITERAL");
    lexOne("'\\q'", TokenKind::CHAR_LITERAL, "E_LEX_INVALID_ESCAPE");
    lexOne("'\\x1'", TokenKind::CHAR_LITERAL, "E_LEX_INVALID_ESCAPE");
    lexOne("'\\xGG'", TokenKind::CHAR_LITERAL, "E_LEX_INVALID_ESCAPE");
    lexOne("'\\x414'", TokenKind::CHAR_LITERAL,
           "E_LEX_INVALID_CHAR_LITERAL");
    lexOne("'\\u1234'", TokenKind::CHAR_LITERAL, "E_LEX_INVALID_ESCAPE");
    lexOne("'a", TokenKind::CHAR_LITERAL, "E_LEX_UNTERMINATED_CHAR");
    lexOne("'a\n", TokenKind::CHAR_LITERAL, "E_LEX_UNTERMINATED_CHAR");
    const LexResult escapedNewline =
        Lexer("'\\\nnext").tokenize();
    check(escapedNewline.diagnostics.size() == 1 &&
              escapedNewline.diagnostics[0].code ==
                  "E_LEX_UNTERMINATED_CHAR",
          "escaped newline in a character literal must report one error");
    lexOne("'\xE2\x82\xAC'", TokenKind::CHAR_LITERAL,
           "E_LEX_INVALID_CHAR_LITERAL");
    lexOne("'\xE4\xB8\xAD'", TokenKind::CHAR_LITERAL,
           "E_LEX_INVALID_CHAR_LITERAL");
    lexOne("'\\x100'", TokenKind::CHAR_LITERAL,
           "E_LEX_INVALID_CHAR_LITERAL");

    std::string nulLiteral;
    nulLiteral.push_back('\'');
    nulLiteral.push_back('\0');
    nulLiteral.push_back('\'');
    lexOne(nulLiteral, TokenKind::CHAR_LITERAL, "E_LEX_INVALID_CHAR");
}

void testUnsupportedStrings()
{
    lexOne("\"abc\"", TokenKind::IDENTIFIER, "E_LEX_UNSUPPORTED_STRING");
    lexOne("\"a\\\"b\"", TokenKind::IDENTIFIER, "E_LEX_UNSUPPORTED_STRING");
    lexOne("\"unterminated", TokenKind::IDENTIFIER,
           "E_LEX_UNSUPPORTED_STRING");
}

void testOperatorsAndDelimiters()
{
    const LexResult result = Lexer(
        "+ - * / % = == != < <= > >= ! && || "
        "( ) { } [ ] ; ,").tokenize();
    expectTokens(result, {
        {TokenKind::PLUS, "+"},
        {TokenKind::MINUS, "-"},
        {TokenKind::STAR, "*"},
        {TokenKind::SLASH, "/"},
        {TokenKind::PERCENT, "%"},
        {TokenKind::ASSIGN, "="},
        {TokenKind::EQUAL, "=="},
        {TokenKind::NOT_EQUAL, "!="},
        {TokenKind::LESS, "<"},
        {TokenKind::LESS_EQUAL, "<="},
        {TokenKind::GREATER, ">"},
        {TokenKind::GREATER_EQUAL, ">="},
        {TokenKind::BANG, "!"},
        {TokenKind::LOGICAL_AND, "&&"},
        {TokenKind::LOGICAL_OR, "||"},
        {TokenKind::LEFT_PAREN, "("},
        {TokenKind::RIGHT_PAREN, ")"},
        {TokenKind::LEFT_BRACE, "{"},
        {TokenKind::RIGHT_BRACE, "}"},
        {TokenKind::LEFT_BRACKET, "["},
        {TokenKind::RIGHT_BRACKET, "]"},
        {TokenKind::SEMICOLON, ";"},
        {TokenKind::COMMA, ","}
    });
}

void testOperatorMaximalMunchAndUnsupportedOperators()
{
    const LexResult combined = Lexer("++ += << >>").tokenize();
    expectTokens(combined, {
        {TokenKind::PLUS, "+"},
        {TokenKind::PLUS, "+"},
        {TokenKind::PLUS, "+"},
        {TokenKind::ASSIGN, "="},
        {TokenKind::LESS, "<"},
        {TokenKind::LESS, "<"},
        {TokenKind::GREATER, ">"},
        {TokenKind::GREATER, ">"}
    });

    lexOne("&", TokenKind::LOGICAL_AND, "E_LEX_INVALID_CHAR");
    lexOne("|", TokenKind::LOGICAL_OR, "E_LEX_INVALID_CHAR");

    const LexResult mixed = Lexer("&& || & |").tokenize();
    check(mixed.tokens.size() == 3 &&
              mixed.tokens[0].kind == TokenKind::LOGICAL_AND &&
              mixed.tokens[1].kind == TokenKind::LOGICAL_OR &&
              mixed.tokens[2].kind == TokenKind::END_OF_FILE,
          "valid logical operators must survive standalone operator errors");
    check(mixed.diagnostics.size() == 2,
          "standalone '&' and '|' must each produce one diagnostic");
    expectOneDiagnostic(mixed, mixed.tokens[0], 0,
                        "E_LEX_INVALID_CHAR", 6, 7);
    expectOneDiagnostic(mixed, mixed.tokens[0], 1,
                        "E_LEX_INVALID_CHAR", 8, 9);

    const LexResult adjacency = Lexer("1+2 1e-2").tokenize();
    expectTokens(adjacency, {
        {TokenKind::INT_LITERAL, "1"},
        {TokenKind::PLUS, "+"},
        {TokenKind::INT_LITERAL, "2"},
        {TokenKind::FLOAT_LITERAL, "1e-2"}
    });
}

void testCommentsAndWhitespace()
{
    const std::string source =
        "int//line\n float/*block\ncomment*/char/**/void";
    const LexResult result = Lexer(source).tokenize();
    expectTokens(result, {
        {TokenKind::KW_INT, "int"},
        {TokenKind::KW_FLOAT, "float"},
        {TokenKind::KW_CHAR, "char"},
        {TokenKind::KW_VOID, "void"}
    });
    check(result.tokens[1].span.start.line == 2 &&
              result.tokens[1].span.start.column == 2,
          "float must begin at line 2 column 2");
    check(result.tokens[2].span.start.line == 3 &&
              result.tokens[2].span.start.column == 10,
          "char must begin at line 3 column 10");
    check(result.tokens[3].span.start.line == 3 &&
              result.tokens[3].span.start.column == 18,
          "void must begin at line 3 column 18");

    const LexResult emptyComments =
        Lexer("// one\n/**//***//* end */ \t\r\n\v\f").tokenize();
    expectTokens(emptyComments, {});
    check(emptyComments.tokens[0].span.start.line == 3 &&
              emptyComments.tokens[0].span.start.column == 3,
          "EOF position after trailing trivia is incorrect");
}

void testUnterminatedComment()
{
    const LexResult result = Lexer("/* never").tokenize();
    check(result.tokens.size() == 1 &&
              result.tokens[0].kind == TokenKind::END_OF_FILE,
          "unterminated comment must only leave EOF");
    check(result.diagnostics.size() == 1,
          "unterminated comment must produce one diagnostic");
    expectOneDiagnostic(result, result.tokens[0], 0,
                        "E_LEX_UNTERMINATED_COMMENT", 0, 8);

    const LexResult nestedMarker = Lexer("/* a /* b */ int").tokenize();
    expectTokens(nestedMarker, {{TokenKind::KW_INT, "int"}});
}

void testPositionsAndLineEndings()
{
    const LexResult single = Lexer("abc").tokenize();
    check(single.tokens[0].span.start.byteOffset == 0 &&
              single.tokens[0].span.start.line == 1 &&
              single.tokens[0].span.start.column == 1 &&
              single.tokens[0].span.end.byteOffset == 3 &&
              single.tokens[0].span.end.line == 1 &&
              single.tokens[0].span.end.column == 4,
          "basic token span is incorrect");

    const LexResult crlf = Lexer("int\r\nx").tokenize();
    check(crlf.tokens[1].kind == TokenKind::IDENTIFIER &&
              crlf.tokens[1].span.start.byteOffset == 5 &&
              crlf.tokens[1].span.start.line == 2 &&
              crlf.tokens[1].span.start.column == 1 &&
              crlf.tokens[1].span.end.byteOffset == 6 &&
              crlf.tokens[1].span.end.column == 2,
          "CRLF must count as one line ending");
    check(crlf.tokens[2].span.start.byteOffset == 6 &&
              crlf.tokens[2].span.start.line == 2 &&
              crlf.tokens[2].span.start.column == 2,
          "EOF position after CRLF is incorrect");

    const LexResult lf = Lexer("int\nx").tokenize();
    check(lf.tokens[1].span.start.byteOffset == 4 &&
              lf.tokens[1].span.start.line == 2 &&
              lf.tokens[1].span.start.column == 1,
          "LF position is incorrect");

    const LexResult tab = Lexer("\tint").tokenize();
    check(tab.tokens[0].span.start.byteOffset == 1 &&
              tab.tokens[0].span.start.column == 2 &&
              tab.tokens[0].span.end.column == 5,
          "tab must advance one column");
}

void testUtf8ColumnsAndOffsets()
{
    const std::string source = "\xCE\xB1 int";
    const LexResult result = Lexer(source).tokenize();
    check(result.diagnostics.size() == 1,
          "non-ASCII source character must produce one invalid-character diagnostic");
    check(result.diagnostics[0].code == "E_LEX_INVALID_CHAR",
          "wrong code for valid non-ASCII source character");
    check(result.diagnostics[0].span.start.byteOffset == 0 &&
              result.diagnostics[0].span.end.byteOffset == 2 &&
              result.diagnostics[0].span.start.line == 1 &&
              result.diagnostics[0].span.start.column == 1 &&
              result.diagnostics[0].span.end.column == 2,
          "UTF-8 diagnostic must span two bytes but one column");
    check(result.tokens.size() == 2 &&
              result.tokens[0].kind == TokenKind::KW_INT,
          "token after non-ASCII character was not recovered");
    const Token &token = result.tokens[0];
    check(token.span.start.byteOffset == 3 &&
              token.span.start.column == 3 &&
              token.span.end.byteOffset == 6 &&
              token.span.end.column == 6,
          "UTF-8 byte offset and character column disagree");

    const std::string euroChar = "'\xE2\x82\xAC'";
    const LexResult charResult = Lexer(euroChar).tokenize();
    check(charResult.diagnostics.size() == 1 &&
              charResult.diagnostics[0].code == "E_LEX_INVALID_CHAR_LITERAL",
          "character above 255 must be rejected");

    const std::string eAcute =
        "'\xC3\xA9'";
    const LexResult eAcuteResult = Lexer(eAcute).tokenize();
    check(!eAcuteResult.hasErrors() &&
              eAcuteResult.tokens.size() == 2 &&
              eAcuteResult.tokens[0].span.end.byteOffset == 4 &&
              eAcuteResult.tokens[0].span.end.column == 4,
          "valid UTF-8 character <= 255 must use byte length and one column");
    check(literalAs<std::uint8_t>(eAcuteResult.tokens[0]) == 0xE9,
          "UTF-8 character decoded value mismatch");
}

void testNulAndInvalidUtf8()
{
    const LexResult empty = Lexer("").tokenize();
    check(empty.tokens.size() == 1 &&
              empty.tokens[0].span.start.byteOffset == 0 &&
              empty.tokens[0].span.start.line == 1 &&
              empty.tokens[0].span.start.column == 1,
          "empty source EOF span is incorrect");

    const LexResult whitespace = Lexer(" \t\n").tokenize();
    check(whitespace.tokens.size() == 1 &&
              whitespace.tokens[0].span.start.byteOffset == 3 &&
              whitespace.tokens[0].span.start.line == 2 &&
              whitespace.tokens[0].span.start.column == 1,
          "whitespace-only EOF span is incorrect");

    const std::string nulCode("int\0x", 5);
    const LexResult nulResult = Lexer(nulCode).tokenize();
    check(nulResult.tokens.size() == 3 &&
              nulResult.tokens[0].kind == TokenKind::KW_INT &&
              nulResult.tokens[1].kind == TokenKind::IDENTIFIER &&
              nulResult.tokens[2].kind == TokenKind::END_OF_FILE,
          "embedded NUL must be diagnosed without terminating input");
    check(nulResult.diagnostics.size() == 1,
          "embedded NUL must produce exactly one diagnostic");
    expectOneDiagnostic(nulResult, nulResult.tokens[0], 0,
                        "E_LEX_INVALID_CHAR", 3, 4);
    check(nulResult.tokens[1].span.start.byteOffset == 4 &&
              nulResult.tokens[1].span.start.column == 5,
          "position after embedded NUL is incorrect");

    const std::string nulComment("//a\0b\nint", 9);
    const LexResult commentResult = Lexer(nulComment).tokenize();
    check(commentResult.tokens.size() == 2 &&
              commentResult.tokens[0].kind == TokenKind::KW_INT &&
              commentResult.diagnostics.size() == 1 &&
              commentResult.diagnostics[0].code == "E_LEX_INVALID_CHAR",
          "NUL inside a comment must be rejected while scanning continues");

    const std::string invalidUtf8("\xFFint", 4);
    const LexResult invalidResult = Lexer(invalidUtf8).tokenize();
    check(invalidResult.diagnostics.size() == 1 &&
              invalidResult.diagnostics[0].code == "E_LEX_INVALID_UTF8" &&
              invalidResult.diagnostics[0].span.start.byteOffset == 0 &&
              invalidResult.diagnostics[0].span.end.byteOffset == 1,
          "invalid UTF-8 must produce a byte-accurate diagnostic");
    check(invalidResult.tokens.size() == 2 &&
              invalidResult.tokens[0].kind == TokenKind::KW_INT &&
              invalidResult.tokens[0].span.start.byteOffset == 1 &&
              invalidResult.tokens[0].span.start.column == 2,
          "ASCII token after invalid UTF-8 must keep correct positions");
}

void testInvalidCharactersAndDiagnosticApi()
{
    lexOne("@", TokenKind::END_OF_FILE, "E_LEX_INVALID_CHAR");
    lexOne("`", TokenKind::END_OF_FILE, "E_LEX_INVALID_CHAR");
    lexOne(".", TokenKind::END_OF_FILE, "E_LEX_INVALID_CHAR");
    check(std::string(cfront::diagnosticSeverityName(
                  cfront::DiagnosticSeverity::Error)) == "error",
          "diagnostic severity name mismatch");
    check(std::string(cfront::tokenKindName(TokenKind::KW_RETURN)) == "KW_RETURN",
          "token kind name mismatch");
}

}

int main()
{
    struct TestCase
    {
        const char *name;
        void (*function)();
    };

    const TestCase tests[]{
        {"keywords and identifiers", testKeywordsAndIdentifiers},
        {"integer literals", testIntegerLiterals},
        {"integer magnitude boundaries", testIntegerMagnitudeBoundaries},
        {"invalid integers", testInvalidIntegers},
        {"floating literals", testFloatingLiterals},
        {"invalid floating literals", testInvalidFloatingLiterals},
        {"character literals", testCharacterLiterals},
        {"invalid character literals", testInvalidCharacterLiterals},
        {"unsupported strings", testUnsupportedStrings},
        {"operators and delimiters", testOperatorsAndDelimiters},
        {"maximal munch and unsupported operators",
         testOperatorMaximalMunchAndUnsupportedOperators},
        {"comments and whitespace", testCommentsAndWhitespace},
        {"unterminated comment", testUnterminatedComment},
        {"positions and line endings", testPositionsAndLineEndings},
        {"UTF-8 columns and offsets", testUtf8ColumnsAndOffsets},
        {"NUL and invalid UTF-8", testNulAndInvalidUtf8},
        {"invalid characters and diagnostic API",
         testInvalidCharactersAndDiagnosticApi}
    };

    int passed = 0;
    int failed = 0;
    for (const TestCase &test : tests)
    {
        try
        {
            test.function();
            ++passed;
            std::cout << "PASS cfront lexer: " << test.name << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront lexer: " << test.name
                      << ": " << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, " << passed
              << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
