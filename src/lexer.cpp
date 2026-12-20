#include "lexer.h"
#include <cctype>
#include <iomanip>
#include <sstream>

namespace lang
{

Token::Token(TokenKind k, std::string t, int l, std::string m)
    : kind(k), text(std::move(t)), line(l), message(std::move(m)) {}

const char *tokenKindName(TokenKind kind)
{
    switch (kind)
    {
    case TokenKind::END: return "END";
    case TokenKind::IDENT: return "IDENT";
    case TokenKind::NUMBER: return "NUMBER";
    case TokenKind::STRING: return "STRING";
    case TokenKind::BOOL: return "BOOL";
    case TokenKind::KW_IF: return "KW_IF";
    case TokenKind::KW_ELIF: return "KW_ELIF";
    case TokenKind::KW_ELSE: return "KW_ELSE";
    case TokenKind::KW_FOR: return "KW_FOR";
    case TokenKind::KW_BREAK: return "KW_BREAK";
    case TokenKind::KW_CONTINUE: return "KW_CONTINUE";
    case TokenKind::KW_OBJ: return "KW_OBJ";
    case TokenKind::KW_NUM: return "KW_NUM";
    case TokenKind::KW_STR: return "KW_STR";
    case TokenKind::KW_BOOL: return "KW_BOOL";
    case TokenKind::KW_TRUE: return "KW_TRUE";
    case TokenKind::KW_FALSE: return "KW_FALSE";
    case TokenKind::LPAREN: return "LPAREN";
    case TokenKind::RPAREN: return "RPAREN";
    case TokenKind::LBRACE: return "LBRACE";
    case TokenKind::RBRACE: return "RBRACE";
    case TokenKind::COMMA: return "COMMA";
    case TokenKind::SEMI: return "SEMI";
    case TokenKind::DOT: return "DOT";
    case TokenKind::PLUS: return "PLUS";
    case TokenKind::MINUS: return "MINUS";
    case TokenKind::MUL: return "MUL";
    case TokenKind::DIV: return "DIV";
    case TokenKind::MOD: return "MOD";
    case TokenKind::EQ: return "EQ";
    case TokenKind::ASSIGN: return "ASSIGN";
    case TokenKind::NEQ: return "NEQ";
    case TokenKind::LT: return "LT";
    case TokenKind::GT: return "GT";
    case TokenKind::LE: return "LE";
    case TokenKind::GE: return "GE";
    case TokenKind::AND: return "AND";
    case TokenKind::OR: return "OR";
    case TokenKind::NOT: return "NOT";
    case TokenKind::UNKNOWN: return "UNKNOWN";
    }
    return "UNKNOWN";
}

namespace
{
bool isAlpha(char c)
{
    return std::isalpha(static_cast<unsigned char>(c)) != 0;
}

bool isAlnum(char c)
{
    return std::isalnum(static_cast<unsigned char>(c)) != 0;
}

bool isDigit(char c)
{
    return std::isdigit(static_cast<unsigned char>(c)) != 0;
}

std::string illegalCharacterMessage(char c)
{
    unsigned char value = static_cast<unsigned char>(c);
    std::ostringstream oss;
    oss << "illegal character ";
    if (std::isprint(value) != 0)
        oss << "'" << c << "'";
    else
        oss << "0x" << std::hex << std::uppercase << std::setw(2) << std::setfill('0')
            << static_cast<int>(value);
    return oss.str();
}
}

Lexer::Lexer(std::string s) : src(std::move(s)) {}

char Lexer::peek() const
{
    if (i < src.size())
        return src[i];
    return '\0';
}

char Lexer::get()
{
    if (i < src.size())
        return src[i++];
    return '\0';
}

void Lexer::skipWhitespace()
{
    while (true)
    {
        char c = peek();
        if (c == ' ' || c == '\t' || c == '\r')
        {
            get();
        }
        else if (c == '\n')
        {
            get();
            line++;
        }
        else if (c == '/' && i + 1 < src.size() && src[i + 1] == '/')
        {
            // 跳过注释
            while (peek() != '\n' && peek() != '\0')
                get();
        }
        else
        {
            break;
        }
    }
}

Token Lexer::nextToken()
{
    skipWhitespace();
    char c = peek();
    // 结束Token
    if (i >= src.size())
        return Token(TokenKind::END, "", line);

    // 单字符Token
    if (c == '(')
    {
        get();
        return Token(TokenKind::LPAREN, "(", line);
    }
    if (c == ')')
    {
        get();
        return Token(TokenKind::RPAREN, ")", line);
    }
    if (c == '{')
    {
        get();
        return Token(TokenKind::LBRACE, "{", line);
    }
    if (c == '}')
    {
        get();
        return Token(TokenKind::RBRACE, "}", line);
    }
    if (c == ',')
    {
        get();
        return Token(TokenKind::COMMA, ",", line);
    }
    if (c == ';')
    {
        get();
        return Token(TokenKind::SEMI, ";", line);
    }
    if (c == '.')
    {
        get();
        return Token(TokenKind::DOT, ".", line);
    }
    if (c == '+')
    {
        get();
        return Token(TokenKind::PLUS, "+", line);
    }
    if (c == '-')
    {
        get();
        return Token(TokenKind::MINUS, "-", line);
    }
    if (c == '*')
    {
        get();
        return Token(TokenKind::MUL, "*", line);
    }
    if (c == '/')
    {
        get();
        return Token(TokenKind::DIV, "/", line);
    }
    if (c == '%')
    {
        get();
        return Token(TokenKind::MOD, "%", line);
    }

    // 双字符Token
    if (c == '=')
    {
        get();
        if (peek() == '=')
        {
            get();
            return Token(TokenKind::EQ, "==", line);
        }
        return Token(TokenKind::ASSIGN, "=", line); // TODO 这里有赋值符号的token
    }
    if (c == '!')
    {
        get();
        if (peek() == '=')
        {
            get();
            return Token(TokenKind::NEQ, "!=", line);
        }
        return Token(TokenKind::NOT, "!", line);
    }
    if (c == '<')
    {
        get();
        if (peek() == '=')
        {
            get();
            return Token(TokenKind::LE, "<=", line);
        }
        return Token(TokenKind::LT, "<", line);
    }
    if (c == '>')
    {
        get();
        if (peek() == '=')
        {
            get();
            return Token(TokenKind::GE, ">=", line);
        }
        return Token(TokenKind::GT, ">", line);
    }
    if (c == '&' && i + 1 < src.size() && src[i + 1] == '&')
    {
        get();
        get();
        return Token(TokenKind::AND, "&&", line);
    }
    if (c == '|' && i + 1 < src.size() && src[i + 1] == '|')
    {
        get();
        get();
        return Token(TokenKind::OR, "||", line);
    }

    // 标识符或保留字
    if (isAlpha(c) || c == '_')
    {
        std::string s;
        while (isAlnum(peek()) || peek() == '_')
            s.push_back(get());

        // 检查保留字
        if (s == "if")
            return Token(TokenKind::KW_IF, s, line);
        if (s == "elif")
            return Token(TokenKind::KW_ELIF, s, line);
        if (s == "else")
            return Token(TokenKind::KW_ELSE, s, line);
        if (s == "for")
            return Token(TokenKind::KW_FOR, s, line);
        if (s == "obj")
            return Token(TokenKind::KW_OBJ, s, line);
        if (s == "num")
            return Token(TokenKind::KW_NUM, s, line);
        if (s == "str")
            return Token(TokenKind::KW_STR, s, line);
        if (s == "bool")
            return Token(TokenKind::KW_BOOL, s, line);
        if (s == "break")
            return Token(TokenKind::KW_BREAK, s, line);
        if (s == "continue")
            return Token(TokenKind::KW_CONTINUE, s, line);
        if (s == "true")
            return Token(TokenKind::KW_TRUE, s, line);
        if (s == "false")
            return Token(TokenKind::KW_FALSE, s, line);

        return Token(TokenKind::IDENT, s, line);
    }

    // Numbers
    if (isDigit(c))
    {
        std::string s;
        while (isDigit(peek()))
            s.push_back(get());

        // 检查是否有小数点
        if (peek() == '.')
        {
            // 先预览小数点后是否有数字
            size_t saved_pos = i;
            get(); // 消费小数点

            if (isDigit(peek()))
            {
                // 有效的小数, 添加小数点和小数部分
                s.push_back('.');
                while (isDigit(peek()))
                    s.push_back(get());
            }
            else
            {
                // 小数点后没有数字, 回退
                i = saved_pos;
            }
        }

        return Token(TokenKind::NUMBER, s, line);
    }

    // Strings
    if (c == '"')
    {
        int startLine = line;
        get(); // 消费 "
        std::string s;
        while (true)
        {
            if (i >= src.size())
                return Token(TokenKind::UNKNOWN, s, startLine, "unterminated string literal");

            char ch = get();
            if (ch == '\0')
                return Token(TokenKind::UNKNOWN, s, startLine,
                             illegalCharacterMessage(ch));
            if (ch == '"')
                break;
            if (ch == '\\')
            {
                if (i >= src.size())
                    return Token(TokenKind::UNKNOWN, s, startLine, "unterminated string literal");

                char nx = get();
                if (nx == '\0')
                    return Token(TokenKind::UNKNOWN, s, startLine,
                                 illegalCharacterMessage(nx));
                if (nx == 'n')
                    s.push_back('\n');
                else if (nx == 't')
                    s.push_back('\t');
                else if (nx == '\n')
                {
                    line++;
                    s.push_back('\n');
                }
                else if (nx == '"')
                    s.push_back('"');
                else if (nx == '\\')
                    s.push_back('\\');
                else
                    s.push_back(nx);
            }
            else
            {
                if (ch == '\n')
                    line++;
                s.push_back(ch);
            }
        }
        return Token(TokenKind::STRING, s, startLine);
    }

    // 未知Token
    get();
    return Token(TokenKind::UNKNOWN, std::string(1, c), line, illegalCharacterMessage(c));
}

}
