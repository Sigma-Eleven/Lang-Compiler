#include "cfront/parser.hpp"

#include "cfront/lexer.hpp"

#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace cfront
{

namespace
{

bool isTypeSpecifierToken(TokenKind kind)
{
    return kind == TokenKind::KW_INT ||
           kind == TokenKind::KW_FLOAT ||
           kind == TokenKind::KW_CHAR ||
           kind == TokenKind::KW_VOID;
}

bool isScalarTypeToken(TokenKind kind)
{
    return kind == TokenKind::KW_INT ||
           kind == TokenKind::KW_FLOAT ||
           kind == TokenKind::KW_CHAR;
}

bool isExpressionStart(TokenKind kind)
{
    return kind == TokenKind::IDENTIFIER ||
           kind == TokenKind::INT_LITERAL ||
           kind == TokenKind::FLOAT_LITERAL ||
           kind == TokenKind::CHAR_LITERAL ||
           kind == TokenKind::LEFT_PAREN ||
           kind == TokenKind::PLUS ||
           kind == TokenKind::MINUS ||
           kind == TokenKind::BANG;
}

TypeSpecifierKind typeKindFromToken(TokenKind kind)
{
    switch (kind)
    {
    case TokenKind::KW_INT:
        return TypeSpecifierKind::INT;
    case TokenKind::KW_FLOAT:
        return TypeSpecifierKind::FLOAT;
    case TokenKind::KW_CHAR:
        return TypeSpecifierKind::CHAR;
    case TokenKind::KW_VOID:
        return TypeSpecifierKind::VOID;
    default:
        return TypeSpecifierKind::INT;
    }
}

SourceSpan joinedSpan(const SourceSpan &first, const SourceSpan &second)
{
    return {first.start, second.end};
}

SourceSpan spanTo(const SourcePosition &start, const SourcePosition &end)
{
    return {start, end};
}

constexpr std::size_t kMaxExpressionNestingDepth = 96;
constexpr std::size_t kMaxStatementNestingDepth = 512;

class NestingGuard
{
public:
    NestingGuard(std::size_t &depth, std::size_t limit) noexcept
        : depth_(depth)
    {
        if (depth_ < limit)
        {
            ++depth_;
            entered_ = true;
        }
    }

    ~NestingGuard()
    {
        if (entered_)
            --depth_;
    }

    NestingGuard(const NestingGuard &) = delete;
    NestingGuard &operator=(const NestingGuard &) = delete;

    bool entered() const noexcept { return entered_; }

private:
    std::size_t &depth_;
    bool entered_ = false;
};

class ParserImpl
{
public:
    ParserImpl(const std::vector<Token> &tokens, DiagnosticList &diagnostics)
        : tokens_(tokens), diagnostics_(diagnostics)
    {
    }

    std::unique_ptr<TranslationUnit> parse()
    {
        auto unit = std::make_unique<TranslationUnit>(peek().span);
        while (!check(TokenKind::END_OF_FILE))
        {
            const std::size_t before = current_;
            DeclarationPtr declaration = parseExternalDeclaration();
            if (declaration)
                unit->declarations.push_back(std::move(declaration));

            if (current_ == before)
            {
                if (!check(TokenKind::END_OF_FILE))
                    advance();
                synchronizeTopLevel();
            }
        }

        if (!unit->declarations.empty())
        {
            unit->span = spanTo(unit->declarations.front()->span.start,
                                unit->declarations.back()->span.end);
        }
        else
        {
            unit->span = peek().span;
        }
        return unit;
    }

private:
    const std::vector<Token> &tokens_;
    DiagnosticList &diagnostics_;
    std::size_t current_ = 0;
    std::size_t expressionDepth_ = 0;
    std::size_t statementDepth_ = 0;
    bool depthLimitAborted_ = false;

    const Token &peek(std::size_t ahead = 0) const
    {
        const std::size_t index = current_ + ahead;
        if (index >= tokens_.size())
            return tokens_.back();
        return tokens_[index];
    }

    bool check(TokenKind kind) const
    {
        return peek().kind == kind;
    }

    const Token &advance()
    {
        const std::size_t index = current_;
        if (current_ + 1 < tokens_.size())
            ++current_;
        return tokens_[index];
    }

    bool match(TokenKind kind)
    {
        if (!check(kind))
            return false;
        advance();
        return true;
    }

    void report(const char *code, std::string message, const SourceSpan &span)
    {
        if (depthLimitAborted_)
            return;
        if (std::string_view(code) == "E_PARSE_UNEXPECTED_EOF")
        {
            for (const Diagnostic &diagnostic : diagnostics_)
            {
                if (diagnostic.code == code &&
                    diagnostic.message == message &&
                    diagnostic.span.start.byteOffset ==
                        span.start.byteOffset &&
                    diagnostic.span.end.byteOffset == span.end.byteOffset)
                {
                    return;
                }
            }
        }
        diagnostics_.push_back(
            {code, std::move(message), span, DiagnosticSeverity::Error});
    }

    bool expect(TokenKind kind, const std::string &description)
    {
        if (depthLimitAborted_)
            return false;
        if (check(kind))
        {
            advance();
            return true;
        }

        if (check(TokenKind::END_OF_FILE))
        {
            report("E_PARSE_UNEXPECTED_EOF",
                   "unexpected end of file; expected " + description,
                   peek().span);
        }
        else
        {
            report("E_PARSE_EXPECTED_TOKEN",
                   "expected " + description + " but found '" +
                       peek().lexeme + "'",
                   peek().span);
        }
        return false;
    }

    void abortAfterStatementDepthLimit()
    {
        depthLimitAborted_ = true;
        if (!tokens_.empty())
            current_ = tokens_.size() - 1;
    }

    TypeSpecifier parseTypeSpecifier()
    {
        const Token &token = advance();
        return {typeKindFromToken(token.kind), token.span};
    }

    void synchronizeTopLevel()
    {
        while (!check(TokenKind::END_OF_FILE))
        {
            if (check(TokenKind::SEMICOLON))
            {
                advance();
                return;
            }
            if (isTypeSpecifierToken(peek().kind))
                return;
            advance();
        }
    }

    void synchronizeStatement()
    {
        while (!check(TokenKind::END_OF_FILE) &&
               !check(TokenKind::RIGHT_BRACE))
        {
            if (check(TokenKind::SEMICOLON))
            {
                advance();
                return;
            }
            advance();
        }
    }

    void recoverToParameterClose()
    {
        while (!check(TokenKind::END_OF_FILE) &&
               !check(TokenKind::RIGHT_PAREN) &&
               !check(TokenKind::LEFT_BRACE) &&
               !check(TokenKind::SEMICOLON))
        {
            advance();
        }
        (void)match(TokenKind::RIGHT_PAREN);
    }

    void recoverToCallClose()
    {
        while (!check(TokenKind::END_OF_FILE) &&
               !check(TokenKind::RIGHT_PAREN) &&
               !check(TokenKind::SEMICOLON) &&
               !check(TokenKind::RIGHT_BRACE) &&
               !check(TokenKind::LEFT_BRACE))
        {
            advance();
        }
        (void)match(TokenKind::RIGHT_PAREN);
    }

    void skipArraySuffix()
    {
        if (!check(TokenKind::LEFT_BRACKET))
            return;

        int depth = 0;
        while (!check(TokenKind::END_OF_FILE))
        {
            if (check(TokenKind::LEFT_BRACKET))
                ++depth;
            else if (check(TokenKind::RIGHT_BRACKET))
            {
                --depth;
                advance();
                if (depth == 0)
                    break;
                continue;
            }
            if (depth == 0 &&
                (check(TokenKind::SEMICOLON) || check(TokenKind::RIGHT_BRACE)))
                break;
            advance();
        }
    }

    void skipArrayInitializer()
    {
        int parenDepth = 0;
        int bracketDepth = 0;
        int braceDepth = 0;
        while (!check(TokenKind::END_OF_FILE))
        {
            if (check(TokenKind::SEMICOLON) &&
                parenDepth == 0 && bracketDepth == 0 && braceDepth == 0)
            {
                return;
            }
            if (check(TokenKind::RIGHT_BRACE) &&
                parenDepth == 0 && bracketDepth == 0 && braceDepth == 0)
            {
                return;
            }

            if (check(TokenKind::LEFT_PAREN))
                ++parenDepth;
            else if (check(TokenKind::RIGHT_PAREN) && parenDepth > 0)
                --parenDepth;
            else if (check(TokenKind::LEFT_BRACKET))
                ++bracketDepth;
            else if (check(TokenKind::RIGHT_BRACKET) && bracketDepth > 0)
                --bracketDepth;
            else if (check(TokenKind::LEFT_BRACE))
                ++braceDepth;
            else if (check(TokenKind::RIGHT_BRACE) && braceDepth > 0)
                --braceDepth;
            advance();
        }
    }

    std::unique_ptr<ArrayDeclarator> parseArrayDeclarator()
    {
        const Token leftBracket = advance();
        ExpressionPtr length;
        SourceSpan rightBracketSpan = peek().span;
        SourcePosition end = leftBracket.span.end;

        if (check(TokenKind::RIGHT_BRACKET))
        {
            report("E_PARSE_ARRAY_LENGTH_MISSING",
                   "array length expression is missing",
                   peek().span);
            const Token rightBracket = advance();
            rightBracketSpan = rightBracket.span;
            end = rightBracket.span.end;
            length = std::make_unique<ErrorExpression>(
                spanTo(leftBracket.span.end, rightBracket.span.start));
        }
        else if (!isExpressionStart(peek().kind))
        {
            report("E_PARSE_ARRAY_LENGTH_MISSING",
                   "array length expression is missing",
                   peek().span);
            rightBracketSpan = peek().span;
            length = std::make_unique<ErrorExpression>(peek().span);
            if (check(TokenKind::RIGHT_BRACKET))
            {
                const Token rightBracket = advance();
                rightBracketSpan = rightBracket.span;
                end = rightBracket.span.end;
            }
            else
            {
                report("E_PARSE_ARRAY_CLOSE_EXPECTED",
                       "expected ']' after array length expression",
                       peek().span);
                end = length->span.end;
            }
        }
        else
        {
            length = parseExpression();
            end = length->span.end;
            if (check(TokenKind::RIGHT_BRACKET))
            {
                const Token rightBracket = advance();
                rightBracketSpan = rightBracket.span;
                end = rightBracket.span.end;
            }
            else
            {
                rightBracketSpan = peek().span;
                report("E_PARSE_ARRAY_CLOSE_EXPECTED",
                       "expected ']' after array length expression",
                       peek().span);
            }
        }

        return std::make_unique<ArrayDeclarator>(
            std::move(length), leftBracket.span, rightBracketSpan,
            spanTo(leftBracket.span.start, end));
    }

    DeclarationPtr parseExternalDeclaration()
    {
        if (!isTypeSpecifierToken(peek().kind))
        {
            report("E_PARSE_INVALID_TOP_LEVEL",
                   "expected a type specifier at translation-unit scope",
                   peek().span);
            synchronizeTopLevel();
            return nullptr;
        }

        const TypeSpecifier returnType = parseTypeSpecifier();
        if (!check(TokenKind::IDENTIFIER))
        {
            if (check(TokenKind::STAR))
            {
                report("E_PARSE_POINTER_NOT_SUPPORTED",
                       "pointer declarations are not supported",
                       peek().span);
            }
            else
            {
                report("E_PARSE_EXPECTED_IDENTIFIER",
                       "expected identifier after type specifier",
                       peek().span);
            }
            synchronizeTopLevel();
            return nullptr;
        }

        const Token name = advance();
        if (check(TokenKind::LEFT_PAREN))
        {
            FunctionSignature signature;
            signature.returnType = returnType;
            signature.name = name.lexeme;
            signature.nameSpan = name.span;

            (void)advance();
            parseParameterList(signature);

            if (check(TokenKind::LEFT_BRACKET))
            {
                report("E_PARSE_ARRAY_RETURN_NOT_SUPPORTED",
                       "array return declarations are not supported",
                       peek().span);
                while (check(TokenKind::LEFT_BRACKET))
                    skipArraySuffix();
            }

            if (check(TokenKind::LEFT_BRACE))
            {
                std::unique_ptr<BlockStatement> body = parseBlock();
                const SourceSpan span =
                    spanTo(returnType.span.start, body->span.end);
                return std::make_unique<FunctionDefinition>(
                    std::move(signature), std::move(body), span);
            }
            if (check(TokenKind::SEMICOLON))
            {
                const Token semicolon = advance();
                return std::make_unique<FunctionDeclaration>(
                    std::move(signature),
                    spanTo(returnType.span.start, semicolon.span.end));
            }

            if (!check(TokenKind::END_OF_FILE))
            {
                report("E_PARSE_EXPECTED_TOKEN",
                       "expected function body or ';' after parameter list",
                       peek().span);
            }
            const SourcePosition end =
                signature.parameters.empty()
                    ? signature.nameSpan.end
                    : signature.parameters.back()->span.end;
            auto declaration = std::make_unique<FunctionDeclaration>(
                std::move(signature), spanTo(returnType.span.start, end));
            synchronizeTopLevel();
            return declaration;
        }

        return parseVariableDeclarationAfterName(
            returnType, name, true, false, true);
    }

    void parseParameterList(FunctionSignature &signature)
    {
        if (match(TokenKind::RIGHT_PAREN))
            return;

        if (check(TokenKind::KW_VOID) &&
            peek(1).kind == TokenKind::RIGHT_PAREN)
        {
            advance();
            advance();
            signature.hasExplicitVoidParameter = true;
            return;
        }

        while (!check(TokenKind::END_OF_FILE))
        {
            if (!isTypeSpecifierToken(peek().kind))
            {
                report("E_PARSE_INVALID_PARAMETER",
                       "expected a parameter type",
                       peek().span);
                recoverToParameterClose();
                return;
            }

            if (check(TokenKind::KW_VOID))
            {
                report("E_PARSE_INVALID_PARAMETER",
                       "'void' must be the sole item in a parameter list",
                       peek().span);
                recoverToParameterClose();
                return;
            }

            const TypeSpecifier type = parseTypeSpecifier();
            if (!check(TokenKind::IDENTIFIER))
            {
                report("E_PARSE_INVALID_PARAMETER",
                       "expected parameter name",
                       peek().span);
                if (!check(TokenKind::RIGHT_PAREN))
                    recoverToParameterClose();
                else
                    advance();
                return;
            }

            const Token name = advance();
            if (check(TokenKind::LEFT_BRACKET))
            {
                report("E_PARSE_ARRAY_PARAMETER_NOT_SUPPORTED",
                       "array parameters are not supported",
                       peek().span);
                while (check(TokenKind::LEFT_BRACKET))
                    skipArraySuffix();
            }
            signature.parameters.push_back(
                std::make_unique<ParameterDeclaration>(
                    type, name.lexeme, name.span,
                    spanTo(type.span.start, name.span.end)));

            if (!match(TokenKind::COMMA))
                break;

            if (check(TokenKind::RIGHT_PAREN))
            {
                report("E_PARSE_INVALID_PARAMETER",
                       "expected a parameter after ','",
                       peek().span);
                advance();
                return;
            }
        }

        if (!match(TokenKind::RIGHT_PAREN))
        {
            if (check(TokenKind::END_OF_FILE))
            {
                report("E_PARSE_UNEXPECTED_EOF",
                       "unexpected end of file; expected ')' after parameter list",
                       peek().span);
            }
            else
            {
                report("E_PARSE_EXPECTED_TOKEN",
                       "expected ')' after parameter list",
                       peek().span);
            }
            recoverToParameterClose();
        }
    }

    std::unique_ptr<VariableDeclaration> parseVariableDeclarationAfterName(
        TypeSpecifier type, const Token &name,
        bool consumeSemicolon, bool requireInitializer,
        bool topLevel)
    {
        std::unique_ptr<ArrayDeclarator> array;
        ExpressionPtr initializer;
        SourcePosition end = name.span.end;

        if (check(TokenKind::LEFT_BRACKET))
        {
            array = parseArrayDeclarator();
            end = array->span.end;

            if (check(TokenKind::LEFT_BRACKET))
            {
                report("E_PARSE_ARRAY_MULTIDIMENSIONAL",
                       "multidimensional arrays are not supported",
                       peek().span);
                while (check(TokenKind::LEFT_BRACKET))
                    skipArraySuffix();
                end = peek().span.start;
            }

            if (check(TokenKind::ASSIGN))
            {
                const Token assign = advance();
                report("E_PARSE_ARRAY_INITIALIZER_NOT_SUPPORTED",
                       "array declarations cannot have initializers",
                       assign.span);
                skipArrayInitializer();
                end = peek().span.start;
            }
        }
        else
        {
            if (match(TokenKind::ASSIGN))
            {
                initializer = parseExpression();
                end = initializer->span.end;
            }
            else if (requireInitializer)
            {
                report("E_PARSE_FOR_DECLARATION_INITIALIZER",
                       "for-loop declaration requires an initializer",
                       peek().span);
            }
        }

        if (consumeSemicolon)
        {
            if (check(TokenKind::SEMICOLON))
                end = advance().span.end;
            else
            {
                expect(TokenKind::SEMICOLON, "';' after declaration");
                if (topLevel)
                    synchronizeTopLevel();
            }
        }

        return std::make_unique<VariableDeclaration>(
            type, name.lexeme, name.span, std::move(initializer),
            spanTo(type.span.start, end), std::move(array));
    }

    std::unique_ptr<BlockStatement> parseBlock()
    {
        const SourcePosition start = peek().span.start;
        if (!expect(TokenKind::LEFT_BRACE, "'{' to start block"))
        {
            return std::make_unique<BlockStatement>(
                std::vector<StatementPtr>{}, spanTo(start, peek().span.end));
        }

        std::vector<StatementPtr> statements;
        while (!check(TokenKind::RIGHT_BRACE) &&
               !check(TokenKind::END_OF_FILE))
        {
            const std::size_t before = current_;
            if (isTypeSpecifierToken(peek().kind))
            {
                const TypeSpecifier type = parseTypeSpecifier();
                if (!check(TokenKind::IDENTIFIER))
                {
                    if (check(TokenKind::STAR))
                    {
                        report("E_PARSE_POINTER_NOT_SUPPORTED",
                               "pointer declarations are not supported",
                               peek().span);
                    }
                    else
                    {
                        report("E_PARSE_EXPECTED_IDENTIFIER",
                               "expected identifier after type specifier",
                               peek().span);
                    }
                    synchronizeStatement();
                    continue;
                }
                const Token name = advance();
                auto declaration = parseVariableDeclarationAfterName(
                    type, name, true, false, false);
                if (declaration)
                {
                    const SourceSpan span = declaration->span;
                    auto statement =
                        std::make_unique<VariableDeclarationStatement>(
                            std::move(declaration), span);
                    statements.push_back(std::move(statement));
                }
            }
            else
            {
                StatementPtr statement = parseStatement();
                if (statement)
                    statements.push_back(std::move(statement));
            }

            if (current_ == before)
            {
                if (!check(TokenKind::END_OF_FILE) &&
                    !check(TokenKind::RIGHT_BRACE))
                    advance();
                synchronizeStatement();
            }
        }

        SourcePosition end = peek().span.start;
        if (check(TokenKind::RIGHT_BRACE))
        {
            end = advance().span.end;
        }
        else
        {
            expect(TokenKind::RIGHT_BRACE, "'}' to close block");
            end = peek().span.start;
        }
        return std::make_unique<BlockStatement>(
            std::move(statements), spanTo(start, end));
    }

    StatementPtr parseStatement()
    {
        NestingGuard guard(
            statementDepth_, kMaxStatementNestingDepth);
        if (!guard.entered())
        {
            report("E_PARSE_NESTING_LIMIT",
                   "maximum statement nesting depth exceeded",
                   peek().span);
            abortAfterStatementDepthLimit();
            return nullptr;
        }

        if (check(TokenKind::LEFT_BRACE))
            return parseBlock();
        if (check(TokenKind::KW_IF))
            return parseIf();
        if (check(TokenKind::KW_WHILE))
            return parseWhile();
        if (check(TokenKind::KW_DO))
            return parseDoWhile();
        if (check(TokenKind::KW_FOR))
            return parseFor();
        if (check(TokenKind::SEMICOLON))
        {
            const Token semicolon = advance();
            return std::make_unique<EmptyStatement>(semicolon.span);
        }
        if (check(TokenKind::KW_BREAK))
            return parseBreak();
        if (check(TokenKind::KW_CONTINUE))
            return parseContinue();
        if (check(TokenKind::KW_RETURN))
            return parseReturn();
        if (isExpressionStart(peek().kind))
            return parseExpressionStatement();

        report("E_PARSE_INVALID_STATEMENT",
               "expected a statement",
               peek().span);
        synchronizeStatement();
        return nullptr;
    }

    StatementPtr parseIf()
    {
        const Token keyword = advance();
        (void)expect(TokenKind::LEFT_PAREN, "'(' after 'if'");

        ExpressionPtr condition = parseExpression();
        (void)expect(TokenKind::RIGHT_PAREN, "')' after if condition");
        StatementPtr thenBranch = parseStatement();
        StatementPtr elseBranch;
        if (match(TokenKind::KW_ELSE))
            elseBranch = parseStatement();

        const SourcePosition end =
            elseBranch ? elseBranch->span.end
                       : (thenBranch ? thenBranch->span.end
                                     : condition->span.end);
        return std::make_unique<IfStatement>(
            std::move(condition), std::move(thenBranch),
            std::move(elseBranch), spanTo(keyword.span.start, end));
    }

    StatementPtr parseWhile()
    {
        const Token keyword = advance();
        (void)expect(TokenKind::LEFT_PAREN, "'(' after 'while'");
        ExpressionPtr condition = parseExpression();
        (void)expect(TokenKind::RIGHT_PAREN, "')' after while condition");
        StatementPtr body = parseStatement();
        const SourcePosition end = body ? body->span.end : condition->span.end;
        return std::make_unique<WhileStatement>(
            std::move(condition), std::move(body),
            spanTo(keyword.span.start, end));
    }

    StatementPtr parseDoWhile()
    {
        const Token keyword = advance();
        StatementPtr body = parseStatement();
        (void)expect(TokenKind::KW_WHILE, "'while' after do body");
        (void)expect(TokenKind::LEFT_PAREN, "'(' after 'while'");
        ExpressionPtr condition = parseExpression();
        (void)expect(TokenKind::RIGHT_PAREN, "')' after do-while condition");

        SourcePosition end = condition->span.end;
        if (check(TokenKind::SEMICOLON))
            end = advance().span.end;
        else
            (void)expect(TokenKind::SEMICOLON, "';' after do-while statement");

        return std::make_unique<DoWhileStatement>(
            std::move(body), std::move(condition),
            spanTo(keyword.span.start, end));
    }

    StatementPtr parseFor()
    {
        const Token keyword = advance();
        (void)expect(TokenKind::LEFT_PAREN, "'(' after 'for'");

        ForInitializer initializer;
        if (check(TokenKind::SEMICOLON))
        {
            initializer.kind = ForInitializer::Kind::NONE;
            initializer.span = advance().span;
        }
        else if (isTypeSpecifierToken(peek().kind))
        {
            const TypeSpecifier type = parseTypeSpecifier();
            if (!check(TokenKind::IDENTIFIER))
            {
                report("E_PARSE_INVALID_FOR",
                       "expected declaration name in for initializer",
                       peek().span);
                synchronizeStatement();
            }
            else
            {
                const Token name = advance();
                auto declaration = parseVariableDeclarationAfterName(
                    type, name, false, true, false);
                if (declaration)
                {
                    initializer.kind = ForInitializer::Kind::DECLARATION;
                    initializer.span = declaration->span;
                    initializer.declaration = std::move(declaration);
                }
            }
            if (check(TokenKind::SEMICOLON))
                initializer.span.end = advance().span.end;
            else
                (void)expect(TokenKind::SEMICOLON,
                             "';' after for initializer declaration");
        }
        else
        {
            initializer.kind = ForInitializer::Kind::EXPRESSION;
            initializer.expression = parseExpression();
            initializer.span = initializer.expression->span;
            if (check(TokenKind::SEMICOLON))
                initializer.span.end = advance().span.end;
            else
                (void)expect(TokenKind::SEMICOLON, "';' after for initializer");
        }

        ExpressionPtr condition;
        if (!check(TokenKind::SEMICOLON))
            condition = parseExpression();
        (void)expect(TokenKind::SEMICOLON, "';' after for condition");

        ExpressionPtr iteration;
        if (!check(TokenKind::RIGHT_PAREN))
            iteration = parseExpression();
        (void)expect(TokenKind::RIGHT_PAREN, "')' after for clauses");

        StatementPtr body = parseStatement();
        SourcePosition end = keyword.span.end;
        if (body)
            end = body->span.end;
        else if (iteration)
            end = iteration->span.end;
        else if (condition)
            end = condition->span.end;
        else
            end = peek().span.start;

        return std::make_unique<ForStatement>(
            std::move(initializer), std::move(condition), std::move(iteration),
            std::move(body), spanTo(keyword.span.start, end));
    }

    StatementPtr parseBreak()
    {
        const Token keyword = advance();
        SourcePosition end = keyword.span.end;
        if (check(TokenKind::SEMICOLON))
            end = advance().span.end;
        else
            (void)expect(TokenKind::SEMICOLON, "';' after 'break'");
        return std::make_unique<BreakStatement>(
            spanTo(keyword.span.start, end));
    }

    StatementPtr parseContinue()
    {
        const Token keyword = advance();
        SourcePosition end = keyword.span.end;
        if (check(TokenKind::SEMICOLON))
            end = advance().span.end;
        else
            (void)expect(TokenKind::SEMICOLON, "';' after 'continue'");
        return std::make_unique<ContinueStatement>(
            spanTo(keyword.span.start, end));
    }

    StatementPtr parseReturn()
    {
        const Token keyword = advance();
        ExpressionPtr value;
        if (!check(TokenKind::SEMICOLON) &&
            !check(TokenKind::RIGHT_BRACE) &&
            !check(TokenKind::END_OF_FILE))
        {
            value = parseExpression();
        }

        SourcePosition end = value ? value->span.end : keyword.span.end;
        if (check(TokenKind::SEMICOLON))
            end = advance().span.end;
        else
            (void)expect(TokenKind::SEMICOLON, "';' after return statement");
        return std::make_unique<ReturnStatement>(
            std::move(value), spanTo(keyword.span.start, end));
    }

    StatementPtr parseExpressionStatement()
    {
        ExpressionPtr expression = parseExpression();
        const SourcePosition start = expression->span.start;
        SourcePosition end = expression->span.end;
        if (check(TokenKind::SEMICOLON))
            end = advance().span.end;
        else
            (void)expect(TokenKind::SEMICOLON,
                         "';' after expression statement");
        return std::make_unique<ExpressionStatement>(
            std::move(expression), spanTo(start, end));
    }

    void skipOversizedExpression()
    {
        int parenDepth = 0;
        int bracketDepth = 0;
        while (!check(TokenKind::END_OF_FILE))
        {
            const TokenKind kind = peek().kind;
            if (parenDepth == 0 && bracketDepth == 0 &&
                (kind == TokenKind::COMMA ||
                 kind == TokenKind::SEMICOLON ||
                 kind == TokenKind::RIGHT_PAREN ||
                 kind == TokenKind::RIGHT_BRACKET ||
                 kind == TokenKind::RIGHT_BRACE ||
                 kind == TokenKind::LEFT_BRACE))
            {
                return;
            }

            if (kind == TokenKind::LEFT_PAREN)
                ++parenDepth;
            else if (kind == TokenKind::RIGHT_PAREN && parenDepth > 0)
                --parenDepth;
            else if (kind == TokenKind::LEFT_BRACKET)
                ++bracketDepth;
            else if (kind == TokenKind::RIGHT_BRACKET && bracketDepth > 0)
                --bracketDepth;
            advance();
        }
    }

    ExpressionPtr recoverExpressionNestingLimit()
    {
        const SourceSpan span = peek().span;
        report("E_PARSE_NESTING_LIMIT",
               "maximum expression nesting depth exceeded", span);
        skipOversizedExpression();
        return std::make_unique<ErrorExpression>(span);
    }

    ExpressionPtr parseNestedExpression()
    {
        NestingGuard guard(
            expressionDepth_, kMaxExpressionNestingDepth);
        if (!guard.entered())
            return recoverExpressionNestingLimit();
        return parseExpression();
    }

    ExpressionPtr parseNestedAssignment()
    {
        NestingGuard guard(
            expressionDepth_, kMaxExpressionNestingDepth);
        if (!guard.entered())
            return recoverExpressionNestingLimit();
        return parseAssignment();
    }

    ExpressionPtr parseNestedUnary()
    {
        NestingGuard guard(
            expressionDepth_, kMaxExpressionNestingDepth);
        if (!guard.entered())
            return recoverExpressionNestingLimit();
        return parseUnary();
    }

    ExpressionPtr parseExpression()
    {
        return parseAssignment();
    }

    ExpressionPtr parseAssignment()
    {
        ExpressionPtr lhs = parseLogicalOr();
        if (!check(TokenKind::ASSIGN))
            return lhs;

        const Token op = advance();
        ExpressionPtr rhs = parseNestedAssignment();
        const SourceSpan span = spanTo(lhs->span.start, rhs->span.end);
        return std::make_unique<AssignmentExpression>(
            op.span, std::move(lhs), std::move(rhs), span);
    }

    ExpressionPtr parseLogicalOr()
    {
        ExpressionPtr left = parseLogicalAnd();
        while (check(TokenKind::LOGICAL_OR))
        {
            const Token op = advance();
            ExpressionPtr right = parseLogicalAnd();
            const SourceSpan span = spanTo(left->span.start, right->span.end);
            left = std::make_unique<BinaryExpression>(
                BinaryOperator::LOGICAL_OR, op.span,
                std::move(left), std::move(right), span);
        }
        return left;
    }

    ExpressionPtr parseLogicalAnd()
    {
        ExpressionPtr left = parseEquality();
        while (check(TokenKind::LOGICAL_AND))
        {
            const Token op = advance();
            ExpressionPtr right = parseEquality();
            const SourceSpan span = spanTo(left->span.start, right->span.end);
            left = std::make_unique<BinaryExpression>(
                BinaryOperator::LOGICAL_AND, op.span,
                std::move(left), std::move(right), span);
        }
        return left;
    }

    ExpressionPtr parseEquality()
    {
        ExpressionPtr left = parseRelational();
        while (check(TokenKind::EQUAL) || check(TokenKind::NOT_EQUAL))
        {
            const Token op = advance();
            ExpressionPtr right = parseRelational();
            const SourceSpan span = spanTo(left->span.start, right->span.end);
            const BinaryOperator kind =
                op.kind == TokenKind::EQUAL
                    ? BinaryOperator::EQUAL
                    : BinaryOperator::NOT_EQUAL;
            left = std::make_unique<BinaryExpression>(
                kind, op.span, std::move(left), std::move(right), span);
        }
        return left;
    }

    ExpressionPtr parseRelational()
    {
        ExpressionPtr left = parseAdditive();
        while (check(TokenKind::LESS) || check(TokenKind::LESS_EQUAL) ||
               check(TokenKind::GREATER) || check(TokenKind::GREATER_EQUAL))
        {
            const Token op = advance();
            ExpressionPtr right = parseAdditive();
            const SourceSpan span = spanTo(left->span.start, right->span.end);
            BinaryOperator kind = BinaryOperator::LESS;
            switch (op.kind)
            {
            case TokenKind::LESS: kind = BinaryOperator::LESS; break;
            case TokenKind::LESS_EQUAL: kind = BinaryOperator::LESS_EQUAL; break;
            case TokenKind::GREATER: kind = BinaryOperator::GREATER; break;
            default: kind = BinaryOperator::GREATER_EQUAL; break;
            }
            left = std::make_unique<BinaryExpression>(
                kind, op.span, std::move(left), std::move(right), span);
        }
        return left;
    }

    ExpressionPtr parseAdditive()
    {
        ExpressionPtr left = parseMultiplicative();
        while (check(TokenKind::PLUS) || check(TokenKind::MINUS))
        {
            const Token op = advance();
            ExpressionPtr right = parseMultiplicative();
            const SourceSpan span = spanTo(left->span.start, right->span.end);
            const BinaryOperator kind =
                op.kind == TokenKind::PLUS
                    ? BinaryOperator::ADD
                    : BinaryOperator::SUBTRACT;
            left = std::make_unique<BinaryExpression>(
                kind, op.span, std::move(left), std::move(right), span);
        }
        return left;
    }

    ExpressionPtr parseMultiplicative()
    {
        ExpressionPtr left = parseUnary();
        while (check(TokenKind::STAR) ||
               check(TokenKind::SLASH) ||
               check(TokenKind::PERCENT))
        {
            const Token op = advance();
            ExpressionPtr right = parseUnary();
            const SourceSpan span = spanTo(left->span.start, right->span.end);
            BinaryOperator kind = BinaryOperator::MULTIPLY;
            if (op.kind == TokenKind::SLASH)
                kind = BinaryOperator::DIVIDE;
            else if (op.kind == TokenKind::PERCENT)
                kind = BinaryOperator::MODULO;
            left = std::make_unique<BinaryExpression>(
                kind, op.span, std::move(left), std::move(right), span);
        }
        return left;
    }

    bool beginsCast() const
    {
        return check(TokenKind::LEFT_PAREN) &&
               isScalarTypeToken(peek(1).kind) &&
               peek(2).kind == TokenKind::RIGHT_PAREN;
    }

    ExpressionPtr parseUnary()
    {
        if (check(TokenKind::PLUS) ||
            check(TokenKind::MINUS) ||
            check(TokenKind::BANG))
        {
            const Token op = advance();
            ExpressionPtr operand = parseNestedUnary();
            UnaryOperator kind = UnaryOperator::PLUS;
            if (op.kind == TokenKind::MINUS)
                kind = UnaryOperator::NEGATE;
            else if (op.kind == TokenKind::BANG)
                kind = UnaryOperator::LOGICAL_NOT;
            const SourceSpan span = spanTo(op.span.start, operand->span.end);
            return std::make_unique<UnaryExpression>(
                kind, op.span, std::move(operand), span);
        }

        if (beginsCast())
        {
            const Token leftParen = advance();
            const Token typeToken = advance();
            const TypeSpecifier type{
                typeKindFromToken(typeToken.kind), typeToken.span};
            (void)advance();
            ExpressionPtr operand = parseNestedUnary();
            const SourceSpan span =
                spanTo(leftParen.span.start, operand->span.end);
            return std::make_unique<CastExpression>(
                type, std::move(operand), span);
        }

        return parsePostfix();
    }

    ExpressionPtr parsePostfix()
    {
        ExpressionPtr expression = parsePrimary();
        while (true)
        {
            if (check(TokenKind::LEFT_PAREN))
            {
                (void)advance();
                std::vector<ExpressionPtr> arguments;
                if (!check(TokenKind::RIGHT_PAREN))
                {
                    while (true)
                    {
                        arguments.push_back(parseNestedAssignment());
                        if (!match(TokenKind::COMMA))
                            break;
                        if (check(TokenKind::RIGHT_PAREN))
                        {
                            report("E_PARSE_EXPECTED_EXPRESSION",
                                   "expected expression after ','",
                                   peek().span);
                            break;
                        }
                    }
                }

                SourcePosition end =
                    arguments.empty()
                        ? expression->span.end
                        : arguments.back()->span.end;
                if (check(TokenKind::RIGHT_PAREN))
                {
                    end = advance().span.end;
                }
                else
                {
                    (void)expect(TokenKind::RIGHT_PAREN,
                                 "')' after function arguments");
                    recoverToCallClose();
                    end = peek().span.start;
                }

                const SourceSpan span =
                    spanTo(expression->span.start, end);
                expression = std::make_unique<CallExpression>(
                    std::move(expression), std::move(arguments), span);
                continue;
            }

            if (check(TokenKind::LEFT_BRACKET))
            {
                if (expression->kind == NodeKind::SUBSCRIPT_EXPRESSION)
                {
                    report("E_PARSE_ARRAY_MULTIDIMENSIONAL",
                           "multidimensional arrays are not supported",
                           peek().span);
                    skipUnsupportedBrackets();
                    continue;
                }

                const Token leftBracket = advance();
                const SourcePosition start = expression->span.start;
                ExpressionPtr index;
                SourceSpan rightBracketSpan = peek().span;
                SourcePosition end = leftBracket.span.end;

                if (check(TokenKind::RIGHT_BRACKET))
                {
                    report("E_PARSE_ARRAY_LENGTH_MISSING",
                           "array subscript expression is missing",
                           peek().span);
                    const Token rightBracket = advance();
                    rightBracketSpan = rightBracket.span;
                    end = rightBracket.span.end;
                    index = std::make_unique<ErrorExpression>(
                        spanTo(leftBracket.span.end, rightBracket.span.start));
                }
                else if (!isExpressionStart(peek().kind))
                {
                    report("E_PARSE_ARRAY_LENGTH_MISSING",
                           "array subscript expression is missing",
                           peek().span);
                    rightBracketSpan = peek().span;
                    index = std::make_unique<ErrorExpression>(peek().span);
                    if (check(TokenKind::RIGHT_BRACKET))
                    {
                        const Token rightBracket = advance();
                        rightBracketSpan = rightBracket.span;
                        end = rightBracket.span.end;
                    }
                    else
                    {
                        report("E_PARSE_ARRAY_CLOSE_EXPECTED",
                               "expected ']' after array subscript expression",
                               peek().span);
                        end = index->span.end;
                    }
                }
                else
                {
                    index = parseNestedExpression();
                    end = index->span.end;
                    if (check(TokenKind::RIGHT_BRACKET))
                    {
                        const Token rightBracket = advance();
                        rightBracketSpan = rightBracket.span;
                        end = rightBracket.span.end;
                    }
                    else
                    {
                        rightBracketSpan = peek().span;
                        report("E_PARSE_ARRAY_CLOSE_EXPECTED",
                               "expected ']' after array subscript expression",
                               peek().span);
                    }
                }

                expression = std::make_unique<SubscriptExpression>(
                    std::move(expression), std::move(index),
                    leftBracket.span, rightBracketSpan,
                    spanTo(start, end));
                continue;
            }

            break;
        }
        return expression;
    }

    void skipUnsupportedBrackets()
    {
        int depth = 0;
        while (!check(TokenKind::END_OF_FILE))
        {
            if (check(TokenKind::LEFT_BRACKET))
                ++depth;
            else if (check(TokenKind::RIGHT_BRACKET))
            {
                --depth;
                advance();
                if (depth == 0)
                    return;
                continue;
            }
            if (depth == 0 &&
                (check(TokenKind::SEMICOLON) || check(TokenKind::RIGHT_BRACE)))
                return;
            advance();
        }
    }

    ExpressionPtr parsePrimary()
    {
        const Token &token = peek();
        if (check(TokenKind::IDENTIFIER))
        {
            const Token identifier = advance();
            return std::make_unique<IdentifierExpression>(
                identifier.lexeme, identifier.span);
        }
        if (check(TokenKind::INT_LITERAL))
        {
            const Token literal = advance();
            const IntegerLiteralValue *value =
                std::get_if<IntegerLiteralValue>(&literal.literalValue);
            if (value != nullptr)
            {
                return std::make_unique<IntegerLiteralExpression>(
                    *value, literal.span);
            }
        }
        if (check(TokenKind::FLOAT_LITERAL))
        {
            const Token literal = advance();
            const double *value = std::get_if<double>(&literal.literalValue);
            if (value != nullptr)
            {
                return std::make_unique<FloatLiteralExpression>(
                    *value, literal.span);
            }
        }
        if (check(TokenKind::CHAR_LITERAL))
        {
            const Token literal = advance();
            const std::uint8_t *value =
                std::get_if<std::uint8_t>(&literal.literalValue);
            if (value != nullptr)
            {
                return std::make_unique<CharacterLiteralExpression>(
                    *value, literal.span);
            }
        }
        if (check(TokenKind::LEFT_PAREN))
        {
            const Token leftParen = advance();
            ExpressionPtr expression = parseNestedExpression();
            SourcePosition end = expression->span.end;
            if (check(TokenKind::RIGHT_PAREN))
                end = advance().span.end;
            else
                (void)expect(TokenKind::RIGHT_PAREN,
                             "')' after parenthesized expression");
            expression->span = spanTo(leftParen.span.start, end);
            return expression;
        }

        report("E_PARSE_EXPECTED_EXPRESSION",
               "expected an expression",
               token.span);
        return std::make_unique<ErrorExpression>(token.span);
    }
};

}

bool ParseResult::hasErrors() const noexcept
{
    for (const Diagnostic &diagnostic : diagnostics)
    {
        if (diagnostic.severity == DiagnosticSeverity::Error)
            return true;
    }
    return false;
}

Parser::Parser(std::string source) : source_(std::move(source)) {}

ParseResult Parser::parse() const
{
    LexResult lexed = Lexer(source_).tokenize();

    ParseResult result;
    result.diagnostics = std::move(lexed.diagnostics);
    ParserImpl parser(lexed.tokens, result.diagnostics);
    result.translationUnit = parser.parse();
    return result;
}

}
