#pragma once

#include "cfront/semantic_model.hpp"
#include "cfront/tac_types.hpp"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace cfront::detail
{

template <typename IdType>
class SequentialIdAllocator
{
    static_assert(std::is_unsigned<IdType>::value,
                  "TAC IDs must be unsigned");
    static_assert(sizeof(IdType) < sizeof(std::uint64_t),
                  "TAC ID range must fit in the uint64_t counter");

public:
    explicit SequentialIdAllocator(std::uint64_t next = 0) noexcept
        : next_(next)
    {
    }

    std::optional<IdType> allocate() noexcept
    {
        constexpr std::uint64_t limit =
            static_cast<std::uint64_t>(
                std::numeric_limits<IdType>::max()) +
            1U;
        if (next_ >= limit)
            return std::nullopt;

        const IdType id = static_cast<IdType>(next_);
        ++next_;
        return id;
    }

    std::uint64_t count() const noexcept
    {
        return next_;
    }

private:
    std::uint64_t next_;
};

using TempIdAllocator = SequentialIdAllocator<TempId>;
using BlockIdAllocator = SequentialIdAllocator<BlockId>;

enum class FunctionBuildStatus
{
    OK,
    TEMP_ID_EXHAUSTED,
    BLOCK_ID_EXHAUSTED,
    ALREADY_FINALIZED,
    ENTRY_ALREADY_EXISTS,
    ENTRY_NOT_FIRST,
    BLOCK_NOT_FOUND,
    BLOCK_ALREADY_TERMINATED,
    TERMINATOR_NOT_ALLOWED,
    INVALID_TERMINATOR,
    EMPTY_BLOCK,
    MISSING_TERMINATOR,
    TERMINATOR_NOT_LAST,
    DUPLICATE_TERMINATOR,
    INVALID_ENTRY_BLOCK,
    INVALID_BLOCK_ID,
    INVALID_TEMP_COUNT
};

const char *functionBuildDiagnosticCode(FunctionBuildStatus status) noexcept;
std::optional<Diagnostic> functionBuildDiagnostic(
    FunctionBuildStatus status, const SourceSpan &span);

class FunctionBuilder
{
public:
    explicit FunctionBuilder(TacFunction function, std::uint64_t nextTemp = 0,
                             std::uint64_t nextBlock = 0) noexcept;

    FunctionBuildStatus allocateTemp(TempId &id) noexcept;
    FunctionBuildStatus createEntryBlock(BlockId &id);
    FunctionBuildStatus createBlock(BlockId &id);
    FunctionBuildStatus appendInstruction(
        BlockId block, TacInstruction instruction);
    FunctionBuildStatus terminateBlock(
        BlockId block, TacInstruction terminator);
    FunctionBuildStatus finalize(TacFunction &function);

private:
    struct BlockState
    {
        TacBlock block;
        bool terminated = false;
    };

    std::size_t findBlock(BlockId id) const noexcept;

    TacFunction function_;
    std::vector<BlockState> blocks_;
    TempIdAllocator tempIds_;
    BlockIdAllocator blockIds_;
    std::uint64_t initialTempNext_ = 0;
    std::uint64_t initialBlockNext_ = 0;
    bool entryCreated_ = false;
    bool finalized_ = false;
};

class GenerationContext
{
public:
    GenerationContext(
        const TranslationUnit &unit, const SemanticModel &model) noexcept;

    bool buildMetadata();
    const TacProgram &draftProgram() const noexcept;
    const DiagnosticList &diagnostics() const noexcept;
    bool hasFunctionDefinitions() const noexcept;
    TacGenerationResult finish();

private:
    void report(const char *code, std::string message,
                const SourceSpan &span);
    bool hasErrors() const noexcept;
    void buildSymbols();
    void buildGlobals();
    void buildFunctions();
    void validateOwnedSymbols();
    void collectLocalDeclarations(
        const Statement &statement, SymbolId functionId,
        const std::unordered_set<SymbolId> &parameterIds,
        std::unordered_set<SymbolId> &localIds);
    void validateLocalDeclaration(
        const VariableDeclaration &declaration, SymbolId functionId,
        const std::unordered_set<SymbolId> &parameterIds,
        std::unordered_set<SymbolId> &localIds);
    void validateLocalDeclarationSet(
        SymbolId functionId, const std::string &functionName,
        const std::unordered_set<SymbolId> &astLocalIds,
        const SourceSpan &functionSpan);
    bool materializeGlobalInitializer(
        const ExpressionInfo &info, SemanticType targetType,
        TacConstant &initializer);
    bool findSymbol(SymbolId id, const Symbol *&symbol,
                    const SourceSpan &span);

    const TranslationUnit &unit_;
    const SemanticModel &model_;
    TacProgram program_;
    DiagnosticList diagnostics_;
    std::unordered_map<SymbolId, const Symbol *> symbolsById_;
    std::unordered_set<SymbolId> definedFunctionIds_;
    std::vector<SourceSpan> functionDefinitionSpans_;
    DiagnosticList completedDiagnostics_;
    bool metadataBuilt_ = false;
    bool finished_ = false;
};

}
