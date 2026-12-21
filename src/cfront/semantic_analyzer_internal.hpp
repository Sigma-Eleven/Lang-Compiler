#pragma once

#include "cfront/semantic_analyzer.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

namespace cfront::detail
{

struct ControlFlow
{
    bool fallsThrough = true;
    bool canBreak = false;
    bool canContinue = false;
};

class SemanticAnalysisContext
{
public:
    SemanticResult run(const TranslationUnit &unit);

private:
    SemanticModel model_;
    DiagnosticList diagnostics_;

    std::optional<SymbolId> currentFunction_;
    SemanticType currentReturnType_ = SemanticType::errorType();
    const FunctionDefinition *currentDefinition_ = nullptr;
    int loopDepth_ = 0;
    std::uint64_t globalArrayBytes_ = 0;
    std::uint64_t localArrayBytes_ = 0;

    std::unordered_map<SymbolId, std::vector<SourceSpan>> callSites_;

    void report(const char *code, std::string message,
                const SourceSpan &span);

    void analyzeGlobalDeclarations(const TranslationUnit &unit);
    SymbolId analyzeFunctionDeclaration(
        const FunctionDeclaration &declaration);
    SymbolId analyzeFunctionDefinition(
        const FunctionDefinition &definition);
    SymbolId registerFunction(
        const FunctionSignature &signature, bool isDefinition,
        const SourceSpan &span);
    void validateParameterList(
        const FunctionSignature &signature, bool checkDuplicateNames);
    bool signaturesCompatible(
        const Symbol &symbol, const FunctionSignature &signature) const;
    void analyzeFunctionBody(
        const FunctionDefinition &definition, SymbolId functionId);
    void analyzeGlobalVariable(const VariableDeclaration &declaration);
    void validateVariableType(
        const VariableDeclaration &declaration, SemanticType &type);
    std::optional<std::uint32_t> analyzeArrayLength(
        const Expression &lengthExpression);
    bool accountArrayBudget(
        SemanticType type, bool global, const SourceSpan &span);

    void declareParameter(
        const ParameterDeclaration &parameter, SymbolId functionId);
    SemanticType declareLocalVariable(
        const VariableDeclaration &declaration,
        std::optional<SymbolId> ownerFunction);

    ControlFlow analyzeStatement(const Statement &statement);
    ControlFlow analyzeBlock(
        const BlockStatement &block, bool createScope);
    ControlFlow analyzeIf(const IfStatement &statement);
    ControlFlow analyzeWhile(const WhileStatement &statement);
    ControlFlow analyzeDoWhile(const DoWhileStatement &statement);
    ControlFlow analyzeFor(const ForStatement &statement);
    ControlFlow analyzeReturn(const ReturnStatement &statement);
    ControlFlow analyzeBreak(const BreakStatement &statement);
    ControlFlow analyzeContinue(const ContinueStatement &statement);
    void analyzeExpressionStatement(const ExpressionStatement &statement);
    void analyzeLocalDeclarationStatement(
        const VariableDeclarationStatement &statement);

    SemanticType analyzeExpression(const Expression &expression);
    SemanticType analyzeLiteral(const Expression &expression);
    SemanticType analyzeIdentifier(const IdentifierExpression &identifier);
    SemanticType analyzeUnary(const UnaryExpression &unary);
    SemanticType analyzeBinary(const BinaryExpression &binary);
    SemanticType analyzeAssignment(const AssignmentExpression &assignment);
    SemanticType analyzeCast(const CastExpression &cast);
    SemanticType analyzeCall(const CallExpression &call);
    SemanticType analyzeSubscript(const SubscriptExpression &subscript);

    std::optional<SemanticType> analyzeCondition(
        const Expression &expression, const char *context);
    bool applyImplicitConversion(
        const Expression &expression, SemanticType target,
        const char *diagnosticCode, const SourceSpan &diagnosticSpan,
        bool reportVoidAsValue);
    void storeExpressionInfo(
        const Expression &expression, ExpressionInfo info);

    ConstantValue convertConstant(
        const ConstantValue &value, SemanticType source,
        SemanticType target) const;
    ConstantValue evaluateUnaryConstant(
        UnaryOperator op, const ConstantValue &operand,
        SemanticType operandType, SemanticType resultType) const;
    ConstantValue evaluateBinaryConstant(
        BinaryOperator op, const ConstantValue &left,
        const ConstantValue &right, SemanticType operandType,
        SemanticType resultType) const;
    ConstantValue evaluateCastConstant(
        const ConstantValue &operand, SemanticType source,
        SemanticType target, bool &valid) const;

    void checkCalledFunctionsHaveDefinitions();
    bool hasErrors() const noexcept;
};

}
