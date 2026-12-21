#include "cfront/parser.hpp"
#include "cfront/semantic_analyzer.hpp"

#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <utility>
#include <variant>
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

struct Fixture
{
    ParseResult parsed;
    SemanticResult semantic;
};

Fixture analyzeSource(const std::string &source)
{
    ParseResult parsed = Parser(source).parse();
    if (parsed.hasErrors())
    {
        const Diagnostic &diagnostic = parsed.diagnostics.front();
        throw Failure("parse failed with " + diagnostic.code + ": " +
                      diagnostic.message);
    }
    SemanticAnalyzer analyzer;
    SemanticResult semantic = analyzer.analyze(*parsed.translationUnit);
    return {std::move(parsed), std::move(semantic)};
}

void requireSuccess(const Fixture &fixture, const std::string &label)
{
    if (!fixture.semantic.success)
    {
        std::string details;
        for (const Diagnostic &diagnostic : fixture.semantic.diagnostics)
            details += diagnostic.code + " ";
        throw Failure(label + ": semantic analysis failed: " + details);
    }
    check(fixture.semantic.model != nullptr,
          label + ": successful result has no SemanticModel");
}

bool hasDiagnostic(const SemanticResult &result, const std::string &code)
{
    for (const Diagnostic &diagnostic : result.diagnostics)
    {
        if (diagnostic.code == code)
            return true;
    }
    return false;
}

std::size_t diagnosticCount(
    const SemanticResult &result, const std::string &code)
{
    std::size_t count = 0;
    for (const Diagnostic &diagnostic : result.diagnostics)
    {
        if (diagnostic.code == code)
            ++count;
    }
    return count;
}

void requireError(const std::string &source, const std::string &code,
                  const std::string &label)
{
    Fixture fixture = analyzeSource(source);
    check(!fixture.semantic.success,
          label + ": invalid program reported semantic success");
    check(fixture.semantic.model == nullptr,
          label + ": failed analysis must not expose a SemanticModel");
    check(hasDiagnostic(fixture.semantic, code),
          label + ": missing diagnostic " + code);
}

template <typename T>
const T &asNode(const AstNode *node, const std::string &label)
{
    const T *typed = dynamic_cast<const T *>(node);
    if (typed == nullptr)
        throw Failure(label + ": unexpected AST node");
    return *typed;
}

const FunctionDefinition &functionAt(
    const Fixture &fixture, std::size_t declarationIndex,
    const std::string &label)
{
    return asNode<FunctionDefinition>(
        fixture.parsed.translationUnit->declarations[declarationIndex].get(),
        label);
}

const VariableDeclaration &localDeclarationAt(
    const FunctionDefinition &function, std::size_t statementIndex,
    const std::string &label)
{
    const VariableDeclarationStatement &statement =
        asNode<VariableDeclarationStatement>(
            function.body->statements[statementIndex].get(), label);
    return *statement.declaration;
}

const Statement &statementAt(
    const BlockStatement &block, std::size_t index, const std::string &label)
{
    check(index < block.statements.size(),
          label + ": statement index out of range");
    return *block.statements[index];
}

const Expression &expressionStatementAt(
    const FunctionDefinition &function, std::size_t statementIndex,
    const std::string &label)
{
    return *asNode<ExpressionStatement>(
                function.body->statements[statementIndex].get(), label)
                .expression;
}

const ConstantValue &initializerConstant(
    const Fixture &fixture, const VariableDeclaration &declaration,
    const std::string &label)
{
    check(declaration.initializer != nullptr,
          label + ": missing initializer");
    return fixture.semantic.model->expressionInfo(*declaration.initializer)
        .constantValue;
}

void testSymbolScopesAndSelfInitialization()
{
    const std::string source =
        "int global = 1;\n"
        "int f(int p) {\n"
        "  int x = p;\n"
        "  { int p = 2; int x = 3; }\n"
        "  int y = y;\n"
        "  for (int i = 0; i < 1; i = i + 1) { int p = 4; }\n"
        "  return x;\n"
        "}\n"
        "int h() { int x = 0; return x; }\n";
    Fixture fixture = analyzeSource(source);
    requireSuccess(fixture, "symbol scopes");
    const SemanticModel &model = *fixture.semantic.model;
    const SymbolTable &table = model.symbolTable();

    const VariableDeclaration &global = asNode<VariableDeclaration>(
        fixture.parsed.translationUnit->declarations[0].get(), "global");
    const FunctionDefinition &function = functionAt(fixture, 1, "f");
    const FunctionDefinition &other = functionAt(fixture, 2, "h");
    const VariableDeclaration &outerX = localDeclarationAt(function, 0, "x");
    const BlockStatement &nested =
        asNode<BlockStatement>(function.body->statements[1].get(), "nested");
    const VariableDeclaration &innerPBlock =
        *asNode<VariableDeclarationStatement>(
            nested.statements[0].get(), "nested p declaration")
            .declaration;
    const VariableDeclaration &innerX =
        *asNode<VariableDeclarationStatement>(
            nested.statements[1].get(), "nested x declaration")
            .declaration;
    const VariableDeclaration &selfY = localDeclarationAt(function, 2, "y");
    const ForStatement &loop =
        asNode<ForStatement>(function.body->statements[3].get(), "for");
    const VariableDeclaration &loopI = *loop.initializer.declaration;
    const VariableDeclaration &otherX = localDeclarationAt(other, 0, "h x");

    const SymbolId globalId =
        *model.declarationSymbol(global);
    const SymbolId functionId =
        *model.declarationSymbol(function);
    const SymbolId parameterId =
        *model.declarationSymbol(*function.signature.parameters[0]);
    const SymbolId outerXId = *model.declarationSymbol(outerX);
    const SymbolId innerPId = *model.declarationSymbol(innerPBlock);
    const SymbolId innerXId = *model.declarationSymbol(innerX);
    const SymbolId yId = *model.declarationSymbol(selfY);
    const SymbolId loopIId = *model.declarationSymbol(loopI);
    const SymbolId otherXId = *model.declarationSymbol(otherX);

    check(table.symbol(globalId).kind == SymbolKind::GLOBAL_VARIABLE &&
              table.symbol(parameterId).kind == SymbolKind::PARAMETER &&
              table.symbol(outerXId).kind == SymbolKind::LOCAL_VARIABLE &&
              table.symbol(functionId).kind == SymbolKind::FUNCTION,
          "symbol kinds mismatch");
    check(table.symbol(parameterId).ownerFunction == functionId &&
              table.symbol(outerXId).ownerFunction == functionId,
          "function ownership metadata mismatch");
    check(table.symbol(parameterId).scopeId == table.symbol(outerXId).scopeId,
          "parameters and outermost function body must share a scope");
    check(table.symbol(innerPId).scopeId != table.symbol(parameterId).scopeId &&
              table.symbol(loopIId).scopeId != table.symbol(parameterId).scopeId,
          "nested block and for loop must have distinct scopes");

    std::unordered_set<SymbolId> ids;
    for (const Symbol &symbol : table.symbols())
        check(ids.insert(symbol.id).second, "duplicate Symbol ID");
    check(parameterId != innerPId && outerXId != innerXId &&
              outerXId != otherXId,
          "shadowing declarations must receive distinct Symbol IDs");

    const IdentifierExpression &parameterUse = asNode<IdentifierExpression>(
        outerX.initializer.get(), "x initializer");
    check(model.expressionInfo(parameterUse).referencedSymbol == parameterId,
          "initializer did not bind to parameter p");

    const IdentifierExpression &selfUse = asNode<IdentifierExpression>(
        selfY.initializer.get(), "self initializer");
    check(model.expressionInfo(selfUse).referencedSymbol == yId,
          "int y = y must bind to the newly declared y");
    check(!table.lookup("i").has_value(),
          "for variable must not remain visible after the loop");
}

