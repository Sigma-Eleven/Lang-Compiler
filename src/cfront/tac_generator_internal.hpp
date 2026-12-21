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

    std::size_t instructionCount(BlockId block) const noexcept
    {
        const std::size_t index = findBlock(block);
        return index < blocks_.size()
                   ? blocks_[index].block.instructions.size()
                   : 0;
    }

    TempCount allocatedTempCount() const noexcept
    {
        return tempIds_.count();
    }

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

class ExpressionLowerer;
class FunctionBodyLowerer;

struct LoopLoweringContext
{
    std::optional<BlockId> breakTarget;
    std::optional<BlockId> continueTarget;
};

struct LoweredExpression
{
    bool succeeded = false;
    std::optional<TacOperand> value;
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
    friend class ExpressionLowerer;
    friend class FunctionBodyLowerer;

    void report(const char *code, std::string message,
                const SourceSpan &span);
    bool hasErrors() const noexcept;
    void buildSymbols();
    void buildGlobals();
    void buildFunctions();
    void validateOwnedSymbols();
    bool buildFunctionBodies();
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

class ExpressionLowerer
{
public:
    ExpressionLowerer(
        GenerationContext &context, FunctionBuilder &builder,
        BlockId currentBlock) noexcept;

    LoweredExpression lower(const Expression &expression);
    BlockId currentBlock() const noexcept;
    bool failed() const noexcept;

private:
    LoweredExpression lowerRaw(
        const Expression &expression, const ExpressionInfo &info);
    LoweredExpression lowerLiteral(
        const Expression &expression, const ExpressionInfo &info);
    LoweredExpression lowerIdentifier(
        const IdentifierExpression &identifier,
        const ExpressionInfo &info);
    LoweredExpression lowerUnary(
        const UnaryExpression &unary, const ExpressionInfo &info);
    LoweredExpression lowerBinary(
        const BinaryExpression &binary, const ExpressionInfo &info);
    LoweredExpression lowerAssignment(
        const AssignmentExpression &assignment,
        const ExpressionInfo &info);
    LoweredExpression lowerCast(
        const CastExpression &cast, const ExpressionInfo &info);
    LoweredExpression lowerCall(
        const CallExpression &call, const ExpressionInfo &info);
    LoweredExpression lowerSubscript(
        const SubscriptExpression &subscript,
        const ExpressionInfo &info);
    LoweredExpression lowerLogical(
        const BinaryExpression &binary, const ExpressionInfo &info);

    bool applyImplicitConversion(
        const Expression &expression, const ExpressionInfo &info,
        const TacOperand &operand, TacOperand &converted);
    bool snapshotSymbol(
        const TacOperand &operand, const SourceSpan &span,
        TacOperand &snapshot);
    bool allocateTemp(
        TempId &id, const SourceSpan &span);
    bool appendInstruction(
        TacInstruction instruction, const SourceSpan &span);
    bool appendInstructionTo(
        BlockId block, TacInstruction instruction, const SourceSpan &span);
    bool terminateBlock(
        BlockId block, TacInstruction terminator, const SourceSpan &span);
    bool createBlock(BlockId &block, const SourceSpan &span);
    LoweredExpression fail() noexcept;

    GenerationContext &context_;
    FunctionBuilder &builder_;
    BlockId currentBlock_;
    bool failed_ = false;
};

class FunctionBodyLowerer
{
public:
    FunctionBodyLowerer(
        GenerationContext &context, FunctionBuilder &builder,
        BlockId entryBlock, const FunctionDefinition &definition,
        TacType returnType) noexcept;

    bool lower();

private:
    bool lowerStatement(const Statement &statement);
    bool lowerBlock(const BlockStatement &block);
    bool lowerLocalDeclaration(const VariableDeclaration &declaration);
    bool lowerExpressionForEffect(const Expression &expression);
    bool lowerExpressionStatement(const ExpressionStatement &statement);
    bool lowerIf(const IfStatement &statement);
    bool lowerWhile(const WhileStatement &statement);
    bool lowerDoWhile(const DoWhileStatement &statement);
    bool lowerFor(const ForStatement &statement);
    bool lowerForInitializer(const ForInitializer &initializer);
    bool lowerBreak(const BreakStatement &statement);
    bool lowerContinue(const ContinueStatement &statement);
    bool lowerLoopCondition(
        const Expression &condition, BlockId trueBlock,
        BlockId falseBlock);
    bool lowerReturn(const ReturnStatement &statement);
    bool readStatementFlow(
        const Statement &statement, ControlFlowInfo &flow);

    bool appendInstruction(
        TacInstruction instruction, const SourceSpan &span);
    bool appendInstructionTo(
        BlockId block, TacInstruction instruction, const SourceSpan &span);
    bool terminateBlock(
        BlockId block, TacInstruction terminator, const SourceSpan &span);
    bool createBlock(BlockId &block, const SourceSpan &span);
    bool fail() noexcept;

    GenerationContext &context_;
    FunctionBuilder &builder_;
    const FunctionDefinition &definition_;
    TacType returnType_;
    std::optional<BlockId> currentBlock_;
    bool failed_ = false;
    std::vector<LoopLoweringContext> loopStack_;
};

}
