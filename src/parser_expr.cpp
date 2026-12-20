#include "parser.h"
#include <cmath>
#include <cstdlib>
#include <limits>

namespace lang
{

namespace
{
double parseFloatingLiteral(const std::string &text, int line)
{
    const char *begin = text.c_str();
    char *end = nullptr;
    double value = std::strtod(begin, &end);
    bool hasNonZeroDigit = text.find_first_not_of("0.") != std::string::npos;

    if (end != begin + text.size() || !std::isfinite(value) ||
        (value == 0.0 && hasNonZeroDigit))
    {
        throw std::runtime_error("Parse error (line " + std::to_string(line) +
                                 "): floating-point literal out of range: " + text);
    }
    return value;
}
}

ExprPtr Parser::parseExpr()
{
    return parseLogicalOr();
}

ExprPtr Parser::parseLogicalOr()
{
    auto left = parseLogicalAnd();
    
    while (cur.kind == TokenKind::OR)
    {
        std::string op = cur.text;
        int line = cur.line;
        consume();
        auto right = parseLogicalAnd();
        left = std::make_unique<BinaryExpr>(std::move(left), op, std::move(right), line);
    }
    
    return left;
}

ExprPtr Parser::parseLogicalAnd()
{
    auto left = parseEquality();
    
    while (cur.kind == TokenKind::AND)
    {
        std::string op = cur.text;
        int line = cur.line;
        consume();
        auto right = parseEquality();
        left = std::make_unique<BinaryExpr>(std::move(left), op, std::move(right), line);
    }
    
    return left;
}

ExprPtr Parser::parseEquality()
{
    auto left = parseComparison();
    
    while (cur.kind == TokenKind::EQ || cur.kind == TokenKind::NEQ)
    {
        std::string op = cur.text;
        int line = cur.line;
        consume();
        auto right = parseComparison();
        left = std::make_unique<BinaryExpr>(std::move(left), op, std::move(right), line);
    }
    
    return left;
}

ExprPtr Parser::parseComparison()
{
    auto left = parseAddition();
    
    while (cur.kind == TokenKind::LT || cur.kind == TokenKind::GT || 
           cur.kind == TokenKind::LE || cur.kind == TokenKind::GE)
    {
        std::string op = cur.text;
        int line = cur.line;
        consume();
        auto right = parseAddition();
        left = std::make_unique<BinaryExpr>(std::move(left), op, std::move(right), line);
    }
    
    return left;
}

ExprPtr Parser::parseAddition()
{
    auto left = parseMultiplication();
    
    while (cur.kind == TokenKind::PLUS || cur.kind == TokenKind::MINUS)
    {
        std::string op = cur.text;
        int line = cur.line;
        consume();
        auto right = parseMultiplication();
        left = std::make_unique<BinaryExpr>(std::move(left), op, std::move(right), line);
    }
    
    return left;
}

ExprPtr Parser::parseMultiplication()
{
    auto left = parseUnary();
    
    while (cur.kind == TokenKind::MUL || cur.kind == TokenKind::DIV || cur.kind == TokenKind::MOD)
    {
        std::string op = cur.text;
        int line = cur.line;
        consume();
        auto right = parseUnary();
        left = std::make_unique<BinaryExpr>(std::move(left), op, std::move(right), line);
    }
    
    return left;
}

ExprPtr Parser::parseUnary()
{
    if (cur.kind == TokenKind::MINUS)
    {
        int line = cur.line;
        consume();
        if (cur.kind == TokenKind::NUMBER &&
            cur.text.find('.') == std::string::npos)
        {
            std::string magnitude = cur.text;
            size_t firstNonZero = magnitude.find_first_not_of('0');
            magnitude = (firstNonZero == std::string::npos)
                            ? "0"
                            : magnitude.substr(firstNonZero);
            if (magnitude == "9223372036854775808")
            {
                consume();
                return parseCall(std::make_unique<LiteralExpr>(
                    std::numeric_limits<ll>::min(), line));
            }
        }
        auto right = parseUnary();
        return std::make_unique<UnaryExpr>("-", std::move(right), line);
    }
    if (cur.kind == TokenKind::NOT)
    {
        std::string op = cur.text;
        int line = cur.line;
        consume();
        auto right = parseUnary();
        return std::make_unique<UnaryExpr>(op, std::move(right), line);
    }
    
    return parsePrimary();
}

ExprPtr Parser::parsePrimary()
{
    int line = cur.line;
    
    // Numbers (integers and floating point)
    if (cur.kind == TokenKind::NUMBER)
    {
        std::string text = cur.text;
        consume();
        
        ExprPtr expr;
        // 检查是否包含小数点来判断是整数还是浮点数
        if (text.find('.') != std::string::npos)
        {
            double value = parseFloatingLiteral(text, line);
            expr = std::make_unique<LiteralExpr>(value, line);
        }
        else
        {
            try
            {
                ll value = std::stoll(text);
                expr = std::make_unique<LiteralExpr>(value, line);
            }
            catch (const std::exception &)
            {
                throw std::runtime_error("Parse error (line " + std::to_string(line) +
                                         "): integer literal out of range: " + text);
            }
        }
        
        return parseCall(std::move(expr));
    }
    
    // Strings
    if (cur.kind == TokenKind::STRING)
    {
        std::string value = cur.text;
        consume();
        auto expr = std::make_unique<LiteralExpr>(value, line);
        return parseCall(std::move(expr));
    }
    
    // Boolean literals
    if (cur.kind == TokenKind::KW_TRUE)
    {
        consume();
        auto expr = std::make_unique<LiteralExpr>(true, line);
        return parseCall(std::move(expr));
    }
    
    if (cur.kind == TokenKind::KW_FALSE)
    {
        consume();
        auto expr = std::make_unique<LiteralExpr>(false, line);
        return parseCall(std::move(expr));
    }
    
    // Identifiers
    if (cur.kind == TokenKind::IDENT)
    {
        std::string name = cur.text;
        consume();
        auto expr = std::make_unique<IdentExpr>(name, line);
        return parseCall(std::move(expr));
    }
    
    // Parenthesized expressions
    if (cur.kind == TokenKind::LPAREN)
    {
        consume(); // consume '('
        auto expr = parseExpr();
        expect(TokenKind::RPAREN, "Expected ')'");
        return parseCall(std::move(expr));
    }
    
    error("Expected expression");
}

ExprPtr Parser::parseCall(ExprPtr callee)
{
    while (true)
    {
        if (cur.kind == TokenKind::LPAREN)
        {
            // Function call
            int line = cur.line;
            consume(); // consume '('
            
            std::vector<ExprPtr> args;
            if (cur.kind != TokenKind::RPAREN)
            {
                args.push_back(parseExpr());
                while (match(TokenKind::COMMA))
                {
                    args.push_back(parseExpr());
                }
            }
            
            expect(TokenKind::RPAREN, "Expected ')' after arguments");
            callee = std::make_unique<CallExpr>(std::move(callee), std::move(args), line);
        }
        else if (cur.kind == TokenKind::DOT)
        {
            // Member access
            int line = cur.line;
            consume(); // consume '.'
            
            if (cur.kind != TokenKind::IDENT)
                error("Expected member name after '.'");
            
            std::string member = cur.text;
            consume();
            
            callee = std::make_unique<AccessExpr>(std::move(callee), member, line);
        }
        else
        {
            break;
        }
    }
    
    return callee;
}

}