void testDuplicateDeclarationsAndForScope()
{
    requireError(
        "int f(int p) { int p = 1; { int x = 1; int x = 2; } return p; }",
        "E_SEM_DUPLICATE_DECLARATION", "duplicate local declarations");
    requireError(
        "int f(int x, int x) { return x; }",
        "E_SEM_DUPLICATE_DECLARATION", "duplicate parameters");
    requireError(
        "int f() { for (int i = 0; i < 1; i = i + 1) {} return i; }",
        "E_SEM_UNDECLARED_IDENTIFIER", "for variable escapes scope");
}

void testTypePromotionConversionsAndExpressions()
{
    Fixture fixture = analyzeSource(
        "void types() {\n"
        "  char c = 'a'; int i = 1; float fv = 1.0;\n"
        "  int r1 = c + c;\n"
        "  float r2 = c + fv;\n"
        "  float r3 = i + fv;\n"
        "  int r4 = i % c;\n"
        "  int r5 = c < fv;\n"
        "  int r6 = c && fv;\n"
        "  int r7 = !i;\n"
        "  i = c;\n"
        "  fv = i;\n"
        "  c = (char)i;\n"
        "  int r8 = 0; int r9 = r8 = r7 = 10;\n"
        "}\n");
    requireSuccess(fixture, "types");
    const SemanticModel &model = *fixture.semantic.model;
    const FunctionDefinition &function = functionAt(fixture, 0, "types");

    const BinaryExpression &charPlusChar = asNode<BinaryExpression>(
        localDeclarationAt(function, 3, "r1").initializer.get(), "c+c");
    check(model.expressionInfo(charPlusChar).type == SemanticType::intType(),
          "char + char must produce int");
    check(model.expressionInfo(*charPlusChar.left).implicitConversion ==
                  ImplicitConversionKind::CHAR_TO_INT &&
              model.expressionInfo(*charPlusChar.right).implicitConversion ==
                  ImplicitConversionKind::CHAR_TO_INT,
          "char + char operands must be promoted to int");

    const BinaryExpression &charPlusFloat = asNode<BinaryExpression>(
        localDeclarationAt(function, 4, "r2").initializer.get(), "c+fv");
    check(model.expressionInfo(charPlusFloat).type ==
                  SemanticType::floatType() &&
              model.expressionInfo(*charPlusFloat.left).implicitConversion ==
                  ImplicitConversionKind::CHAR_TO_FLOAT,
          "char + float must convert char directly to float");

    const BinaryExpression &intPlusFloat = asNode<BinaryExpression>(
        localDeclarationAt(function, 5, "r3").initializer.get(), "i+fv");
    check(model.expressionInfo(intPlusFloat).type ==
                  SemanticType::floatType() &&
              model.expressionInfo(*intPlusFloat.left).implicitConversion ==
                  ImplicitConversionKind::INT_TO_FLOAT,
          "int + float must convert int to float");

    const BinaryExpression &modulo = asNode<BinaryExpression>(
        localDeclarationAt(function, 6, "r4").initializer.get(), "i%c");
    check(model.expressionInfo(modulo).type == SemanticType::intType() &&
              model.expressionInfo(*modulo.right).implicitConversion ==
                  ImplicitConversionKind::CHAR_TO_INT,
          "modulo must promote char operand to int");

    const BinaryExpression &comparison = asNode<BinaryExpression>(
        localDeclarationAt(function, 7, "r5").initializer.get(), "c<fv");
    check(model.expressionInfo(comparison).type == SemanticType::intType() &&
              model.expressionInfo(*comparison.left).implicitConversion ==
                  ImplicitConversionKind::CHAR_TO_FLOAT,
          "comparison must use common float type and return int");

    const BinaryExpression &logical = asNode<BinaryExpression>(
        localDeclarationAt(function, 8, "r6").initializer.get(), "c&&fv");
    check(model.expressionInfo(logical).type == SemanticType::intType() &&
              model.expressionInfo(logical).shortCircuit &&
              model.expressionInfo(*logical.left).implicitConversion ==
                  ImplicitConversionKind::NONE &&
              model.expressionInfo(*logical.right).implicitConversion ==
                  ImplicitConversionKind::NONE,
          "logical operators must preserve scalar types and short-circuit info");

    const UnaryExpression &notExpression = asNode<UnaryExpression>(
        localDeclarationAt(function, 9, "r7").initializer.get(), "!i");
    check(model.expressionInfo(notExpression).type == SemanticType::intType(),
          "logical not must produce int");

    const AssignmentExpression &intAssignment = asNode<AssignmentExpression>(
        &expressionStatementAt(function, 10, "i=c"), "i=c");
    check(model.expressionInfo(intAssignment).type == SemanticType::intType() &&
              model.expressionInfo(*intAssignment.value).implicitConversion ==
                  ImplicitConversionKind::CHAR_TO_INT,
          "assignment result type or char-to-int conversion mismatch");

    const AssignmentExpression &floatAssignment = asNode<AssignmentExpression>(
        &expressionStatementAt(function, 11, "fv=i"), "fv=i");
    check(model.expressionInfo(floatAssignment).type ==
                  SemanticType::floatType() &&
              model.expressionInfo(*floatAssignment.value).implicitConversion ==
                  ImplicitConversionKind::INT_TO_FLOAT,
          "int-to-float assignment mismatch");

    const AssignmentExpression &castAssignment =
        asNode<AssignmentExpression>(
            &expressionStatementAt(function, 12, "c=(char)i"),
            "c=(char)i");
    const CastExpression &cast =
        asNode<CastExpression>(castAssignment.value.get(), "cast");
    check(model.expressionInfo(cast).type == SemanticType::charType() &&
              model.expressionInfo(cast).explicitCastTarget ==
                  SemanticType::charType(),
          "explicit cast target was not recorded");

    const AssignmentExpression &rightAssociative =
        asNode<AssignmentExpression>(
            localDeclarationAt(function, 14, "r9").initializer.get(), "r8=r7=10");
    const AssignmentExpression &nestedAssignment =
        asNode<AssignmentExpression>(
            rightAssociative.value.get(), "nested assignment");
    check(!model.expressionInfo(rightAssociative).isLValue &&
              model.expressionInfo(rightAssociative).type ==
                  SemanticType::intType() &&
              model.expressionInfo(nestedAssignment).type ==
                  SemanticType::intType(),
          "nested assignment must be right-associative and yield int");
}

