#pragma once

#include "cfront/source_location.hpp"
#include "cfront/token.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace cfront
{

enum class NodeKind
{
    TRANSLATION_UNIT,
    VARIABLE_DECLARATION,
    FUNCTION_DECLARATION,
    FUNCTION_DEFINITION,
    PARAMETER_DECLARATION,
    BLOCK_STATEMENT,
    VARIABLE_DECLARATION_STATEMENT,
    EXPRESSION_STATEMENT,
    IF_STATEMENT,
    WHILE_STATEMENT,
    DO_WHILE_STATEMENT,
    FOR_STATEMENT,
    EMPTY_STATEMENT,
    BREAK_STATEMENT,
    CONTINUE_STATEMENT,
    RETURN_STATEMENT,
    INTEGER_LITERAL_EXPRESSION,
    FLOAT_LITERAL_EXPRESSION,
    CHARACTER_LITERAL_EXPRESSION,
    IDENTIFIER_EXPRESSION,
    UNARY_EXPRESSION,
    BINARY_EXPRESSION,
    ASSIGNMENT_EXPRESSION,
    CAST_EXPRESSION,
    CALL_EXPRESSION,
    SUBSCRIPT_EXPRESSION,
    ERROR_EXPRESSION
};

struct AstNode
{
    NodeKind kind;
    SourceSpan span;

    virtual ~AstNode() = default;

protected:
    AstNode(NodeKind nodeKind, SourceSpan sourceSpan)
        : kind(nodeKind), span(sourceSpan)
    {
    }
};

struct Declaration : AstNode
{
protected:
    Declaration(NodeKind nodeKind, SourceSpan sourceSpan)
        : AstNode(nodeKind, sourceSpan)
    {
    }
};

struct Statement : AstNode
{
protected:
    Statement(NodeKind nodeKind, SourceSpan sourceSpan)
        : AstNode(nodeKind, sourceSpan)
    {
    }
};

struct Expression : AstNode
{
protected:
    Expression(NodeKind nodeKind, SourceSpan sourceSpan)
        : AstNode(nodeKind, sourceSpan)
    {
    }
};

using DeclarationPtr = std::unique_ptr<Declaration>;
using StatementPtr = std::unique_ptr<Statement>;
using ExpressionPtr = std::unique_ptr<Expression>;

enum class TypeSpecifierKind
{
    INT,
    FLOAT,
    CHAR,
    VOID
};

struct TypeSpecifier
{
    TypeSpecifierKind kind = TypeSpecifierKind::INT;
    SourceSpan span;
};

enum class UnaryOperator
{
    PLUS,
    NEGATE,
    LOGICAL_NOT
};

enum class BinaryOperator
{
    ADD,
    SUBTRACT,
    MULTIPLY,
    DIVIDE,
    MODULO,
    LESS,
    LESS_EQUAL,
    GREATER,
    GREATER_EQUAL,
    EQUAL,
    NOT_EQUAL,
    LOGICAL_AND,
    LOGICAL_OR
};

struct IntegerLiteralExpression final : Expression
{
    IntegerLiteralValue value;

    IntegerLiteralExpression(IntegerLiteralValue literalValue, SourceSpan sourceSpan);
};

struct FloatLiteralExpression final : Expression
{
    double value;

    FloatLiteralExpression(double literalValue, SourceSpan sourceSpan);
};

struct CharacterLiteralExpression final : Expression
{
    std::uint8_t value;

    CharacterLiteralExpression(std::uint8_t literalValue, SourceSpan sourceSpan);
};

struct IdentifierExpression final : Expression
{
    std::string name;

    IdentifierExpression(std::string identifierName, SourceSpan sourceSpan);
};

struct UnaryExpression final : Expression
{
    UnaryOperator op;
    SourceSpan operatorSpan;
    ExpressionPtr operand;

    UnaryExpression(UnaryOperator unaryOperator, SourceSpan opSpan,
                    ExpressionPtr rhs, SourceSpan sourceSpan);
};

struct BinaryExpression final : Expression
{
    BinaryOperator op;
    SourceSpan operatorSpan;
    ExpressionPtr left;
    ExpressionPtr right;

    BinaryExpression(BinaryOperator binaryOperator, SourceSpan opSpan,
                     ExpressionPtr lhs, ExpressionPtr rhs, SourceSpan sourceSpan);
};

struct AssignmentExpression final : Expression
{
    SourceSpan operatorSpan;
    ExpressionPtr target;
    ExpressionPtr value;

    AssignmentExpression(SourceSpan opSpan, ExpressionPtr lhs,
                         ExpressionPtr rhs, SourceSpan sourceSpan);
};

struct CastExpression final : Expression
{
    TypeSpecifier targetType;
    ExpressionPtr operand;

    CastExpression(TypeSpecifier type, ExpressionPtr rhs, SourceSpan sourceSpan);
};

struct CallExpression final : Expression
{
    ExpressionPtr callee;
    std::vector<ExpressionPtr> arguments;

    CallExpression(ExpressionPtr called, std::vector<ExpressionPtr> args,
                   SourceSpan sourceSpan);
};

struct SubscriptExpression final : Expression
{
    ExpressionPtr base;
    ExpressionPtr index;
    SourceSpan leftBracketSpan;
    SourceSpan rightBracketSpan;

    SubscriptExpression(ExpressionPtr baseExpression, ExpressionPtr indexExpression,
                        SourceSpan leftBracket, SourceSpan rightBracket,
                        SourceSpan sourceSpan);
};

// Parser-only recovery placeholder. A tree containing this node is never a
// successful parse because the corresponding parse result has diagnostics.
struct ErrorExpression final : Expression
{
    explicit ErrorExpression(SourceSpan sourceSpan);
};

struct ParameterDeclaration final : Declaration
{
    TypeSpecifier type;
    std::string name;
    SourceSpan nameSpan;

    ParameterDeclaration(TypeSpecifier parameterType, std::string parameterName,
                         SourceSpan parameterNameSpan, SourceSpan sourceSpan);
};

struct ArrayDeclarator
{
    ExpressionPtr length;
    SourceSpan leftBracketSpan;
    SourceSpan rightBracketSpan;
    SourceSpan span;

    ArrayDeclarator(ExpressionPtr lengthExpression, SourceSpan leftBracket,
                    SourceSpan rightBracket, SourceSpan sourceSpan);
};

struct VariableDeclaration final : Declaration
{
    TypeSpecifier type;
    std::string name;
    SourceSpan nameSpan;
    std::unique_ptr<ArrayDeclarator> array;
    ExpressionPtr initializer;

    VariableDeclaration(TypeSpecifier variableType, std::string variableName,
                        SourceSpan variableNameSpan, ExpressionPtr init,
                        SourceSpan sourceSpan,
                        std::unique_ptr<ArrayDeclarator> arrayDeclarator = nullptr);
};

struct FunctionSignature
{
    TypeSpecifier returnType;
    std::string name;
    SourceSpan nameSpan;
    std::vector<std::unique_ptr<ParameterDeclaration>> parameters;
    bool hasExplicitVoidParameter = false;
};

struct BlockStatement final : Statement
{
    std::vector<StatementPtr> statements;

    BlockStatement(std::vector<StatementPtr> body, SourceSpan sourceSpan);
};

struct VariableDeclarationStatement final : Statement
{
    std::unique_ptr<VariableDeclaration> declaration;

    VariableDeclarationStatement(std::unique_ptr<VariableDeclaration> decl,
                                 SourceSpan sourceSpan);
};

struct ExpressionStatement final : Statement
{
    ExpressionPtr expression;

    ExpressionStatement(ExpressionPtr expr, SourceSpan sourceSpan);
};

struct IfStatement final : Statement
{
    ExpressionPtr condition;
    StatementPtr thenBranch;
    StatementPtr elseBranch;

    IfStatement(ExpressionPtr cond, StatementPtr thenStmt,
                StatementPtr elseStmt, SourceSpan sourceSpan);
};

struct WhileStatement final : Statement
{
    ExpressionPtr condition;
    StatementPtr body;

    WhileStatement(ExpressionPtr cond, StatementPtr loopBody, SourceSpan sourceSpan);
};

struct DoWhileStatement final : Statement
{
    StatementPtr body;
    ExpressionPtr condition;

    DoWhileStatement(StatementPtr loopBody, ExpressionPtr cond, SourceSpan sourceSpan);
};

struct ForInitializer
{
    enum class Kind
    {
        NONE,
        EXPRESSION,
        DECLARATION
    };

    Kind kind = Kind::NONE;
    SourceSpan span;
    ExpressionPtr expression;
    std::unique_ptr<VariableDeclaration> declaration;
};

struct ForStatement final : Statement
{
    ForInitializer initializer;
    ExpressionPtr condition;
    ExpressionPtr iteration;
    StatementPtr body;

    ForStatement(ForInitializer init, ExpressionPtr cond, ExpressionPtr update,
                 StatementPtr loopBody, SourceSpan sourceSpan);
};

struct EmptyStatement final : Statement
{
    explicit EmptyStatement(SourceSpan sourceSpan);
};

struct BreakStatement final : Statement
{
    explicit BreakStatement(SourceSpan sourceSpan);
};

struct ContinueStatement final : Statement
{
    explicit ContinueStatement(SourceSpan sourceSpan);
};

struct ReturnStatement final : Statement
{
    ExpressionPtr value;

    ReturnStatement(ExpressionPtr returnValue, SourceSpan sourceSpan);
};

struct FunctionDeclaration final : Declaration
{
    FunctionSignature signature;

    FunctionDeclaration(FunctionSignature functionSignature, SourceSpan sourceSpan);
};

struct FunctionDefinition final : Declaration
{
    FunctionSignature signature;
    std::unique_ptr<BlockStatement> body;

    FunctionDefinition(FunctionSignature functionSignature,
                       std::unique_ptr<BlockStatement> functionBody,
                       SourceSpan sourceSpan);
};

struct TranslationUnit final : AstNode
{
    std::vector<DeclarationPtr> declarations;

    explicit TranslationUnit(SourceSpan sourceSpan);
};

const char *nodeKindName(NodeKind kind) noexcept;
const char *typeSpecifierKindName(TypeSpecifierKind kind) noexcept;

}
