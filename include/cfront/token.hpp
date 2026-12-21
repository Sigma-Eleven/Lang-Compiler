#pragma once

#include "cfront/source_location.hpp"

#include <cstdint>
#include <string>
#include <variant>

namespace cfront
{

enum class TokenKind
{
    END_OF_FILE,
    IDENTIFIER,
    INT_LITERAL,
    FLOAT_LITERAL,
    CHAR_LITERAL,

    KW_INT,
    KW_FLOAT,
    KW_CHAR,
    KW_VOID,
    KW_IF,
    KW_ELSE,
    KW_WHILE,
    KW_DO,
    KW_FOR,
    KW_BREAK,
    KW_CONTINUE,
    KW_RETURN,

    LEFT_PAREN,
    RIGHT_PAREN,
    LEFT_BRACE,
    RIGHT_BRACE,
    LEFT_BRACKET,
    RIGHT_BRACKET,
    SEMICOLON,
    COMMA,

    PLUS,
    MINUS,
    STAR,
    SLASH,
    PERCENT,
    ASSIGN,
    EQUAL,
    BANG,
    NOT_EQUAL,
    LESS,
    LESS_EQUAL,
    GREATER,
    GREATER_EQUAL,
    LOGICAL_AND,
    LOGICAL_OR
};

struct IntegerLiteralValue
{
    std::uint64_t magnitude = 0;
};

using LiteralValue = std::variant<
    std::monostate,
    IntegerLiteralValue,
    double,
    std::uint8_t>;

struct Token
{
    TokenKind kind = TokenKind::END_OF_FILE;
    std::string lexeme;
    LiteralValue literalValue;
    SourceSpan span;
};

const char *tokenKindName(TokenKind kind) noexcept;

}