void testInvalidTypesAndConversions()
{
    requireError(
        "int f() { float x = 1.0; int y = x; return y; }",
        "E_SEM_INCOMPATIBLE_INITIALIZATION", "narrowing initializer");
    requireError(
        "int f() { int y = 0; float x = 1.0; y = x; return y; }",
        "E_SEM_INCOMPATIBLE_ASSIGNMENT", "narrowing assignment");
    requireError(
        "int f() { return 1.0 % 2; }",
        "E_SEM_INVALID_BINARY_OPERATOR", "float modulo");
    requireError(
        "int f() { 1 = 2; return 0; }",
        "E_SEM_NOT_LVALUE", "assignment to literal");
    requireError(
        "void f() { void v; }",
        "E_SEM_VOID_VARIABLE", "void variable");
    requireError(
        "void g() { return; } void f() { if (g()) {} }",
        "E_SEM_INVALID_CONDITION", "void condition");
    requireError(
        "void g() { return; } void f() { int x = g(); }",
        "E_SEM_VOID_VALUE", "void initializer value");
    requireError(
        "void g() { return; } int f() { return (int)g(); }",
        "E_SEM_INVALID_EXPLICIT_CAST", "cast from void");
    requireError(
        "int f() { return missing; }",
        "E_SEM_UNDECLARED_IDENTIFIER", "undeclared identifier");
}

void testFunctionsRecursionAndDefinitions()
{
    Fixture fixture = analyzeSource(
        "int zero1();\n"
        "int zero2(void);\n"
        "int zero1(void) { return 1; }\n"
        "int zero2() { return 2; }\n"
        "int add(int a, int b);\n"
        "int add(int p, int q);\n"
        "int add(int x, int y) { return x + y; }\n"
        "int even(int n);\n"
        "int odd(int n);\n"
        "int even(int n) { if (n == 0) return 1; return odd(n - 1); }\n"
        "int odd(int n) { if (n == 0) return 0; return even(n - 1); }\n"
        "int fact(int n) { if (n <= 1) return 1; return n * fact(n - 1); }\n"
        "int unused(int n);\n"
        "int main(void) {\n"
        "  int a = zero1() + zero2();\n"
        "  return add(a, fact(even(2) + odd(2)));\n"
        "}\n");
    requireSuccess(fixture, "functions");
    const SemanticModel &model = *fixture.semantic.model;
    const auto &declarations =
        fixture.parsed.translationUnit->declarations;

    const SymbolId zero1 = *model.declarationSymbol(
        asNode<FunctionDeclaration>(declarations[0].get(), "zero1 proto"));
    const SymbolId zero2 = *model.declarationSymbol(
        asNode<FunctionDeclaration>(declarations[1].get(), "zero2 proto"));
    const SymbolId add = *model.declarationSymbol(
        asNode<FunctionDeclaration>(declarations[4].get(), "add proto"));
    check(model.symbolTable().symbol(zero1).parameterTypes.empty() &&
              model.symbolTable().symbol(zero2).parameterTypes.empty() &&
              model.symbolTable().symbol(add).parameterTypes.size() == 2,
          "function signature parameter data mismatch");
    check(*model.declarationSymbol(
              asNode<FunctionDefinition>(declarations[2].get(), "zero1 def")) ==
              zero1 &&
              *model.declarationSymbol(
                  asNode<FunctionDefinition>(declarations[3].get(),
                                             "zero2 def")) == zero2 &&
              *model.declarationSymbol(
                  asNode<FunctionDefinition>(declarations[6].get(),
                                             "add def")) == add,
          "f(), f(void), and repeated compatible prototypes must share symbols");

    const SymbolId even = *model.declarationSymbol(
        asNode<FunctionDeclaration>(declarations[7].get(), "even proto"));
    const SymbolId odd = *model.declarationSymbol(
        asNode<FunctionDeclaration>(declarations[8].get(), "odd proto"));
    check(model.symbolTable().symbol(even).hasDefinition &&
              model.symbolTable().symbol(odd).hasDefinition,
          "indirect recursive calls require eventual definitions");

    const SymbolId unused = *model.declarationSymbol(
        asNode<FunctionDeclaration>(declarations[12].get(), "unused proto"));
    check(!model.symbolTable().symbol(unused).hasDefinition,
          "uncalled prototype must be allowed without a definition");

    std::unordered_set<std::string> calledNames;
    for (const auto &entry : model.expressions())
    {
        const auto *call =
            dynamic_cast<const CallExpression *>(entry.first);
        if (call == nullptr)
            continue;
        check(entry.second.callTarget.has_value(),
              "successful call has no function Symbol ID");
        const Symbol &target =
            model.symbolTable().symbol(*entry.second.callTarget);
        check(target.kind == SymbolKind::FUNCTION && target.hasDefinition,
              "call target is not a defined function");
        if (const auto *id =
                dynamic_cast<const IdentifierExpression *>(call->callee.get()))
            calledNames.insert(id->name);
    }
    check(calledNames.count("zero1") && calledNames.count("zero2") &&
              calledNames.count("add") && calledNames.count("even") &&
              calledNames.count("odd") && calledNames.count("fact"),
          "expected direct/indirect recursive calls were not bound");
}

void testFunctionDiagnostics()
{
    requireError("int f(int x); float f(int x);",
                 "E_SEM_INCOMPATIBLE_FUNCTION_DECLARATION",
                 "incompatible prototypes");
    requireError("int f(int x); float f(int x) { return 1.0; }",
                 "E_SEM_FUNCTION_DEFINITION_MISMATCH",
                 "definition mismatch");
    requireError("int f() { return 1; } int f() { return 2; }",
                 "E_SEM_FUNCTION_REDEFINITION", "duplicate definition");
    requireError(
        "int f(int x, float y) { return x; }\n"
        "int main() { f(1.0, 2); return f(1); }\n",
        "E_SEM_ARGUMENT_TYPE", "argument type");
    requireError(
        "int f(int x, float y) { return x; }\n"
        "int main() { return f(1); }\n",
        "E_SEM_ARGUMENT_COUNT", "argument count");
    requireError("int main() { return missing(); }",
                 "E_SEM_UNDECLARED_FUNCTION",
                 "undeclared function");
    requireError("int external(int x);\n"
                 "int main() { return external(1); }\n",
                 "E_SEM_UNDEFINED_FUNCTION_DEFINITION",
                 "called function lacks definition");
    requireError("int f() { int x = 1; int x = 2; return x; }",
                 "E_SEM_DUPLICATE_DECLARATION", "duplicate local");
    requireError("int x; int x;",
                 "E_SEM_DUPLICATE_DECLARATION", "duplicate global");
    requireError("int x; int x();",
                 "E_SEM_NAME_CONFLICT", "variable/function conflict");
}

