#include "cfront/parser.hpp"

#include <cstdint>
#include <exception>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace
{

using namespace cfront;

struct Failure : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

void check(bool condition, const std::string &message)
{
    if (!condition)
        throw Failure(message);
}

void requireSuccess(const ParseResult &result, const std::string &label)
{
    if (!result.hasErrors())
        return;
    const Diagnostic &diagnostic = result.diagnostics.front();
    throw Failure(
        label + ": parse failed with " + diagnostic.code + " at byte " +
        std::to_string(diagnostic.span.start.byteOffset) + ": " +
        diagnostic.message);
}

bool hasDiagnostic(const ParseResult &result, const std::string &code)
{
    for (const Diagnostic &diagnostic : result.diagnostics)
    {
        if (diagnostic.code == code)
            return true;
    }
    return false;
}

template <typename T>
const T &asNode(const AstNode *node, const std::string &label)
{
    const T *typed = dynamic_cast<const T *>(node);
    if (typed == nullptr)
        throw Failure(label + ": unexpected AST node kind " +
                      nodeKindName(node == nullptr ? NodeKind::ERROR_EXPRESSION
                                                   : node->kind));
    return *typed;
}

const Declaration &declarationAt(
    const ParseResult &result, std::size_t index)
{
    check(result.translationUnit != nullptr, "missing translation unit");
    check(index < result.translationUnit->declarations.size(),
          "declaration index out of range");
    return *result.translationUnit->declarations[index];
}

const FunctionDefinition &functionDefinitionAt(
    const ParseResult &result, std::size_t declarationIndex,
    const std::string &label)
{
    return asNode<FunctionDefinition>(
        &declarationAt(result, declarationIndex), label);
}

const Statement &statementAt(
    const BlockStatement &block, std::size_t index, const std::string &label)
{
    check(index < block.statements.size(),
          label + ": statement index out of range");
    return *block.statements[index];
}

const Expression &expressionStatementAt(
    const BlockStatement &block, std::size_t index, const std::string &label)
{
    const ExpressionStatement &statement =
        asNode<ExpressionStatement>(&statementAt(block, index, label),
                                    label + " expression statement");
    return *statement.expression;
}

void testBasicDeclarationsAndLiterals()
{
    const ParseResult result = Parser(
        "int g; float h = 1.5; char c = 'a'; void v;\n"
        "int add(int a, int b);\n"
        "void noargs(void);\n"
        "int defined() { return 1; }\n").parse();
    requireSuccess(result, "declarations");
    check(result.translationUnit->declarations.size() == 7,
          "expected seven top-level declarations");

    const VariableDeclaration &global =
        asNode<VariableDeclaration>(&declarationAt(result, 0), "global");
    check(global.type.kind == TypeSpecifierKind::INT &&
              global.name == "g" && global.initializer == nullptr,
          "global int declaration mismatch");

    const VariableDeclaration &floating =
        asNode<VariableDeclaration>(&declarationAt(result, 1), "float init");
    check(floating.type.kind == TypeSpecifierKind::FLOAT &&
              floating.initializer != nullptr &&
              asNode<FloatLiteralExpression>(
                  floating.initializer.get(), "float literal").value == 1.5,
          "float initializer mismatch");

    const VariableDeclaration &character =
        asNode<VariableDeclaration>(&declarationAt(result, 2), "char init");
    check(character.type.kind == TypeSpecifierKind::CHAR &&
              asNode<CharacterLiteralExpression>(
                  character.initializer.get(), "char literal").value == 'a',
          "character initializer mismatch");

    const VariableDeclaration &voidVariable =
        asNode<VariableDeclaration>(&declarationAt(result, 3), "void variable");
    check(voidVariable.type.kind == TypeSpecifierKind::VOID &&
              voidVariable.name == "v",
          "Parser must preserve void variable for later semantic checking");

    const FunctionDeclaration &prototype =
        asNode<FunctionDeclaration>(&declarationAt(result, 4), "add prototype");
    check(prototype.signature.returnType.kind == TypeSpecifierKind::INT &&
              prototype.signature.name == "add" &&
              prototype.signature.parameters.size() == 2 &&
              prototype.signature.parameters[0]->type.kind ==
                  TypeSpecifierKind::INT &&
              prototype.signature.parameters[1]->name == "b",
          "function prototype mismatch");

    const FunctionDeclaration &emptyPrototype =
        asNode<FunctionDeclaration>(&declarationAt(result, 5), "void prototype");
    check(emptyPrototype.signature.returnType.kind == TypeSpecifierKind::VOID &&
              emptyPrototype.signature.parameters.empty() &&
              emptyPrototype.signature.hasExplicitVoidParameter,
          "(void) parameter list must be represented as zero parameters");

    const FunctionDefinition &definition =
        functionDefinitionAt(result, 6, "defined");
    check(definition.signature.name == "defined" &&
              definition.signature.parameters.empty() &&
              !definition.signature.hasExplicitVoidParameter &&
              definition.body->statements.size() == 1,
          "empty parentheses function definition mismatch");
    const ReturnStatement &returned =
        asNode<ReturnStatement>(definition.body->statements[0].get(), "return");
    check(returned.value != nullptr &&
              asNode<IntegerLiteralExpression>(
                  returned.value.get(), "return integer").value.magnitude == 1,
          "return literal mismatch");
}

void testLiteralExpressionNodes()
{
    const std::string source =
        "void f() { 42; 1.25; 'Z'; name; }";
    const ParseResult result = Parser(source).parse();
    requireSuccess(result, "literal expressions");
    const FunctionDefinition &function =
        functionDefinitionAt(result, 0, "literal function");
    check(function.body->statements.size() == 4,
          "literal function requires four expression statements");

    const IntegerLiteralExpression &integer =
        asNode<IntegerLiteralExpression>(
            &expressionStatementAt(*function.body, 0, "integer"),
            "integer literal");
    check(integer.value.magnitude == 42 &&
              integer.span.start.byteOffset == source.find("42") &&
              integer.span.end.byteOffset == source.find("42") + 2,
          "integer literal value or span mismatch");

    const FloatLiteralExpression &floating =
        asNode<FloatLiteralExpression>(
            &expressionStatementAt(*function.body, 1, "float"),
            "float literal");
    check(floating.value == 1.25, "float literal value mismatch");

    const CharacterLiteralExpression &character =
        asNode<CharacterLiteralExpression>(
            &expressionStatementAt(*function.body, 2, "char"),
            "character literal");
    check(character.value == 'Z', "character literal value mismatch");

    const IdentifierExpression &identifier =
        asNode<IdentifierExpression>(
            &expressionStatementAt(*function.body, 3, "identifier"),
            "identifier literal");
    check(identifier.name == "name", "identifier spelling mismatch");
}

void testUnaryCastAndGrouping()
{
    const std::string source =
        "void f() { +x; -12; !ok; (int)x; (float)(x); (y); }";
    const ParseResult result = Parser(source).parse();
    requireSuccess(result, "unary and cast");
    const FunctionDefinition &function =
        functionDefinitionAt(result, 0, "unary function");

    const UnaryExpression &plus = asNode<UnaryExpression>(
        &expressionStatementAt(*function.body, 0, "plus"), "unary plus");
    check(plus.op == UnaryOperator::PLUS &&
              asNode<IdentifierExpression>(
                  plus.operand.get(), "plus operand").name == "x",
          "unary plus mismatch");

    const UnaryExpression &minus = asNode<UnaryExpression>(
        &expressionStatementAt(*function.body, 1, "minus"), "unary minus");
    check(minus.op == UnaryOperator::NEGATE &&
              asNode<IntegerLiteralExpression>(
                  minus.operand.get(), "minus operand").value.magnitude == 12,
          "unary minus mismatch");

    const UnaryExpression &logicalNot = asNode<UnaryExpression>(
        &expressionStatementAt(*function.body, 2, "not"), "logical not");
    check(logicalNot.op == UnaryOperator::LOGICAL_NOT &&
              asNode<IdentifierExpression>(
                  logicalNot.operand.get(), "not operand").name == "ok",
          "logical not mismatch");

    const CastExpression &intCast = asNode<CastExpression>(
        &expressionStatementAt(*function.body, 3, "int cast"), "int cast");
    check(intCast.targetType.kind == TypeSpecifierKind::INT &&
              asNode<IdentifierExpression>(
                  intCast.operand.get(), "int cast operand").name == "x",
          "integer cast mismatch");

    const CastExpression &floatCast = asNode<CastExpression>(
        &expressionStatementAt(*function.body, 4, "float cast"), "float cast");
    check(floatCast.targetType.kind == TypeSpecifierKind::FLOAT,
          "float cast target mismatch");
    const IdentifierExpression &groupedOperand =
        asNode<IdentifierExpression>(floatCast.operand.get(), "grouped operand");
    const std::size_t groupedPosition = source.rfind("(x)");
    check(groupedOperand.name == "x" &&
              groupedOperand.span.start.byteOffset == groupedPosition &&
              groupedOperand.span.end.byteOffset == groupedPosition + 3,
          "parenthesized cast operand must extend inner node span");

    const IdentifierExpression &grouped =
        asNode<IdentifierExpression>(
            &expressionStatementAt(*function.body, 5, "grouped expression"),
            "grouped expression");
    const std::size_t groupedY = source.rfind("(y)");
    check(grouped.name == "y" &&
              grouped.span.start.byteOffset == groupedY &&
              grouped.span.end.byteOffset == groupedY + 3,
          "ordinary parentheses must not create a wrapper node");
}

void testPrecedenceAndAssociativity()
{
    const ParseResult result = Parser(
        "void f() {\n"
        "a + b * c;\n"
        "a - b - c;\n"
        "a = b = c;\n"
        "a || b && c;\n"
        "a < b == c;\n"
        "}").parse();
    requireSuccess(result, "precedence");
    const BlockStatement &body =
        *functionDefinitionAt(result, 0, "precedence function").body;

    const BinaryExpression &add = asNode<BinaryExpression>(
        &expressionStatementAt(body, 0, "a+b*c"), "add root");
    check(add.op == BinaryOperator::ADD,
          "a+b*c root must be ADD");
    const BinaryExpression &multiply = asNode<BinaryExpression>(
        add.right.get(), "multiply right");
    check(multiply.op == BinaryOperator::MULTIPLY &&
              asNode<IdentifierExpression>(add.left.get(), "a").name == "a" &&
              asNode<IdentifierExpression>(multiply.left.get(), "b").name == "b" &&
              asNode<IdentifierExpression>(multiply.right.get(), "c").name == "c",
          "a+b*c must parse as a+(b*c)");

    const BinaryExpression &leftSub = asNode<BinaryExpression>(
        &expressionStatementAt(body, 1, "a-b-c"), "sub root");
    check(leftSub.op == BinaryOperator::SUBTRACT &&
              leftSub.left->kind == NodeKind::BINARY_EXPRESSION &&
              asNode<BinaryExpression>(leftSub.left.get(), "left sub").op ==
                  BinaryOperator::SUBTRACT,
          "a-b-c must be left associative");

    const AssignmentExpression &outerAssignment =
        asNode<AssignmentExpression>(
            &expressionStatementAt(body, 2, "a=b=c"), "outer assignment");
    const AssignmentExpression &innerAssignment =
        asNode<AssignmentExpression>(
            outerAssignment.value.get(), "inner assignment");
    check(asNode<IdentifierExpression>(
              outerAssignment.target.get(), "assignment a").name == "a" &&
              asNode<IdentifierExpression>(
                  innerAssignment.target.get(), "assignment b").name == "b" &&
              asNode<IdentifierExpression>(
                  innerAssignment.value.get(), "assignment c").name == "c",
          "assignment must be right associative");

    const BinaryExpression &logicalOr = asNode<BinaryExpression>(
        &expressionStatementAt(body, 3, "a||b&&c"), "logical or");
    check(logicalOr.op == BinaryOperator::LOGICAL_OR &&
              asNode<BinaryExpression>(logicalOr.right.get(), "logical and").op ==
                  BinaryOperator::LOGICAL_AND,
          "&& must bind tighter than ||");

    const BinaryExpression &equality = asNode<BinaryExpression>(
        &expressionStatementAt(body, 4, "a<b==c"), "equality root");
    check(equality.op == BinaryOperator::EQUAL &&
              asNode<BinaryExpression>(equality.left.get(), "relational").op ==
                  BinaryOperator::LESS,
          "relational must bind tighter than equality");
}

void testBinaryOperatorCoverage()
{
    const ParseResult result = Parser(
        "void f() { a/b; a%b; a<=b; a>b; a>=b; a==b; a!=b; }").parse();
    requireSuccess(result, "binary operators");
    const BlockStatement &body =
        *functionDefinitionAt(result, 0, "operator function").body;
    const BinaryOperator expected[]{
        BinaryOperator::DIVIDE,
        BinaryOperator::MODULO,
        BinaryOperator::LESS_EQUAL,
        BinaryOperator::GREATER,
        BinaryOperator::GREATER_EQUAL,
        BinaryOperator::EQUAL,
        BinaryOperator::NOT_EQUAL
    };
    for (std::size_t i = 0; i < 7; ++i)
    {
        const BinaryExpression &expression = asNode<BinaryExpression>(
            &expressionStatementAt(body, i, "binary operator"),
            "binary operator");
        check(expression.op == expected[i],
              "binary operator mapping mismatch at index " +
                  std::to_string(i));
    }
}

void testFunctionCallsAndRecursionSyntax()
{
    const ParseResult result = Parser(
        "int fact(int n);\n"
        "int fact(int n) {\n"
        "  if (n <= 1) return 1;\n"
        "  return n * fact(n - 1);\n"
        "}\n").parse();
    requireSuccess(result, "recursive call");
    check(result.translationUnit->declarations.size() == 2,
          "prototype and definition must be distinct declarations");
    const FunctionDefinition &definition =
        functionDefinitionAt(result, 1, "fact definition");
    const ReturnStatement &recursiveReturn =
        asNode<ReturnStatement>(&statementAt(*definition.body, 1, "return"),
                                "recursive return");
    const BinaryExpression &multiply = asNode<BinaryExpression>(
        recursiveReturn.value.get(), "recursive multiplication");
    check(multiply.op == BinaryOperator::MULTIPLY,
          "recursive expression root mismatch");
    const CallExpression &call =
        asNode<CallExpression>(multiply.right.get(), "recursive call");
    check(asNode<IdentifierExpression>(call.callee.get(), "callee").name ==
              "fact" &&
              call.arguments.size() == 1 &&
              call.arguments[0]->kind == NodeKind::BINARY_EXPRESSION,
          "function call AST mismatch");
}

void testControlFlowStatements()
{
    const ParseResult result = Parser(
        "void f(int x) {\n"
        "  ;\n"
        "  if (x) x = 1; else x = 2;\n"
        "  if (x) { x = 3; }\n"
        "  while (x) { break; }\n"
        "  do { continue; } while (x);\n"
        "  for (int i = 0; i < 10; i = i + 1) { x = x + i; }\n"
        "  for (i = 0; i < 3; i = i + 1) ;\n"
        "  for (;;) break;\n"
        "  return;\n"
        "}").parse();
    requireSuccess(result, "control flow");
    const FunctionDefinition &function =
        functionDefinitionAt(result, 0, "control function");
    check(function.signature.parameters.size() == 1 &&
              function.body->statements.size() == 9,
          "control-flow statement count mismatch");

    check(function.body->statements[0]->kind == NodeKind::EMPTY_STATEMENT,
          "empty statement was not preserved");

    const IfStatement &ifElse = asNode<IfStatement>(
        function.body->statements[1].get(), "if/else");
    check(ifElse.elseBranch != nullptr &&
              ifElse.thenBranch->kind == NodeKind::EXPRESSION_STATEMENT &&
              ifElse.elseBranch->kind == NodeKind::EXPRESSION_STATEMENT,
          "if/else branches mismatch");

    const IfStatement &ifOnly = asNode<IfStatement>(
        function.body->statements[2].get(), "if");
    check(ifOnly.elseBranch == nullptr &&
              ifOnly.thenBranch->kind == NodeKind::BLOCK_STATEMENT,
          "if without else mismatch");

    const WhileStatement &whileStatement = asNode<WhileStatement>(
        function.body->statements[3].get(), "while");
    const BlockStatement &whileBody =
        asNode<BlockStatement>(whileStatement.body.get(), "while body");
    check(whileBody.statements.size() == 1 &&
              whileBody.statements[0]->kind == NodeKind::BREAK_STATEMENT,
          "while/break structure mismatch");

    const DoWhileStatement &doWhile = asNode<DoWhileStatement>(
        function.body->statements[4].get(), "do-while");
    const BlockStatement &doBody =
        asNode<BlockStatement>(doWhile.body.get(), "do body");
    check(doBody.statements.size() == 1 &&
              doBody.statements[0]->kind == NodeKind::CONTINUE_STATEMENT &&
              doWhile.condition->kind == NodeKind::IDENTIFIER_EXPRESSION,
          "do/continue structure mismatch");

    const ForStatement &declFor = asNode<ForStatement>(
        function.body->statements[5].get(), "for declaration");
    check(declFor.initializer.kind == ForInitializer::Kind::DECLARATION &&
              declFor.initializer.declaration != nullptr &&
              declFor.initializer.declaration->name == "i" &&
              declFor.initializer.declaration->initializer != nullptr &&
              declFor.condition != nullptr &&
              declFor.condition->kind == NodeKind::BINARY_EXPRESSION &&
              declFor.iteration != nullptr &&
              declFor.iteration->kind == NodeKind::ASSIGNMENT_EXPRESSION &&
              declFor.body->kind == NodeKind::BLOCK_STATEMENT,
          "for declaration initializer structure mismatch");

    const ForStatement &expressionFor = asNode<ForStatement>(
        function.body->statements[6].get(), "for expression");
    check(expressionFor.initializer.kind ==
              ForInitializer::Kind::EXPRESSION &&
              expressionFor.initializer.expression != nullptr &&
              expressionFor.body->kind == NodeKind::EMPTY_STATEMENT,
          "for expression initializer or empty body mismatch");

    const ForStatement &emptyFor = asNode<ForStatement>(
        function.body->statements[7].get(), "empty for header");
    check(emptyFor.initializer.kind == ForInitializer::Kind::NONE &&
              emptyFor.condition == nullptr &&
              emptyFor.iteration == nullptr &&
              emptyFor.body->kind == NodeKind::BREAK_STATEMENT,
          "empty for clauses mismatch");

    const ReturnStatement &returned = asNode<ReturnStatement>(
        function.body->statements[8].get(), "bare return");
    check(returned.value == nullptr,
          "bare return must have no value expression");
}

void testDanglingElse()
{
    const ParseResult result = Parser(
        "void f() { "
        "if (a) if (b) x = 1; else x = 2; "
        "}").parse();
    requireSuccess(result, "dangling else");
    const IfStatement &outer = asNode<IfStatement>(
        functionDefinitionAt(result, 0, "dangling function")
            .body->statements[0].get(), "outer if");
    check(outer.elseBranch == nullptr,
          "else must not bind to outer if");
    const IfStatement &inner = asNode<IfStatement>(
        outer.thenBranch.get(), "inner if");
    check(inner.elseBranch != nullptr,
          "else must bind to nearest unmatched if");
}

void testInt64MinimumSyntaxTree()
{
    const std::string source =
        "void f() {\n"
        "  -9223372036854775808;\n"
        "  -(9223372036854775808);\n"
        "  +9223372036854775808;\n"
        "  0 - 9223372036854775808;\n"
        "  --9223372036854775808;\n"
        "}";
    const ParseResult result = Parser(source).parse();
    requireSuccess(result, "INT64_MIN syntax");
    const BlockStatement &body =
        *functionDefinitionAt(result, 0, "INT64_MIN function").body;
    const std::uint64_t limit = std::uint64_t{1} << 63;

    const UnaryExpression &direct = asNode<UnaryExpression>(
        &expressionStatementAt(body, 0, "direct"), "direct negative");
    check(direct.op == UnaryOperator::NEGATE &&
              asNode<IntegerLiteralExpression>(
                  direct.operand.get(), "direct magnitude").value.magnitude ==
                  limit,
          "direct 2^63 must remain unary minus of integer magnitude");

    const UnaryExpression &grouped = asNode<UnaryExpression>(
        &expressionStatementAt(body, 1, "grouped"), "grouped negative");
    const IntegerLiteralExpression &groupedLiteral =
        asNode<IntegerLiteralExpression>(
            grouped.operand.get(), "grouped magnitude");
    const std::size_t open = source.find("(9223372036854775808)");
    const std::size_t close = source.find(')', open);
    check(grouped.op == UnaryOperator::NEGATE &&
              groupedLiteral.value.magnitude == limit &&
              groupedLiteral.span.start.byteOffset == open &&
              groupedLiteral.span.end.byteOffset == close + 1,
          "-(2^63) must keep integer node identity with paren-extended span");

    const UnaryExpression &positive = asNode<UnaryExpression>(
        &expressionStatementAt(body, 2, "positive"), "positive 2^63");
    check(positive.op == UnaryOperator::PLUS &&
              asNode<IntegerLiteralExpression>(
                  positive.operand.get(), "positive magnitude").value.magnitude ==
                  limit,
          "+2^63 must be preserved for semantic rejection");

    const BinaryExpression &subtract = asNode<BinaryExpression>(
        &expressionStatementAt(body, 3, "subtract"), "0 - 2^63");
    check(subtract.op == BinaryOperator::SUBTRACT &&
              asNode<IntegerLiteralExpression>(
                  subtract.left.get(), "zero").value.magnitude == 0 &&
              asNode<IntegerLiteralExpression>(
                  subtract.right.get(), "two63").value.magnitude == limit,
          "0 - 2^63 must not be folded by Parser");

    const UnaryExpression &doubleNegative = asNode<UnaryExpression>(
        &expressionStatementAt(body, 4, "double negative"), "double negative");
    const UnaryExpression &inner = asNode<UnaryExpression>(
        doubleNegative.operand.get(), "inner negative");
    check(doubleNegative.op == UnaryOperator::NEGATE &&
              inner.op == UnaryOperator::NEGATE &&
              asNode<IntegerLiteralExpression>(
                  inner.operand.get(), "double magnitude").value.magnitude ==
                  limit,
          "--2^63 must remain nested unary operators");
}

void testSyntaxErrorRecovery()
{
    const ParseResult missingSemicolon =
        Parser("int main() { int x = 1 return x; }").parse();
    check(missingSemicolon.hasErrors() &&
              hasDiagnostic(missingSemicolon, "E_PARSE_EXPECTED_TOKEN"),
          "missing semicolon must produce a parser diagnostic");

    const ParseResult missingParen =
        Parser("int f() { if (x { return 1; } }").parse();
    check(missingParen.hasErrors() &&
              hasDiagnostic(missingParen, "E_PARSE_EXPECTED_TOKEN"),
          "missing ')' must produce a parser diagnostic");

    const ParseResult missingBrace =
        Parser("int f() { return 1;").parse();
    check(missingBrace.hasErrors() &&
              hasDiagnostic(missingBrace, "E_PARSE_UNEXPECTED_EOF"),
          "missing '}' must report unexpected EOF");

    const ParseResult incompleteExpression =
        Parser("int f() { return 1 + ; }").parse();
    check(incompleteExpression.hasErrors() &&
              hasDiagnostic(incompleteExpression,
                            "E_PARSE_EXPECTED_EXPRESSION"),
          "incomplete expression must produce expression diagnostic");
    const FunctionDefinition &incompleteFunction =
        functionDefinitionAt(incompleteExpression, 0, "incomplete expression");
    const ReturnStatement &returned = asNode<ReturnStatement>(
        incompleteFunction.body->statements[0].get(),
        "incomplete expression return");
    check(returned.value != nullptr &&
              returned.value->kind == NodeKind::BINARY_EXPRESSION,
          "incomplete expression recovery must retain an error placeholder");
}

void testTopLevelAndParameterDiagnostics()
{
    const ParseResult illegalTopLevel =
        Parser("if (x) { }").parse();
    check(illegalTopLevel.hasErrors() &&
              hasDiagnostic(illegalTopLevel, "E_PARSE_INVALID_TOP_LEVEL") &&
              illegalTopLevel.diagnostics.size() == 1,
          "illegal top-level construct must be diagnosed once");

    const ParseResult invalidParameter =
        Parser("int f(int) { return 0; }").parse();
    check(invalidParameter.hasErrors() &&
              hasDiagnostic(invalidParameter, "E_PARSE_INVALID_PARAMETER") &&
              invalidParameter.translationUnit->declarations.size() == 1,
          "missing parameter name must recover and diagnose");

    const ParseResult incompleteFunction = Parser("int f(").parse();
    std::string incompleteCodes;
    for (const Diagnostic &diagnostic : incompleteFunction.diagnostics)
        incompleteCodes += diagnostic.code + " ";
    check(incompleteFunction.hasErrors() &&
              hasDiagnostic(incompleteFunction, "E_PARSE_UNEXPECTED_EOF") &&
              incompleteFunction.diagnostics.size() <= 2,
          "incomplete function definition must recover with bounded errors; got " +
              std::to_string(incompleteFunction.diagnostics.size()) + ": " +
              incompleteCodes);

    const ParseResult arraySyntax =
        Parser("int values[4];").parse();
    check(arraySyntax.hasErrors() &&
              hasDiagnostic(arraySyntax, "E_PARSE_ARRAY_NOT_SUPPORTED") &&
              arraySyntax.translationUnit->declarations.empty(),
          "array extension syntax must be rejected by the Core Parser");
}

void testParserLeavesSemanticChecksToAnalyzer()
{
    const ParseResult result = Parser(
        "int f(int x);\n"
        "int f(int x, int y);\n"
        "void g() {\n"
        "  break;\n"
        "  continue;\n"
        "  return 123;\n"
        "  unknown = 1;\n"
        "  1 = 2;\n"
        "}\n").parse();
    requireSuccess(result, "parser without semantic checks");
    check(result.translationUnit->declarations.size() == 3,
          "mismatched prototypes must remain parser-level declarations");
    const FunctionDefinition &function =
        functionDefinitionAt(result, 2, "semantic boundaries");
    check(function.signature.returnType.kind == TypeSpecifierKind::VOID &&
              function.body->statements.size() == 5,
          "semantic invalidity must not prevent syntactic AST construction");
}

void testComprehensiveProgram()
{
    const ParseResult result = Parser(
        "int global = 5;\n"
        "int add(int a, int b);\n"
        "int add(int a, int b) {\n"
        "  int sum = a + b;\n"
        "  { float nested = 1.0; sum = sum + (int)nested; }\n"
        "  if (sum > 0) {\n"
        "    for (int i = 0; i < 2; i = i + 1) sum = sum + i;\n"
        "  } else {\n"
        "    sum = 0;\n"
        "  }\n"
        "  return sum;\n"
        "}\n"
        "int main(void) {\n"
        "  int total = add(global, 2);\n"
        "  while (total > 0) total = total - 1;\n"
        "  do total = total + 1; while (total < 0);\n"
        "  return total;\n"
        "}\n").parse();
    requireSuccess(result, "comprehensive program");
    check(result.translationUnit->declarations.size() == 4,
          "comprehensive translation unit declaration count");
    const FunctionDefinition &add =
        functionDefinitionAt(result, 2, "add");
    const FunctionDefinition &mainFunction =
        functionDefinitionAt(result, 3, "main");
    check(add.body->statements.size() == 4 &&
              add.body->statements[1]->kind == NodeKind::BLOCK_STATEMENT &&
              add.body->statements[2]->kind == NodeKind::IF_STATEMENT &&
              mainFunction.signature.hasExplicitVoidParameter &&
              mainFunction.body->statements.size() == 4,
          "comprehensive nested AST structure mismatch");
    const VariableDeclarationStatement &totalDeclaration =
        asNode<VariableDeclarationStatement>(
            &statementAt(*mainFunction.body, 0, "total declaration"),
            "total declaration");
    const CallExpression &initializer = asNode<CallExpression>(
        totalDeclaration.declaration->initializer.get(),
        "add call initializer");
    check(initializer.arguments.size() == 2,
          "comprehensive call argument count mismatch");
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
        {"declarations and functions", testBasicDeclarationsAndLiterals},
        {"literal expression nodes", testLiteralExpressionNodes},
        {"unary, cast and grouping", testUnaryCastAndGrouping},
        {"precedence and associativity", testPrecedenceAndAssociativity},
        {"binary operator coverage", testBinaryOperatorCoverage},
        {"function calls and recursion syntax",
         testFunctionCallsAndRecursionSyntax},
        {"control-flow statements", testControlFlowStatements},
        {"dangling else", testDanglingElse},
        {"INT64_MIN syntax tree", testInt64MinimumSyntaxTree},
        {"syntax error recovery", testSyntaxErrorRecovery},
        {"top-level and parameter diagnostics",
         testTopLevelAndParameterDiagnostics},
        {"parser leaves semantic checks to analyzer",
         testParserLeavesSemanticChecksToAnalyzer},
        {"comprehensive program", testComprehensiveProgram}
    };

    int passed = 0;
    int failed = 0;
    for (const TestCase &test : tests)
    {
        try
        {
            test.function();
            ++passed;
            std::cout << "PASS cfront parser: " << test.name << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront parser: " << test.name
                      << ": " << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, " << passed
              << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
