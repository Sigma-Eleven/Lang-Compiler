#pragma once

#include "cfront/semantic_types.hpp"
#include "cfront/source_location.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace cfront
{

using SymbolId = std::uint64_t;
using ScopeId = std::size_t;

enum class SymbolKind
{
    GLOBAL_VARIABLE,
    LOCAL_VARIABLE,
    PARAMETER,
    FUNCTION
};

const char *symbolKindName(SymbolKind kind) noexcept;

struct Symbol
{
    SymbolId id = 0;
    std::string name;
    SymbolKind kind = SymbolKind::LOCAL_VARIABLE;
    SemanticType type = SemanticType::errorType();
    SourceSpan declarationSpan;
    ScopeId scopeId = 0;
    std::optional<SymbolId> ownerFunction;

    // Function-only metadata.
    std::vector<SemanticType> parameterTypes;
    bool hasDefinition = false;
};

struct Scope
{
    ScopeId id = 0;
    std::optional<ScopeId> parent;
    std::unordered_map<std::string, SymbolId> names;
};

class SymbolTable
{
public:
    SymbolTable();

    ScopeId currentScope() const noexcept;
    ScopeId pushScope();
    bool popScope();

    std::optional<SymbolId> lookupInCurrentScope(
        const std::string &name) const;
    std::optional<SymbolId> lookup(const std::string &name) const;

    SymbolId createSymbol(
        std::string name, SymbolKind kind, SemanticType type,
        SourceSpan declarationSpan, std::optional<SymbolId> ownerFunction);
    void bind(ScopeId scopeId, const std::string &name, SymbolId symbolId);

    const Symbol &symbol(SymbolId id) const;
    Symbol &symbol(SymbolId id);
    std::optional<SymbolId> findGlobal(const std::string &name) const;

    const std::vector<Scope> &scopes() const noexcept;
    const std::vector<Symbol> &symbols() const noexcept;

private:
    std::vector<Scope> scopes_;
    std::vector<Symbol> symbols_;
    ScopeId currentScope_ = 0;
};

}
