#include "cfront/ast.hpp"

#include <utility>

namespace cfront
{

IntegerLiteralExpression::IntegerLiteralExpression(
    IntegerLiteralValue literalValue, SourceSpan sourceSpan)
    : Expression(NodeKind::INTEGER_LITERAL_EXPRESSION, sourceSpan),
      value(literalValue)
{
}

FloatLiteralExpression::FloatLiteralExpression(
    double literalValue, SourceSpan sourceSpan)
    : Expression(NodeKind::FLOAT_LITERAL_EXPRESSION, sourceSpan),
      value(literalValue)
{
}

CharacterLiteralExpression::CharacterLiteralExpression(
    std::uint8_t literalValue, SourceSpan sourceSpan)
    : Expression(NodeKind::CHARACTER_LITERAL_EXPRESSION, sourceSpan),
      value(literalValue)
{
}

IdentifierExpression::IdentifierExpression(
    std::string identifierName, SourceSpan sourceSpan)
    : Expression(NodeKind::IDENTIFIER_EXPRESSION, sourceSpan),
      name(std::move(identifierName))
{
}

UnaryExpression::UnaryExpression(
    UnaryOperator unaryOperator, SourceSpan opSpan,
    ExpressionPtr rhs, SourceSpan sourceSpan)
    : Expression(NodeKind::UNARY_EXPRESSION, sourceSpan),
      op(unaryOperator), operatorSpan(opSpan), operand(std::move(rhs))
{
}

BinaryExpression::BinaryExpression(
    BinaryOperator binaryOperator, SourceSpan opSpan,
    ExpressionPtr lhs, ExpressionPtr rhs, SourceSpan sourceSpan)
    : Expression(NodeKind::BINARY_EXPRESSION, sourceSpan),
      op(binaryOperator), operatorSpan(opSpan),
      left(std::move(lhs)), right(std::move(rhs))
{
}

AssignmentExpression::AssignmentExpression(
    SourceSpan opSpan, ExpressionPtr lhs,
    ExpressionPtr rhs, SourceSpan sourceSpan)
    : Expression(NodeKind::ASSIGNMENT_EXPRESSION, sourceSpan),
      operatorSpan(opSpan), target(std::move(lhs)), value(std::move(rhs))
{
}

CastExpression::CastExpression(
    TypeSpecifier type, ExpressionPtr rhs, SourceSpan sourceSpan)
    : Expression(NodeKind::CAST_EXPRESSION, sourceSpan),
      targetType(type), operand(std::move(rhs))
{
}

CallExpression::CallExpression(
    ExpressionPtr called, std::vector<ExpressionPtr> args,
    SourceSpan sourceSpan)
    : Expression(NodeKind::CALL_EXPRESSION, sourceSpan),
      callee(std::move(called)), arguments(std::move(args))
{
}

SubscriptExpression::SubscriptExpression(
    ExpressionPtr baseExpression, ExpressionPtr indexExpression,
    SourceSpan leftBracket, SourceSpan rightBracket,
    SourceSpan sourceSpan)
    : Expression(NodeKind::SUBSCRIPT_EXPRESSION, sourceSpan),
      base(std::move(baseExpression)), index(std::move(indexExpression)),
      leftBracketSpan(leftBracket), rightBracketSpan(rightBracket)
{
}

ErrorExpression::ErrorExpression(SourceSpan sourceSpan)
    : Expression(NodeKind::ERROR_EXPRESSION, sourceSpan)
{
}

ParameterDeclaration::ParameterDeclaration(
    TypeSpecifier parameterType, std::string parameterName,
    SourceSpan parameterNameSpan, SourceSpan sourceSpan)
    : Declaration(NodeKind::PARAMETER_DECLARATION, sourceSpan),
      type(parameterType), name(std::move(parameterName)),
      nameSpan(parameterNameSpan)
{
}

ArrayDeclarator::ArrayDeclarator(
    ExpressionPtr lengthExpression, SourceSpan leftBracket,
    SourceSpan rightBracket, SourceSpan sourceSpan)
    : length(std::move(lengthExpression)),
      leftBracketSpan(leftBracket), rightBracketSpan(rightBracket),
      span(sourceSpan)
{
}

VariableDeclaration::VariableDeclaration(
    TypeSpecifier variableType, std::string variableName,
    SourceSpan variableNameSpan, ExpressionPtr init,
    SourceSpan sourceSpan,
    std::unique_ptr<ArrayDeclarator> arrayDeclarator)
    : Declaration(NodeKind::VARIABLE_DECLARATION, sourceSpan),
      type(variableType), name(std::move(variableName)),
      nameSpan(variableNameSpan), array(std::move(arrayDeclarator)),
      initializer(std::move(init))
{
}

BlockStatement::BlockStatement(
    std::vector<StatementPtr> body, SourceSpan sourceSpan)
    : Statement(NodeKind::BLOCK_STATEMENT, sourceSpan),
      statements(std::move(body))
{
}

VariableDeclarationStatement::VariableDeclarationStatement(
    std::unique_ptr<VariableDeclaration> decl, SourceSpan sourceSpan)
    : Statement(NodeKind::VARIABLE_DECLARATION_STATEMENT, sourceSpan),
      declaration(std::move(decl))
{
}

ExpressionStatement::ExpressionStatement(
    ExpressionPtr expr, SourceSpan sourceSpan)
    : Statement(NodeKind::EXPRESSION_STATEMENT, sourceSpan),
      expression(std::move(expr))
{
}

IfStatement::IfStatement(
    ExpressionPtr cond, StatementPtr thenStmt,
    StatementPtr elseStmt, SourceSpan sourceSpan)
    : Statement(NodeKind::IF_STATEMENT, sourceSpan),
      condition(std::move(cond)), thenBranch(std::move(thenStmt)),
      elseBranch(std::move(elseStmt))
{
}

WhileStatement::WhileStatement(
    ExpressionPtr cond, StatementPtr loopBody, SourceSpan sourceSpan)
    : Statement(NodeKind::WHILE_STATEMENT, sourceSpan),
      condition(std::move(cond)), body(std::move(loopBody))
{
}

DoWhileStatement::DoWhileStatement(
    StatementPtr loopBody, ExpressionPtr cond, SourceSpan sourceSpan)
    : Statement(NodeKind::DO_WHILE_STATEMENT, sourceSpan),
      body(std::move(loopBody)), condition(std::move(cond))
{
}

ForStatement::ForStatement(
    ForInitializer init, ExpressionPtr cond, ExpressionPtr update,
    StatementPtr loopBody, SourceSpan sourceSpan)
    : Statement(NodeKind::FOR_STATEMENT, sourceSpan),
      initializer(std::move(init)), condition(std::move(cond)),
      iteration(std::move(update)), body(std::move(loopBody))
{
}

EmptyStatement::EmptyStatement(SourceSpan sourceSpan)
    : Statement(NodeKind::EMPTY_STATEMENT, sourceSpan)
{
}

BreakStatement::BreakStatement(SourceSpan sourceSpan)
    : Statement(NodeKind::BREAK_STATEMENT, sourceSpan)
{
}

ContinueStatement::ContinueStatement(SourceSpan sourceSpan)
    : Statement(NodeKind::CONTINUE_STATEMENT, sourceSpan)
{
}

ReturnStatement::ReturnStatement(
    ExpressionPtr returnValue, SourceSpan sourceSpan)
    : Statement(NodeKind::RETURN_STATEMENT, sourceSpan),
      value(std::move(returnValue))
{
}

FunctionDeclaration::FunctionDeclaration(
    FunctionSignature functionSignature, SourceSpan sourceSpan)
    : Declaration(NodeKind::FUNCTION_DECLARATION, sourceSpan),
      signature(std::move(functionSignature))
{
}

FunctionDefinition::FunctionDefinition(
    FunctionSignature functionSignature,
    std::unique_ptr<BlockStatement> functionBody,
    SourceSpan sourceSpan)
    : Declaration(NodeKind::FUNCTION_DEFINITION, sourceSpan),
      signature(std::move(functionSignature)), body(std::move(functionBody))
{
}

TranslationUnit::TranslationUnit(SourceSpan sourceSpan)
    : AstNode(NodeKind::TRANSLATION_UNIT, sourceSpan)
{
}

const char *nodeKindName(NodeKind kind) noexcept
{
    switch (kind)
    {
    case NodeKind::TRANSLATION_UNIT: return "TRANSLATION_UNIT";
    case NodeKind::VARIABLE_DECLARATION: return "VARIABLE_DECLARATION";
    case NodeKind::FUNCTION_DECLARATION: return "FUNCTION_DECLARATION";
    case NodeKind::FUNCTION_DEFINITION: return "FUNCTION_DEFINITION";
    case NodeKind::PARAMETER_DECLARATION: return "PARAMETER_DECLARATION";
    case NodeKind::BLOCK_STATEMENT: return "BLOCK_STATEMENT";
    case NodeKind::VARIABLE_DECLARATION_STATEMENT:
        return "VARIABLE_DECLARATION_STATEMENT";
    case NodeKind::EXPRESSION_STATEMENT: return "EXPRESSION_STATEMENT";
    case NodeKind::IF_STATEMENT: return "IF_STATEMENT";
    case NodeKind::WHILE_STATEMENT: return "WHILE_STATEMENT";
    case NodeKind::DO_WHILE_STATEMENT: return "DO_WHILE_STATEMENT";
    case NodeKind::FOR_STATEMENT: return "FOR_STATEMENT";
    case NodeKind::EMPTY_STATEMENT: return "EMPTY_STATEMENT";
    case NodeKind::BREAK_STATEMENT: return "BREAK_STATEMENT";
    case NodeKind::CONTINUE_STATEMENT: return "CONTINUE_STATEMENT";
    case NodeKind::RETURN_STATEMENT: return "RETURN_STATEMENT";
    case NodeKind::INTEGER_LITERAL_EXPRESSION:
        return "INTEGER_LITERAL_EXPRESSION";
    case NodeKind::FLOAT_LITERAL_EXPRESSION:
        return "FLOAT_LITERAL_EXPRESSION";
    case NodeKind::CHARACTER_LITERAL_EXPRESSION:
        return "CHARACTER_LITERAL_EXPRESSION";
    case NodeKind::IDENTIFIER_EXPRESSION: return "IDENTIFIER_EXPRESSION";
    case NodeKind::UNARY_EXPRESSION: return "UNARY_EXPRESSION";
    case NodeKind::BINARY_EXPRESSION: return "BINARY_EXPRESSION";
    case NodeKind::ASSIGNMENT_EXPRESSION: return "ASSIGNMENT_EXPRESSION";
    case NodeKind::CAST_EXPRESSION: return "CAST_EXPRESSION";
    case NodeKind::CALL_EXPRESSION: return "CALL_EXPRESSION";
    case NodeKind::SUBSCRIPT_EXPRESSION: return "SUBSCRIPT_EXPRESSION";
    case NodeKind::ERROR_EXPRESSION: return "ERROR_EXPRESSION";
    }
    return "UNKNOWN";
}

const char *typeSpecifierKindName(TypeSpecifierKind kind) noexcept
{
    switch (kind)
    {
    case TypeSpecifierKind::INT: return "int";
    case TypeSpecifierKind::FLOAT: return "float";
    case TypeSpecifierKind::CHAR: return "char";
    case TypeSpecifierKind::VOID: return "void";
    }
    return "unknown";
}

}
