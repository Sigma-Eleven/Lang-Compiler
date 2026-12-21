#include "cfront/semantic_model.hpp"

#include <utility>

namespace cfront
{

const SymbolTable &SemanticModel::symbolTable() const noexcept
{
    return symbolTable_;
}

SymbolTable &SemanticModel::symbolTable() noexcept
{
    return symbolTable_;
}

void SemanticModel::recordDeclarationSymbol(
    const AstNode &node, SymbolId symbolId)
{
    declarationSymbols_[&node] = symbolId;
}

std::optional<SymbolId> SemanticModel::declarationSymbol(
    const AstNode &node) const
{
    const auto it = declarationSymbols_.find(&node);
    if (it == declarationSymbols_.end())
        return std::nullopt;
    return it->second;
}

void SemanticModel::recordExpressionInfo(
    const Expression &node, ExpressionInfo info)
{
    expressions_[&node] = std::move(info);
}

const ExpressionInfo &SemanticModel::expressionInfo(
    const Expression &node) const
{
    return expressions_.at(&node);
}

bool SemanticModel::hasExpressionInfo(
    const Expression &node) const noexcept
{
    return expressions_.find(&node) != expressions_.end();
}

const std::unordered_map<const Expression *, ExpressionInfo> &
SemanticModel::expressions() const noexcept
{
    return expressions_;
}

void SemanticModel::recordStatementFlow(
    const Statement &node, ControlFlowInfo info)
{
    statementFlows_[&node] = info;
}

std::optional<ControlFlowInfo> SemanticModel::statementFlow(
    const Statement &node) const
{
    const auto it = statementFlows_.find(&node);
    if (it == statementFlows_.end())
        return std::nullopt;
    return it->second;
}

void SemanticModel::recordFunctionFlow(
    const FunctionDefinition &node, FunctionFlowInfo info)
{
    functionFlows_[&node] = info;
}

std::optional<FunctionFlowInfo> SemanticModel::functionFlow(
    const FunctionDefinition &node) const
{
    const auto it = functionFlows_.find(&node);
    if (it == functionFlows_.end())
        return std::nullopt;
    return it->second;
}

}