void testControlFlowAndReturns()
{
    Fixture fixture = analyzeSource(
        "int loops(int n) {\n"
        "  int i = 0;\n"
        "  while (i < n) { if (i == 2) break; i = i + 1; continue; }\n"
        "  for (int j = 0; j < 3; j = j + 1) { while (1) { continue; } }\n"
        "  return i;\n"
        "}\n"
        "void explicitVoid() { return; }\n"
        "void fallsOffVoid() { if (1) { return; } }\n"
        "int allPaths(int x) { if (x) return 1; else return 2; }\n"
        "float convertedReturn() { return 1; }\n"
        "int doLoop(int x) {\n"
        "  do { if (x) break; x = x - 1; } while (x > 0);\n"
        "  return x;\n"
        "}\n");
    requireSuccess(fixture, "control flow");
    const SemanticModel &model = *fixture.semantic.model;

    const FunctionDefinition &loops = functionAt(fixture, 0, "loops");
    const FunctionDefinition &explicitVoid =
        functionAt(fixture, 1, "explicit void");
    const FunctionDefinition &fallsOff =
        functionAt(fixture, 2, "fallthrough void");
    const FunctionDefinition &allPaths =
        functionAt(fixture, 3, "all paths");
    const FunctionDefinition &converted =
        functionAt(fixture, 4, "converted return");
    const FunctionDefinition &doLoop =
        functionAt(fixture, 5, "do-while loop");

    const FunctionFlowInfo loopsFlow = *model.functionFlow(loops);
    const FunctionFlowInfo explicitFlow = *model.functionFlow(explicitVoid);
    const FunctionFlowInfo fallthroughFlow = *model.functionFlow(fallsOff);
    const FunctionFlowInfo allPathsFlow = *model.functionFlow(allPaths);
    check(!loopsFlow.reachableEnd && !loopsFlow.requiresImplicitVoidReturn &&
              !explicitFlow.reachableEnd &&
              !explicitFlow.requiresImplicitVoidReturn &&
              fallthroughFlow.reachableEnd &&
              fallthroughFlow.requiresImplicitVoidReturn &&
              !allPathsFlow.reachableEnd &&
              !model.functionFlow(doLoop)->reachableEnd,
          "function reachable-end / implicit-void-return information mismatch");

    const ReturnStatement &convertedReturn = asNode<ReturnStatement>(
        converted.body->statements[0].get(), "converted return");
    const ExpressionInfo &returnInfo =
        model.expressionInfo(*convertedReturn.value);
    check(returnInfo.implicitConversion ==
                  ImplicitConversionKind::INT_TO_FLOAT &&
              returnInfo.convertedType == SemanticType::floatType(),
          "return implicit conversion was not recorded");
}

void testParserErrorPlaceholderIsRejected()
{
    ParseResult parsed = Parser("int f() { return 1 + ; }").parse();
    check(parsed.hasErrors(),
          "parser error fixture unexpectedly parsed successfully");
    SemanticAnalyzer analyzer;
    SemanticResult result = analyzer.analyze(*parsed.translationUnit);
    check(!result.success && result.model == nullptr &&
              hasDiagnostic(result, "E_SEM_INVALID_AST"),
          "Semantic Analyzer must reject parser ErrorExpression placeholders");
}

void testControlFlowDiagnostics()
{
    const std::string outside =
        "void f() { break; continue; }";
    Fixture breakContinue = analyzeSource(outside);
    check(!breakContinue.semantic.success &&
              hasDiagnostic(breakContinue.semantic,
                            "E_SEM_BREAK_OUTSIDE_LOOP") &&
              hasDiagnostic(breakContinue.semantic,
                            "E_SEM_CONTINUE_OUTSIDE_LOOP"),
          "break/continue outside loop diagnostics missing");

    requireError("void f() { return 1; }",
                 "E_SEM_RETURN_VALUE_IN_VOID_FUNCTION",
                 "void returns value");
    requireError("int f() { return; }",
                 "E_SEM_RETURN_VALUE_REQUIRED",
                 "non-void bare return");
    requireError("int f() { return 1.0; }",
                 "E_SEM_RETURN_TYPE_MISMATCH",
                 "return narrowing");
    requireError("int f() { if (1) { return 1; } }",
                 "E_SEM_MISSING_RETURN",
                 "missing non-void return path");
    requireError("int f() { return 1; unknown = 2; }",
                 "E_SEM_UNDECLARED_IDENTIFIER",
                 "unreachable code still checked");
}

void testInt64BoundarySemantics()
{
    Fixture fixture = analyzeSource(
        "int f() {\n"
        "  int maxv = 9223372036854775807;\n"
        "  int minv = -9223372036854775808;\n"
        "  int grouped = -(9223372036854775808);\n"
        "  return minv;\n"
        "}\n");
    requireSuccess(fixture, "INT64 boundaries");
    const SemanticModel &model = *fixture.semantic.model;
    const FunctionDefinition &function = functionAt(fixture, 0, "int64");

    const auto *maxValue = std::get_if<std::int64_t>(
        &initializerConstant(
            fixture, localDeclarationAt(function, 0, "max"), "max"));
    check(maxValue != nullptr &&
              *maxValue == std::numeric_limits<std::int64_t>::max(),
          "INT64_MAX constant mismatch");

    const UnaryExpression &direct = asNode<UnaryExpression>(
        localDeclarationAt(function, 1, "min").initializer.get(),
        "direct INT64_MIN");
    const auto *minConstant = std::get_if<std::int64_t>(
        &model.expressionInfo(direct).constantValue);
    check(direct.op == UnaryOperator::NEGATE &&
              minConstant != nullptr &&
              *minConstant == std::numeric_limits<std::int64_t>::min(),
          "direct -(2^63) must form INT64_MIN");

    const UnaryExpression &grouped = asNode<UnaryExpression>(
        localDeclarationAt(function, 2, "grouped").initializer.get(),
        "grouped INT64_MIN");
    const auto *groupedConstant = std::get_if<std::int64_t>(
        &model.expressionInfo(grouped).constantValue);
    check(groupedConstant != nullptr &&
              *groupedConstant == std::numeric_limits<std::int64_t>::min(),
          "-(2^63) grouped form must form INT64_MIN");

    requireError("int f() { return 9223372036854775808; }",
                 "E_SEM_INTEGER_MAGNITUDE_RANGE", "positive 2^63");
    requireError("int f() { return +9223372036854775808; }",
                 "E_SEM_INTEGER_MAGNITUDE_RANGE", "unary plus 2^63");
    requireError("int f() { return 0 - 9223372036854775808; }",
                 "E_SEM_INTEGER_MAGNITUDE_RANGE", "binary subtraction 2^63");
    requireError("int f() { return --9223372036854775808; }",
                 "E_SEM_INTEGER_OVERFLOW", "double negated INT64_MIN");
}

