#include "tac_generator_internal.hpp"

#include <utility>

namespace cfront::detail
{

const char *functionBuildDiagnosticCode(FunctionBuildStatus status) noexcept
{
    switch (status)
    {
    case FunctionBuildStatus::OK:
        return nullptr;
    case FunctionBuildStatus::TEMP_ID_EXHAUSTED:
        return "E_TAC_TEMP_ID_EXHAUSTED";
    case FunctionBuildStatus::BLOCK_ID_EXHAUSTED:
        return "E_TAC_BLOCK_ID_EXHAUSTED";
    case FunctionBuildStatus::ALREADY_FINALIZED:
    case FunctionBuildStatus::INVALID_ENTRY_BLOCK:
    case FunctionBuildStatus::INVALID_BLOCK_ID:
    case FunctionBuildStatus::INVALID_TEMP_COUNT:
        return "E_TAC_INVALID_FUNCTION_STRUCTURE";
    case FunctionBuildStatus::ENTRY_ALREADY_EXISTS:
    case FunctionBuildStatus::ENTRY_NOT_FIRST:
    case FunctionBuildStatus::BLOCK_NOT_FOUND:
    case FunctionBuildStatus::BLOCK_ALREADY_TERMINATED:
    case FunctionBuildStatus::TERMINATOR_NOT_ALLOWED:
    case FunctionBuildStatus::INVALID_TERMINATOR:
    case FunctionBuildStatus::EMPTY_BLOCK:
    case FunctionBuildStatus::MISSING_TERMINATOR:
    case FunctionBuildStatus::TERMINATOR_NOT_LAST:
    case FunctionBuildStatus::DUPLICATE_TERMINATOR:
        return "E_TAC_INVALID_BLOCK_STRUCTURE";
    }
    return "E_TAC_INVALID_FUNCTION_STRUCTURE";
}

std::optional<Diagnostic> functionBuildDiagnostic(
    FunctionBuildStatus status, const SourceSpan &span)
{
    if (status == FunctionBuildStatus::OK)
        return std::nullopt;

    const char *code = functionBuildDiagnosticCode(status);
    return Diagnostic{code, "function or basic-block construction failed",
                      span, DiagnosticSeverity::Error};
}

FunctionBuilder::FunctionBuilder(
    TacFunction function, std::uint64_t nextTemp,
    std::uint64_t nextBlock) noexcept
    : function_(std::move(function)),
      tempIds_(nextTemp),
      blockIds_(nextBlock),
      initialTempNext_(nextTemp),
      initialBlockNext_(nextBlock)
{
    function_.entryBlock = 0;
    function_.tempCount = 0;
    function_.blocks.clear();
}

FunctionBuildStatus FunctionBuilder::allocateTemp(TempId &id) noexcept
{
    if (finalized_)
        return FunctionBuildStatus::ALREADY_FINALIZED;

    const std::optional<TempId> allocated = tempIds_.allocate();
    if (!allocated)
        return FunctionBuildStatus::TEMP_ID_EXHAUSTED;

    id = *allocated;
    return FunctionBuildStatus::OK;
}

FunctionBuildStatus FunctionBuilder::createEntryBlock(BlockId &id)
{
    if (finalized_)
        return FunctionBuildStatus::ALREADY_FINALIZED;
    if (entryCreated_)
        return FunctionBuildStatus::ENTRY_ALREADY_EXISTS;
    if (!blocks_.empty())
        return FunctionBuildStatus::ENTRY_NOT_FIRST;

    const std::optional<BlockId> allocated = blockIds_.allocate();
    if (!allocated)
        return FunctionBuildStatus::BLOCK_ID_EXHAUSTED;

    id = *allocated;
    blocks_.push_back(BlockState{TacBlock{id, {}}, false});
    entryCreated_ = true;
    function_.entryBlock = id;
    return FunctionBuildStatus::OK;
}

FunctionBuildStatus FunctionBuilder::createBlock(BlockId &id)
{
    if (finalized_)
        return FunctionBuildStatus::ALREADY_FINALIZED;

    const std::optional<BlockId> allocated = blockIds_.allocate();
    if (!allocated)
        return FunctionBuildStatus::BLOCK_ID_EXHAUSTED;

    id = *allocated;
    blocks_.push_back(BlockState{TacBlock{id, {}}, false});
    return FunctionBuildStatus::OK;
}

FunctionBuildStatus FunctionBuilder::appendInstruction(
    BlockId block, TacInstruction instruction)
{
    if (finalized_)
        return FunctionBuildStatus::ALREADY_FINALIZED;
    if (isTerminator(instruction))
        return FunctionBuildStatus::TERMINATOR_NOT_ALLOWED;

    const std::size_t index = findBlock(block);
    if (index == blocks_.size())
        return FunctionBuildStatus::BLOCK_NOT_FOUND;
    if (blocks_[index].terminated)
        return FunctionBuildStatus::BLOCK_ALREADY_TERMINATED;

    blocks_[index].block.instructions.push_back(std::move(instruction));
    return FunctionBuildStatus::OK;
}

FunctionBuildStatus FunctionBuilder::terminateBlock(
    BlockId block, TacInstruction terminator)
{
    if (finalized_)
        return FunctionBuildStatus::ALREADY_FINALIZED;
    if (!isTerminator(terminator))
        return FunctionBuildStatus::INVALID_TERMINATOR;

    const std::size_t index = findBlock(block);
    if (index == blocks_.size())
        return FunctionBuildStatus::BLOCK_NOT_FOUND;
    if (blocks_[index].terminated)
        return FunctionBuildStatus::BLOCK_ALREADY_TERMINATED;

    blocks_[index].block.instructions.push_back(std::move(terminator));
    blocks_[index].terminated = true;
    return FunctionBuildStatus::OK;
}

FunctionBuildStatus FunctionBuilder::finalize(TacFunction &function)
{
    if (finalized_)
        return FunctionBuildStatus::ALREADY_FINALIZED;
    if (initialTempNext_ != 0)
        return FunctionBuildStatus::INVALID_TEMP_COUNT;
    if (initialBlockNext_ != 0)
        return FunctionBuildStatus::INVALID_BLOCK_ID;
    if (!entryCreated_ || function_.entryBlock != 0 || blocks_.empty())
        return FunctionBuildStatus::INVALID_ENTRY_BLOCK;
    if (blockIds_.count() != blocks_.size())
        return FunctionBuildStatus::INVALID_BLOCK_ID;

    for (std::size_t i = 0; i < blocks_.size(); ++i)
    {
        const TacBlock &block = blocks_[i].block;
        if (block.id != static_cast<BlockId>(i))
            return FunctionBuildStatus::INVALID_BLOCK_ID;
        if (block.instructions.empty())
            return FunctionBuildStatus::EMPTY_BLOCK;

        std::size_t terminatorCount = 0;
        std::size_t terminatorIndex = 0;
        for (std::size_t j = 0; j < block.instructions.size(); ++j)
        {
            if (!isTerminator(block.instructions[j]))
                continue;
            if (terminatorCount == 0)
                terminatorIndex = j;
            ++terminatorCount;
        }

        if (terminatorCount == 0 || !blocks_[i].terminated)
            return FunctionBuildStatus::MISSING_TERMINATOR;
        if (terminatorCount > 1)
            return FunctionBuildStatus::DUPLICATE_TERMINATOR;
        if (terminatorIndex + 1 != block.instructions.size())
            return FunctionBuildStatus::TERMINATOR_NOT_LAST;
    }

    std::vector<TacBlock> finalizedBlocks;
    finalizedBlocks.reserve(blocks_.size());
    for (BlockState &state : blocks_)
        finalizedBlocks.push_back(std::move(state.block));

    TacFunction finalized = std::move(function_);
    finalized.tempCount = tempIds_.count();
    finalized.blocks = std::move(finalizedBlocks);
    function = std::move(finalized);
    finalized_ = true;
    return FunctionBuildStatus::OK;
}

std::size_t FunctionBuilder::findBlock(BlockId id) const noexcept
{
    for (std::size_t i = 0; i < blocks_.size(); ++i)
    {
        if (blocks_[i].block.id == id)
            return i;
    }
    return blocks_.size();
}

}
