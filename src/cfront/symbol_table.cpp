#include "cfront/symbol_table.hpp"

#include <utility>

namespace cfront
{

const char *symbolKindName(SymbolKind kind) noexcept
{
    switch (kind)
    {
    case SymbolKind::GLOBAL_VARIABLE: return "global variable";
    case SymbolKind::LOCAL_VARIABLE: return "local variable";
    case SymbolKind::PARAMETER: return "parameter";
    case SymbolKind::FUNCTION: return "function";
    }
    return "symbol";
}

SymbolTable::SymbolTable()
{
    scopes_.push_back(Scope{0, std::nullopt, {}});
}

ScopeId SymbolTable::currentScope() const noexcept
{
    return currentScope_;
}

ScopeId SymbolTable::pushScope()
{
    const ScopeId id = scopes_.size();
    scopes_.push_back(Scope{id, currentScope_, {}});
    currentScope_ = id;
    return id;
}

bool SymbolTable::popScope()
{
    const std::optional<ScopeId> parent = scopes_[currentScope_].parent;
    if (!parent)
        return false;
    currentScope_ = *parent;
    return true;
}

std::optional<SymbolId> SymbolTable::lookupInCurrentScope(
    const std::string &name) const
{
    const Scope &scope = scopes_[currentScope_];
    const auto it = scope.names.find(name);
    if (it == scope.names.end())
        return std::nullopt;
    return it->second;
}

std::optional<SymbolId> SymbolTable::lookup(const std::string &name) const
{
    std::optional<ScopeId> scopeId = currentScope_;
    while (scopeId)
    {
        const Scope &scope = scopes_[*scopeId];
        const auto it = scope.names.find(name);
        if (it != scope.names.end())
            return it->second;
        scopeId = scope.parent;
    }
    return std::nullopt;
}

SymbolId SymbolTable::createSymbol(
    std::string name, SymbolKind kind, SemanticType type,
    SourceSpan declarationSpan, std::optional<SymbolId> ownerFunction)
{
    const SymbolId id = static_cast<SymbolId>(symbols_.size()) + 1U;
    symbols_.push_back(
        Symbol{id, std::move(name), kind, type, declarationSpan,
               currentScope_, ownerFunction, {}, false});
    return id;
}

void SymbolTable::bind(
    ScopeId scopeId, const std::string &name, SymbolId symbolId)
{
    scopes_.at(scopeId).names[name] = symbolId;
}

const Symbol &SymbolTable::symbol(SymbolId id) const
{
    return symbols_.at(static_cast<std::size_t>(id - 1U));
}

Symbol &SymbolTable::symbol(SymbolId id)
{
    return symbols_.at(static_cast<std::size_t>(id - 1U));
}

std::optional<SymbolId> SymbolTable::findGlobal(
    const std::string &name) const
{
    const Scope &global = scopes_.front();
    const auto it = global.names.find(name);
    if (it == global.names.end())
        return std::nullopt;
    return it->second;
}

const std::vector<Scope> &SymbolTable::scopes() const noexcept
{
    return scopes_;
}

const std::vector<Symbol> &SymbolTable::symbols() const noexcept
{
    return symbols_;
}

}