void testFloatConversionBoundaries()
{
    Fixture fixture = analyzeSource(
        "int f() {\n"
        "  int a = (int)3.9;\n"
        "  int b = (int)-3.9;\n"
        "  char c = (char)255.9;\n"
        "  char d = (char)-0.9;\n"
        "  int e = (int)-9223372036854775808.0;\n"
        "  int g = (int)9223372036854774784.0;\n"
        "  return a + b + (int)c + (int)d + e + g;\n"
        "}\n"
        "int dynamicInt(float x) { return (int)x; }\n"
        "char dynamicChar(float x) { return (char)x; }\n");
    requireSuccess(fixture, "float conversions");
    const SemanticModel &model = *fixture.semantic.model;
    const FunctionDefinition &function = functionAt(fixture, 0, "float casts");

    const auto castConstant = [&](std::size_t statementIndex) -> ConstantValue
    {
        const VariableDeclaration &declaration =
            localDeclarationAt(function, statementIndex, "cast declaration");
        return model.expressionInfo(*declaration.initializer).constantValue;
    };
    check(std::get<std::int64_t>(castConstant(0)) == 3 &&
              std::get<std::int64_t>(castConstant(1)) == -3 &&
              std::get<std::uint8_t>(castConstant(2)) == 255 &&
              std::get<std::uint8_t>(castConstant(3)) == 0 &&
              std::get<std::int64_t>(castConstant(4)) ==
                  std::numeric_limits<std::int64_t>::min() &&
              std::get<std::int64_t>(castConstant(5)) ==
                  9223372036854774784LL,
          "constant float conversion values mismatch");

    const FunctionDefinition &dynamicInt =
        functionAt(fixture, 1, "dynamic int cast");
    const CastExpression &dynamicIntCast = asNode<CastExpression>(
        asNode<ReturnStatement>(
            dynamicInt.body->statements[0].get(), "dynamic int return")
            .value.get(),
        "dynamic int cast expression");
    check(model.expressionInfo(dynamicIntCast).explicitCastTarget ==
                  SemanticType::intType() &&
              std::holds_alternative<std::monostate>(
                  model.expressionInfo(dynamicIntCast).constantValue),
          "dynamic cast target/info mismatch");

    const FunctionDefinition &dynamicChar =
        functionAt(fixture, 2, "dynamic char cast");
    const CastExpression &dynamicCharCast = asNode<CastExpression>(
        asNode<ReturnStatement>(
            dynamicChar.body->statements[0].get(), "dynamic char return")
            .value.get(),
        "dynamic char cast expression");
    check(model.expressionInfo(dynamicCharCast).explicitCastTarget ==
                  SemanticType::charType(),
          "dynamic char cast target mismatch");

    const std::vector<std::pair<std::string, std::string>> invalid{
        {"int f() { return (int)9223372036854775808.0; }",
         "E_SEM_FLOAT_TO_INT_RANGE"},
        {"int f() { return (int)(0.0 / 0.0); }",
         "E_SEM_FLOAT_TO_INT_RANGE"},
        {"int f() { return (int)(1.0 / 0.0); }",
         "E_SEM_FLOAT_TO_INT_RANGE"},
        {"char f() { return (char)256.0; }",
         "E_SEM_FLOAT_TO_CHAR_RANGE"},
        {"char f() { return (char)-1.0; }",
         "E_SEM_FLOAT_TO_CHAR_RANGE"},
        {"char f() { return (char)(-1.0 / 0.0); }",
         "E_SEM_FLOAT_TO_CHAR_RANGE"}
    };
    for (const auto &entry : invalid)
        requireError(entry.first, entry.second, "invalid float conversion");
}

void testArrayTypesLengthsAndMetadata()
{
    Fixture fixture = analyzeSource(
        "int globalInt[2 + 3 * 4];\n"
        "float globalFloat['A'];\n"
        "char globalChar[(int)2.9];\n"
        "char globalMax[65536];\n"
        "char globalMin[1];\n"
        "int f(char index) {\n"
        "  int localInt[8];\n"
        "  float localFloat[1];\n"
        "  char localChar[4];\n"
        "  for (int loopArray[5]; ; ) break;\n"
        "  localInt[index] = 7;\n"
        "  localFloat[0] = 1;\n"
        "  return localInt[index];\n"
        "}\n");
    requireSuccess(fixture, "array types and metadata");
    const SemanticModel &model = *fixture.semantic.model;
    const SymbolTable &table = model.symbolTable();

    const auto globalType = [&](std::size_t index) -> SemanticType
    {
        const VariableDeclaration &declaration =
            asNode<VariableDeclaration>(
                fixture.parsed.translationUnit->declarations[index].get(),
                "global array declaration");
        return table.symbol(*model.declarationSymbol(declaration)).type;
    };
    check(globalType(0) ==
                  SemanticType::arrayType(SemanticTypeKind::INT, 14) &&
              globalType(1) ==
                  SemanticType::arrayType(SemanticTypeKind::FLOAT, 65) &&
              globalType(2) ==
                  SemanticType::arrayType(SemanticTypeKind::CHAR, 2) &&
              globalType(3) ==
                  SemanticType::arrayType(SemanticTypeKind::CHAR, 65536) &&
              globalType(4) ==
                  SemanticType::arrayType(SemanticTypeKind::CHAR, 1),
          "global array element kinds or lengths mismatch");

    const VariableDeclaration &globalInt = asNode<VariableDeclaration>(
        fixture.parsed.translationUnit->declarations[0].get(),
        "globalInt");
    const ExpressionInfo &intLengthInfo =
        model.expressionInfo(*globalInt.array->length);
    check(intLengthInfo.type == SemanticType::intType() &&
              intLengthInfo.constantValue == ConstantValue{std::int64_t{14}},
          "array length expression must preserve constant evaluation");

    const VariableDeclaration &globalFloat = asNode<VariableDeclaration>(
        fixture.parsed.translationUnit->declarations[1].get(),
        "globalFloat");
    const ExpressionInfo &charLengthInfo =
        model.expressionInfo(*globalFloat.array->length);
    check(charLengthInfo.implicitConversion ==
                  ImplicitConversionKind::CHAR_TO_INT &&
              charLengthInfo.convertedType == SemanticType::intType(),
          "char array length must record CHAR_TO_INT conversion");

    const FunctionDefinition &function = functionAt(fixture, 5, "array f");
    const SemanticModel &constModel = model;
    const auto localId = [&](std::size_t statementIndex) -> SymbolId
    {
        return *constModel.declarationSymbol(
            localDeclarationAt(function, statementIndex, "local array"));
    };
    check(table.symbol(localId(0)).type ==
                  SemanticType::arrayType(SemanticTypeKind::INT, 8) &&
              table.symbol(localId(1)).type ==
                  SemanticType::arrayType(SemanticTypeKind::FLOAT, 1) &&
              table.symbol(localId(2)).type ==
                  SemanticType::arrayType(SemanticTypeKind::CHAR, 4),
          "local array metadata mismatch");

    const ForStatement &loop = asNode<ForStatement>(
        &statementAt(*function.body, 3, "array for loop"),
        "array for loop");
    const VariableDeclaration &loopArray =
        *loop.initializer.declaration;
    const SymbolId loopArrayId = *model.declarationSymbol(loopArray);
    check(loop.initializer.kind == ForInitializer::Kind::DECLARATION &&
              table.symbol(loopArrayId).kind == SymbolKind::LOCAL_VARIABLE &&
              table.symbol(loopArrayId).type ==
                  SemanticType::arrayType(SemanticTypeKind::INT, 5) &&
              table.symbol(loopArrayId).ownerFunction ==
                  *model.declarationSymbol(function),
          "for array declaration metadata mismatch");

    const AssignmentExpression &intStore = asNode<AssignmentExpression>(
        &expressionStatementAt(function, 4, "array element store"),
        "array element store");
    const SubscriptExpression &intSubscript =
        asNode<SubscriptExpression>(intStore.target.get(), "int subscript");
    const ExpressionInfo &intSubscriptInfo =
        model.expressionInfo(intSubscript);
    check(intSubscriptInfo.type == SemanticType::intType() &&
              intSubscriptInfo.isLValue &&
              intSubscriptInfo.arrayAccess &&
              intSubscriptInfo.arrayAccess->arraySymbol == localId(0) &&
              !intSubscriptInfo.referencedSymbol,
          "array element read must be a typed lvalue tied to the array symbol");
    const ExpressionInfo &charIndexInfo =
        model.expressionInfo(*intSubscript.index);
    check(charIndexInfo.implicitConversion ==
                  ImplicitConversionKind::CHAR_TO_INT &&
              charIndexInfo.convertedType == SemanticType::intType(),
          "char subscript must be widened to int");
    check(model.expressionInfo(intStore).type == SemanticType::intType() &&
              !model.expressionInfo(intStore).isLValue,
          "array element assignment result metadata mismatch");

    const AssignmentExpression &floatStore = asNode<AssignmentExpression>(
        &expressionStatementAt(function, 5, "float array element store"),
        "float array element store");
    check(model.expressionInfo(*floatStore.target).type ==
                  SemanticType::floatType() &&
              model.expressionInfo(floatStore).type ==
                  SemanticType::floatType() &&
              model.expressionInfo(*floatStore.value).implicitConversion ==
                  ImplicitConversionKind::INT_TO_FLOAT,
          "array element assignment must reuse scalar conversion rules");
}

