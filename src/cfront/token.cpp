#include "cfront/token.hpp"

namespace cfront
{

const char *tokenKindName(TokenKind kind) noexcept
{
    switch (kind)
    {
    case TokenKind::END_OF_FILE: return "END_OF_FILE";
    case TokenKind::IDENTIFIER: return "IDENTIFIER";
    case TokenKind::INT_LITERAL: return "INT_LITERAL";
    case TokenKind::FLOAT_LITERAL: return "FLOAT_LITERAL";
    case TokenKind::CHAR_LITERAL: return "CHAR_LITERAL";
    case TokenKind::KW_INT: return "KW_INT";
    case TokenKind::KW_FLOAT: return "KW_FLOAT";
    case TokenKind::KW_CHAR: return "KW_CHAR";
    case TokenKind::KW_VOID: return "KW_VOID";
    case TokenKind::KW_IF: return "KW_IF";
    case TokenKind::KW_ELSE: return "KW_ELSE";
    case TokenKind::KW_WHILE: return "KW_WHILE";
    case TokenKind::KW_DO: return "KW_DO";
    case TokenKind::KW_FOR: return "KW_FOR";
    case TokenKind::KW_BREAK: return "KW_BREAK";
    case TokenKind::KW_CONTINUE: return "KW_CONTINUE";
    case TokenKind::KW_RETURN: return "KW_RETURN";
    case TokenKind::LEFT_PAREN: return "LEFT_PAREN";
    case TokenKind::RIGHT_PAREN: return "RIGHT_PAREN";
    case TokenKind::LEFT_BRACE: return "LEFT_BRACE";
    case TokenKind::RIGHT_BRACE: return "RIGHT_BRACE";
    case TokenKind::LEFT_BRACKET: return "LEFT_BRACKET";
    case TokenKind::RIGHT_BRACKET: return "RIGHT_BRACKET";
    case TokenKind::SEMICOLON: return "SEMICOLON";
    case TokenKind::COMMA: return "COMMA";
    case TokenKind::PLUS: return "PLUS";
    case TokenKind::MINUS: return "MINUS";
    case TokenKind::STAR: return "STAR";
    case TokenKind::SLASH: return "SLASH";
    case TokenKind::PERCENT: return "PERCENT";
    case TokenKind::ASSIGN: return "ASSIGN";
    case TokenKind::EQUAL: return "EQUAL";
    case TokenKind::BANG: return "BANG";
    case TokenKind::NOT_EQUAL: return "NOT_EQUAL";
    case TokenKind::LESS: return "LESS";
    case TokenKind::LESS_EQUAL: return "LESS_EQUAL";
    case TokenKind::GREATER: return "GREATER";
    case TokenKind::GREATER_EQUAL: return "GREATER_EQUAL";
    case TokenKind::LOGICAL_AND: return "LOGICAL_AND";
    case TokenKind::LOGICAL_OR: return "LOGICAL_OR";
    }
    return "UNKNOWN";
}

}
