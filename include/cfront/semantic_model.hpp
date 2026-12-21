#pragma once

#include "cfront/ast.hpp"
#include "cfront/semantic_types.hpp"
#include "cfront/symbol_table.hpp"

#include <cstdint>
#include <optional>
#include <unordered_map>
#include <variant>

namespace cfront
{

using ConstantValue = std::variant<
    std::monostate,
    std::int64_t,
    double,
    std::uint8_t>;

struct ArrayAccessInfo
{
    SymbolId arraySymbol = 0;
};

struct ExpressionInfo
{
    SemanticType type = SemanticType::errorType();
    SemanticType convertedType = SemanticType::errorType();
    bool isLValue = false;
    bool shortCircuit = false;
    std::optional<SymbolId> referencedSymbol;
    std::optional<SymbolId> callTarget;
    ImplicitConversionKind implicitConversion = ImplicitConversionKind::NONE;
    std::optional<SemanticType> explicitCastTarget;
    ConstantValue constantValue;
    std::optional<ArrayAccessInfo> arrayAccess;
};

struct ControlFlowInfo
{
    bool fallsThrough = true;
    bool canBreak = false;
    bool canContinue = false;
};

struct FunctionFlowInfo
{
    bool reachableEnd = true;
    bool requiresImplicitVoidReturn = false;
};

// SemanticModel uses AST node addresses as keys. The TranslationUnit supplied
// to SemanticAnalyzer::analyze must outlive this model and must not be moved.
class SemanticModel
{
public:
    const SymbolTable &symbolTable() const noexcept;
    SymbolTable &symbolTable() noexcept;

    void recordDeclarationSymbol(const AstNode &node, SymbolId symbolId);
    std::optional<SymbolId> declarationSymbol(const AstNode &node) const;

    void recordExpressionInfo(const Expression &node, ExpressionInfo info);
    const ExpressionInfo &expressionInfo(const Expression &node) const;
    bool hasExpressionInfo(const Expression &node) const noexcept;
    const std::unordered_map<const Expression *, ExpressionInfo> &
    expressions() const noexcept;

    void recordStatementFlow(const Statement &node, ControlFlowInfo info);
    std::optional<ControlFlowInfo> statementFlow(
        const Statement &node) const;

    void recordFunctionFlow(
        const FunctionDefinition &node, FunctionFlowInfo info);
    std::optional<FunctionFlowInfo> functionFlow(
        const FunctionDefinition &node) const;

private:
    SymbolTable symbolTable_;
    std::unordered_map<const AstNode *, SymbolId> declarationSymbols_;
    std::unordered_map<const Expression *, ExpressionInfo> expressions_;
    std::unordered_map<const Statement *, ControlFlowInfo> statementFlows_;
    std::unordered_map<const FunctionDefinition *, FunctionFlowInfo>
        functionFlows_;
};

}