void testArrayLengthAndElementDiagnostics()
{
    const std::pair<const char *, const char *> invalid[]{{
        "int a[0];", "E_SEM_ARRAY_LENGTH_RANGE"},{
        "int a[65537];", "E_SEM_ARRAY_LENGTH_RANGE"},{
        "int a[-1];", "E_SEM_ARRAY_LENGTH_RANGE"},{
        "int a[1.0];", "E_SEM_ARRAY_LENGTH_TYPE"},{
        "int n; int a[n];", "E_SEM_ARRAY_LENGTH_NOT_CONSTANT"},{
        "int f() { int a[f()]; return 0; }",
        "E_SEM_ARRAY_LENGTH_NOT_CONSTANT"},{
        "int n; int a[(n = 2)];",
        "E_SEM_ARRAY_LENGTH_NOT_CONSTANT"},{
        "int a[1 / 0];", "E_SEM_ARRAY_LENGTH_NOT_CONSTANT"},{
        "int a[9223372036854775807 + 1];",
        "E_SEM_ARRAY_LENGTH_NOT_CONSTANT"},{
        "int a[-9223372036854775808 / -1];",
        "E_SEM_ARRAY_LENGTH_NOT_CONSTANT"},{
        "void a[2];", "E_SEM_ARRAY_ELEMENT_TYPE"},{
        "int f() { void a[2]; return 0; }",
        "E_SEM_ARRAY_ELEMENT_TYPE"}
    };
    for (const auto &entry : invalid)
        requireError(entry.first, entry.second, "invalid array declaration");

    Fixture multiple = analyzeSource(
        "int badRange[0];\n"
        "int n;\n"
        "int badConstant[n];\n"
        "void badElement[2];\n"
        "int stillAnalyzed[4];\n");
    check(!multiple.semantic.success && multiple.semantic.model == nullptr &&
              hasDiagnostic(multiple.semantic,
                            "E_SEM_ARRAY_LENGTH_RANGE") &&
              hasDiagnostic(multiple.semantic,
                            "E_SEM_ARRAY_LENGTH_NOT_CONSTANT") &&
              hasDiagnostic(multiple.semantic,
                            "E_SEM_ARRAY_ELEMENT_TYPE"),
          "semantic analysis must continue collecting independent array errors");
}

void testArraySubscriptsAndIndexDiagnostics()
{
    Fixture fixture = analyzeSource(
        "float fa[4];\n"
        "int ia[4];\n"
        "int f(float x, char ci, int i) {\n"
        "  fa[ci] = 2;\n"
        "  fa[(int)x] = 3;\n"
        "  ia[i + 1] = ci;\n"
        "  ia[(char)2] = 4;\n"
        "  return ia[i];\n"
        "}\n");
    requireSuccess(fixture, "array subscript conversions");
    const SemanticModel &model = *fixture.semantic.model;
    const FunctionDefinition &function = functionAt(fixture, 2, "subscript f");
    const AssignmentExpression &charIndexStore =
        asNode<AssignmentExpression>(
            &expressionStatementAt(function, 0, "fa[ci]"),
            "fa[ci]");
    const SubscriptExpression &charIndexed =
        asNode<SubscriptExpression>(charIndexStore.target.get(), "fa[ci]");
    check(model.expressionInfo(charIndexed).type ==
                  SemanticType::floatType() &&
              model.expressionInfo(*charIndexed.index).implicitConversion ==
                  ImplicitConversionKind::CHAR_TO_INT &&
              model.expressionInfo(*charIndexStore.value).implicitConversion ==
                  ImplicitConversionKind::INT_TO_FLOAT &&
              model.expressionInfo(charIndexStore).type ==
                  SemanticType::floatType(),
          "char index and float element assignment conversion mismatch");

    const AssignmentExpression &castIndexStore =
        asNode<AssignmentExpression>(
            &expressionStatementAt(function, 1, "fa[(int)x]"),
            "fa[(int)x]");
    const SubscriptExpression &castIndexed =
        asNode<SubscriptExpression>(castIndexStore.target.get(), "fa cast index");
    check(model.expressionInfo(*castIndexed.index).type ==
                  SemanticType::intType() &&
              castIndexed.index->kind == NodeKind::CAST_EXPRESSION,
          "explicit float-to-int cast must be accepted as a dynamic index");

    const ReturnStatement &returned = asNode<ReturnStatement>(
        &statementAt(*function.body, 4, "dynamic array return"),
        "dynamic array return");
    check(model.expressionInfo(*returned.value).type ==
                  SemanticType::intType() &&
              model.expressionInfo(*returned.value).isLValue,
          "dynamic array read type/lvalue mismatch");

    Fixture nonFoldable = analyzeSource(
        "int f() {\n"
        "  int a[2];\n"
        "  int x = a[9223372036854775807 + 1];\n"
        "  return a[1 / 0];\n"
        "}\n");
    requireSuccess(nonFoldable,
                   "unsafe constant folding must remain dynamic");

    const std::pair<const char *, const char *> invalid[]{
        {"int f() { int a[2]; return a[1.0]; }",
         "E_SEM_ARRAY_INDEX_NOT_INTEGER"},
        {"int f() { int a[2]; int b[2]; return a[b]; }",
         "E_SEM_ARRAY_INDEX_NOT_INTEGER"},
        {"void g() {} int f() { int a[2]; return a[g()]; }",
         "E_SEM_ARRAY_INDEX_NOT_INTEGER"},
        {"int f() { int a[3]; return a[-1]; }",
         "E_SEM_ARRAY_INDEX_OUT_OF_BOUNDS"},
        {"int f() { int a[3]; return a[3]; }",
         "E_SEM_ARRAY_INDEX_OUT_OF_BOUNDS"},
        {"int f() { int a[3]; return a[1 + 2]; }",
         "E_SEM_ARRAY_INDEX_OUT_OF_BOUNDS"},
        {"int f() { int a[3]; return a[(int)3.9]; }",
         "E_SEM_ARRAY_INDEX_OUT_OF_BOUNDS"},
        {"int f() { int a[3]; return a[-9223372036854775808]; }",
         "E_SEM_ARRAY_INDEX_OUT_OF_BOUNDS"},
        {"int f() { int a[2]; a[0] = 1.5; return 0; }",
         "E_SEM_INCOMPATIBLE_ASSIGNMENT"}
    };
    for (const auto &entry : invalid)
        requireError(entry.first, entry.second, "invalid array subscript");
}

void testArrayMisuseDiagnostics()
{
    const std::pair<const char *, const char *> invalid[]{
        {"void f() { int a[2]; a = 1; }",
         "E_SEM_ARRAY_WHOLE_ASSIGNMENT"},
        {"int f() { int a[2]; int x = a; return x; }",
         "E_SEM_ARRAY_AS_SCALAR"},
        {"int f() { int a[2]; return a + 1; }",
         "E_SEM_ARRAY_AS_SCALAR"},
        {"void g(int x); void f() { int a[2]; g(a); }",
         "E_SEM_ARRAY_AS_SCALAR"},
        {"int f() { int a[2]; return a; }",
         "E_SEM_ARRAY_AS_SCALAR"},
        {"int f() { int x; return x[0]; }",
         "E_SEM_ARRAY_BASE_NOT_ARRAY"},
        {"int g() { return 1; } int f() { return g()[0]; }",
         "E_SEM_ARRAY_BASE_NOT_ARRAY"}
    };
    for (const auto &entry : invalid)
        requireError(entry.first, entry.second, "array misuse");

    Fixture arrayReturn = analyzeSource(
        "int data[2];\n"
        "int main() { return data; }\n");
    check(!arrayReturn.semantic.success &&
              arrayReturn.semantic.model == nullptr &&
              diagnosticCount(
                  arrayReturn.semantic, "E_SEM_ARRAY_AS_SCALAR") == 1 &&
              !hasDiagnostic(
                  arrayReturn.semantic, "E_SEM_RETURN_TYPE_MISMATCH") &&
              arrayReturn.semantic.diagnostics.size() == 1,
          "array return must not cascade into return type mismatch");

    Fixture arrayAssignment = analyzeSource(
        "int f() { int a[2]; int x = 1; x = a; return x; }\n");
    check(!arrayAssignment.semantic.success &&
              diagnosticCount(
                  arrayAssignment.semantic,
                  "E_SEM_ARRAY_AS_SCALAR") == 1 &&
              !hasDiagnostic(
                  arrayAssignment.semantic,
                  "E_SEM_INCOMPATIBLE_ASSIGNMENT") &&
              arrayAssignment.semantic.diagnostics.size() == 1,
          "array assignment RHS must retain only array-as-scalar diagnostic");

    Fixture arrayArithmetic = analyzeSource(
        "int f() { int a[2]; return a + 1; }\n");
    check(!arrayArithmetic.semantic.success &&
              diagnosticCount(
                  arrayArithmetic.semantic,
                  "E_SEM_ARRAY_AS_SCALAR") == 1 &&
              !hasDiagnostic(
                  arrayArithmetic.semantic, "E_SEM_INVALID_BINARY_OPERATOR") &&
              !hasDiagnostic(
                  arrayArithmetic.semantic, "E_SEM_RETURN_TYPE_MISMATCH") &&
              arrayArithmetic.semantic.diagnostics.size() == 1,
          "array arithmetic must retain only array-as-scalar diagnostic");

    Fixture ordinaryReturnMismatch = analyzeSource(
        "int f() { return 1.0; }\n");
    check(!ordinaryReturnMismatch.semantic.success &&
              diagnosticCount(
                  ordinaryReturnMismatch.semantic,
                  "E_SEM_RETURN_TYPE_MISMATCH") == 1 &&
              !hasDiagnostic(
                  ordinaryReturnMismatch.semantic,
                  "E_SEM_ARRAY_AS_SCALAR"),
          "ordinary return type mismatch must still be reported");

    Fixture independentErrors = analyzeSource(
        "int f() { int a[2]; return a + missing; }\n");
    check(!independentErrors.semantic.success &&
              diagnosticCount(
                  independentErrors.semantic,
                  "E_SEM_ARRAY_AS_SCALAR") == 1 &&
              diagnosticCount(
                  independentErrors.semantic,
                  "E_SEM_UNDECLARED_IDENTIFIER") == 1 &&
              !hasDiagnostic(
                  independentErrors.semantic,
                  "E_SEM_RETURN_TYPE_MISMATCH") &&
              independentErrors.semantic.diagnostics.size() == 2,
          "independent array and identifier errors must both be reported");
}

void testArrayScopesAndShadowing()
{
    Fixture fixture = analyzeSource(
        "int a[4];\n"
        "int f() {\n"
        "  int outer[2];\n"
        "  { float outer[3]; outer[1] = 2; }\n"
        "  { char a[2]; a[0] = 'x'; }\n"
        "  for (int i = 0; i < 1; i = i + 1) {\n"
        "    int loopArray[1];\n"
        "    loopArray[0] = i;\n"
        "  }\n"
        "  return outer[1];\n"
        "}\n");
    requireSuccess(fixture, "array scopes and shadowing");
    const SemanticModel &model = *fixture.semantic.model;
    std::unordered_set<SymbolId> arrayIds;
    std::unordered_set<SymbolId> outerIds;
    for (const Symbol &symbol : model.symbolTable().symbols())
    {
        if (!isArrayType(symbol.type))
            continue;
        check(arrayIds.insert(symbol.id).second,
              "shadowing arrays must keep distinct SymbolIds");
        if (symbol.name == "outer")
            outerIds.insert(symbol.id);
    }
    check(arrayIds.size() == 5 && outerIds.size() == 2,
          "expected global, outer, shadowed outer, shadowed a and loop arrays");
    check(!model.symbolTable().lookup("i").has_value() &&
              !model.symbolTable().lookup("loopArray").has_value(),
          "for-scoped array declarations must not escape their scope");
}

void testArrayMemoryBudgets()
{
    std::string globalExact;
    for (int i = 0; i < 16; ++i)
        globalExact += "int g" + std::to_string(i) + "[65536];\n";
    Fixture globalFixture = analyzeSource(globalExact);
    requireSuccess(globalFixture, "exact 8 MiB global arrays");
    Fixture globalWithScalar =
        analyzeSource(globalExact + "int scalarGlobal;\n");
    requireSuccess(globalWithScalar,
                   "global scalar is excluded from array budget");
    requireError(globalExact + "char overflow[1];\n",
                 "E_SEM_ARRAY_MEMORY_LIMIT",
                 "global arrays over 8 MiB");

    Fixture localExact = analyzeSource(
        "int f() { int a[65536]; float b[65536]; int scalar; return 0; }");
    requireSuccess(localExact, "exact 1 MiB local arrays");
    Fixture independentFunctions = analyzeSource(
        "int f() { int a[65536]; float b[65536]; return 0; }\n"
        "int g() { int c[65536]; float d[65536]; return 0; }\n");
    requireSuccess(independentFunctions,
                   "local array budgets are independent per function");
    requireError(
        "int f() { int a[65536]; float b[65536]; char overflow[1]; return 0; }",
        "E_SEM_ARRAY_MEMORY_LIMIT", "local arrays over 1 MiB");

    std::string charLocals;
    for (int i = 0; i < 16; ++i)
        charLocals += "char c" + std::to_string(i) + "[65536]; ";
    Fixture charFixture = analyzeSource(
        "int f() { " + charLocals + "return 0; }");
    requireSuccess(charFixture, "exact 1 MiB char arrays");
    requireError(
        "int f() { " + charLocals + "int overflow[1]; return 0; }",
        "E_SEM_ARRAY_MEMORY_LIMIT", "char arrays plus int over 1 MiB");
}

void testArrayBudgetScopeCounting()
{
    Fixture loopExact = analyzeSource(
        "int f() {\n"
        "  int outside[65536];\n"
        "  while (1) { int inside[65536]; }\n"
        "  return 0;\n"
        "}\n");
    requireSuccess(loopExact, "loop-body array counted once");
    requireError(
        "int f() {\n"
        "  int outside[65536];\n"
        "  while (1) { int inside[65536]; char over[1]; }\n"
        "  return 0;\n"
        "}\n",
        "E_SEM_ARRAY_MEMORY_LIMIT", "loop-body arrays exceed budget");

    Fixture forExact = analyzeSource(
        "int f() {\n"
        "  int base[65536];\n"
        "  for (int loop[65536]; ; ) break;\n"
        "  return 0;\n"
        "}\n");
    requireSuccess(forExact, "for-initializer array budget");
    requireError(
        "int f() {\n"
        "  int base[65536];\n"
        "  for (int loop[65536]; ; ) break;\n"
        "  char over[1];\n"
        "  return 0;\n"
        "}\n",
        "E_SEM_ARRAY_MEMORY_LIMIT", "for-initializer array over budget");

    requireError(
        "int f(int condition) {\n"
        "  int base[65536];\n"
        "  if (condition) { int left[65536]; }\n"
        "  else { int right[65536]; }\n"
        "  return 0;\n"
        "}\n",
        "E_SEM_ARRAY_MEMORY_LIMIT",
        "mutually exclusive branches both consume budget");
    requireError(
        "int f() {\n"
        "  int base[65536];\n"
        "  { int nested[65536]; char over[1]; }\n"
        "  return 0;\n"
        "}\n",
        "E_SEM_ARRAY_MEMORY_LIMIT", "nested block arrays consume budget");
    requireError(
        "int f() {\n"
        "  return 0;\n"
        "  int first[65536];\n"
        "  int second[65536];\n"
        "  char over[1];\n"
        "}\n",
        "E_SEM_ARRAY_MEMORY_LIMIT",
        "unreachable local arrays still consume budget");
}

void testComprehensiveProgram()
{
    Fixture fixture = analyzeSource(
        "int seed = 2;\n"
        "int factorial(int n);\n"
        "int factorial(int n) {\n"
        "  if (n <= 1) { return 1; }\n"
        "  return n * factorial(n - 1);\n"
        "}\n"
        "int compute(int limit) {\n"
        "  int total = seed;\n"
        "  { float scale = 1.5; int truncated = (int)scale; total = total + truncated; }\n"
        "  for (int i = 0; i < limit; i = i + 1) { total = total + i; }\n"
        "  while (total > 100) { total = total - 100; }\n"
        "  if (total > 0) total = total + 1; else total = 0;\n"
        "  return total + factorial(4);\n"
        "}\n"
        "int main(void) {\n"
        "  return compute(seed);\n"
        "}\n");
    requireSuccess(fixture, "comprehensive semantic program");
    const SemanticModel &model = *fixture.semantic.model;
    check(fixture.parsed.translationUnit->declarations.size() == 5,
          "comprehensive declaration count mismatch");
    check(model.symbolTable().symbols().size() == 10,
          "comprehensive symbol table count mismatch");
    check(!model.expressions().empty(),
          "comprehensive SemanticModel has no expression records");

    bool hasRecursiveCall = false;
    for (const auto &entry : model.expressions())
    {
        const auto *call =
            dynamic_cast<const CallExpression *>(entry.first);
        if (call == nullptr)
            continue;
        if (const auto *id =
                dynamic_cast<const IdentifierExpression *>(call->callee.get()))
        {
            if (id->name == "factorial")
                hasRecursiveCall = true;
        }
    }
    check(hasRecursiveCall,
          "comprehensive model did not bind recursive factorial call");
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
        {"symbol scopes and self-initialization",
         testSymbolScopesAndSelfInitialization},
        {"duplicate declarations and for scope",
         testDuplicateDeclarationsAndForScope},
        {"promotion, conversions and expressions",
         testTypePromotionConversionsAndExpressions},
        {"invalid types and conversions", testInvalidTypesAndConversions},
        {"functions, recursion and definitions",
         testFunctionsRecursionAndDefinitions},
        {"function diagnostics", testFunctionDiagnostics},
        {"control flow and returns", testControlFlowAndReturns},
        {"control flow diagnostics", testControlFlowDiagnostics},
        {"parser error placeholder rejection",
         testParserErrorPlaceholderIsRejected},
        {"INT64 boundary semantics", testInt64BoundarySemantics},
        {"float conversion boundaries", testFloatConversionBoundaries},
        {"array types, lengths and metadata",
         testArrayTypesLengthsAndMetadata},
        {"array length and element diagnostics",
         testArrayLengthAndElementDiagnostics},
        {"array subscripts and index diagnostics",
         testArraySubscriptsAndIndexDiagnostics},
        {"array misuse diagnostics", testArrayMisuseDiagnostics},
        {"array scopes and shadowing", testArrayScopesAndShadowing},
        {"array memory budgets", testArrayMemoryBudgets},
        {"array budget scope counting", testArrayBudgetScopeCounting},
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
            std::cout << "PASS cfront semantic: " << test.name << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront semantic: " << test.name
                      << ": " << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, " << passed
              << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
