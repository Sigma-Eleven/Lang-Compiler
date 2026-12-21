#include "cfront/ir_verifier.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <variant>
#include <vector>

namespace cfront
{

VerifiedTacProgram::VerifiedTacProgram(TacProgram program)
    : program_(std::move(program))
{
}

const TacProgram &VerifiedTacProgram::program() const noexcept
{
    return program_;
}

IrVerificationResult::IrVerificationResult(VerifiedTacProgram program)
    : program_(std::make_unique<VerifiedTacProgram>(std::move(program)))
{
}

IrVerificationResult::IrVerificationResult(DiagnosticList diagnostics)
    : diagnostics_(std::move(diagnostics))
{
}

IrVerificationResult::IrVerificationResult(
    IrVerificationResult &&other) noexcept
    : program_(std::move(other.program_)),
      diagnostics_(std::move(other.diagnostics_))
{
    other.program_.reset();
    other.diagnostics_.clear();
}

IrVerificationResult &IrVerificationResult::operator=(
    IrVerificationResult &&other) noexcept
{
    if (this == &other)
        return *this;

    program_ = std::move(other.program_);
    diagnostics_ = std::move(other.diagnostics_);
    other.program_.reset();
    other.diagnostics_.clear();
    return *this;
}

bool IrVerificationResult::succeeded() const noexcept
{
    return program_ != nullptr;
}

IrVerificationResult::operator bool() const noexcept
{
    return succeeded();
}

const DiagnosticList &IrVerificationResult::diagnostics() const noexcept
{
    return diagnostics_;
}

const VerifiedTacProgram *
IrVerificationResult::verifiedProgram() const noexcept
{
    return program_.get();
}

std::unique_ptr<VerifiedTacProgram>
IrVerificationResult::takeVerifiedProgram() noexcept
{
    if (!program_)
        return nullptr;

    std::unique_ptr<VerifiedTacProgram> result =
        std::move(program_);
    diagnostics_.clear();
    return result;
}

namespace
{

constexpr std::uint64_t kMaxTempCount =
    static_cast<std::uint64_t>(
        std::numeric_limits<TempId>::max()) +
    1U;

bool validTacType(TacType type) noexcept
{
    switch (type)
    {
    case TacType::INT:
    case TacType::FLOAT:
    case TacType::CHAR:
    case TacType::VOID:
        return true;
    }
    return false;
}

bool scalarTacType(TacType type) noexcept
{
    return type == TacType::INT ||
           type == TacType::FLOAT ||
           type == TacType::CHAR;
}

std::optional<std::uint64_t> arrayElementSize(
    TacType type) noexcept
{
    if (type == TacType::CHAR)
        return 1U;
    if (type == TacType::INT || type == TacType::FLOAT)
        return 8U;
    return std::nullopt;
}

bool validSymbolKind(SymbolKind kind) noexcept
{
    switch (kind)
    {
    case SymbolKind::GLOBAL_VARIABLE:
    case SymbolKind::LOCAL_VARIABLE:
    case SymbolKind::PARAMETER:
    case SymbolKind::FUNCTION:
        return true;
    }
    return false;
}

bool validUnaryOp(UnaryOp op) noexcept
{
    switch (op)
    {
    case UnaryOp::NEGATE:
    case UnaryOp::LOGICAL_NOT:
        return true;
    }
    return false;
}

bool validBinaryOp(BinaryOp op) noexcept
{
    switch (op)
    {
    case BinaryOp::ADD:
    case BinaryOp::SUBTRACT:
    case BinaryOp::MULTIPLY:
    case BinaryOp::DIVIDE:
    case BinaryOp::MODULO:
        return true;
    }
    return false;
}

bool validCompareOp(CompareOp op) noexcept
{
    switch (op)
    {
    case CompareOp::EQUAL:
    case CompareOp::NOT_EQUAL:
    case CompareOp::LESS:
    case CompareOp::LESS_EQUAL:
    case CompareOp::GREATER:
    case CompareOp::GREATER_EQUAL:
        return true;
    }
    return false;
}

bool validCastKind(CastKind kind) noexcept
{
    switch (kind)
    {
    case CastKind::CHAR_TO_INT:
    case CastKind::CHAR_TO_FLOAT:
    case CastKind::INT_TO_FLOAT:
    case CastKind::INT_TO_CHAR:
    case CastKind::FLOAT_TO_INT:
    case CastKind::FLOAT_TO_CHAR:
        return true;
    }
    return false;
}

bool constantMatchesType(
    const TacConstant &constant, TacType type) noexcept
{
    if (type == TacType::INT)
        return std::holds_alternative<IntConstant>(constant);
    if (type == TacType::FLOAT)
        return std::holds_alternative<FloatConstant>(constant);
    if (type == TacType::CHAR)
        return std::holds_alternative<CharConstant>(constant);
    return false;
}

std::string typeName(TacType type)
{
    return validTacType(type) ? tacTypeName(type) : "invalid";
}

class TempBitSet
{
public:
    TempBitSet() = default;

    explicit TempBitSet(std::size_t wordCount)
        : words_(wordCount, 0)
    {
    }

    static TempBitSet full(std::size_t bitCount)
    {
        TempBitSet result((bitCount + 63U) / 64U);
        for (std::size_t index = 0; index < bitCount; ++index)
            result.set(index);
        return result;
    }

    bool test(std::size_t index) const noexcept
    {
        const std::size_t word = index / 64U;
        const std::size_t bit = index % 64U;
        return word < words_.size() &&
               (words_[word] & (std::uint64_t{1} << bit)) != 0;
    }

    void set(std::size_t index) noexcept
    {
        const std::size_t word = index / 64U;
        const std::size_t bit = index % 64U;
        if (word < words_.size())
            words_[word] |= std::uint64_t{1} << bit;
    }

    void intersectWith(const TempBitSet &other) noexcept
    {
        for (std::size_t index = 0; index < words_.size(); ++index)
            words_[index] &= other.words_[index];
    }

    bool operator==(const TempBitSet &other) const noexcept
    {
        return words_ == other.words_;
    }

    bool operator!=(const TempBitSet &other) const noexcept
    {
        return !(*this == other);
    }

private:
    std::vector<std::uint64_t> words_;
};

struct DefinitionSite
{
    std::size_t blockIndex = 0;
    std::size_t instructionIndex = 0;
    const TacInstruction *instruction = nullptr;
};

struct UseSite
{
    std::size_t blockIndex = 0;
    std::size_t instructionIndex = 0;
    bool callArgument = false;
};

struct CallArgumentSite
{
    const CallInstruction *call = nullptr;
    std::size_t blockIndex = 0;
    std::size_t instructionIndex = 0;
    std::size_t argumentIndex = 0;
};

SourceSpan instructionSpan(const TacInstruction &instruction)
{
    return std::visit(
        [](const auto &item)
        {
            return item.span;
        },
        instruction);
}

void collectInstructionUsesAndDefinitions(
    const TacInstruction &instruction,
    std::vector<TempId> &uses,
    std::vector<TempId> &definitions)
{
    const auto addOperandUse =
        [&](const TacOperand &operand)
        {
            if (const auto *temp =
                    std::get_if<TempRef>(&operand.storage))
                uses.push_back(temp->id);
        };

    if (const auto *assign =
            std::get_if<AssignInstruction>(&instruction))
    {
        addOperandUse(assign->source);
        if (const auto *temp =
                std::get_if<TempRef>(&assign->target.storage))
            definitions.push_back(temp->id);
    }
    else if (const auto *unary =
                 std::get_if<UnaryInstruction>(&instruction))
    {
        addOperandUse(unary->operand);
        definitions.push_back(unary->result);
    }
    else if (const auto *binary =
                 std::get_if<BinaryInstruction>(&instruction))
    {
        addOperandUse(binary->left);
        addOperandUse(binary->right);
        definitions.push_back(binary->result);
    }
    else if (const auto *compare =
                 std::get_if<CompareInstruction>(&instruction))
    {
        addOperandUse(compare->left);
        addOperandUse(compare->right);
        definitions.push_back(compare->result);
    }
    else if (const auto *cast =
                 std::get_if<CastInstruction>(&instruction))
    {
        addOperandUse(cast->operand);
        definitions.push_back(cast->result);
    }
    else if (const auto *call =
                 std::get_if<CallInstruction>(&instruction))
    {
        for (const TempRef argument : call->arguments)
            uses.push_back(argument.id);
        if (call->result)
            definitions.push_back(*call->result);
    }
    else if (const auto *branch =
                 std::get_if<BranchInstruction>(&instruction))
    {
        addOperandUse(branch->condition);
    }
    else if (const auto *returned =
                 std::get_if<ReturnInstruction>(&instruction))
    {
        if (returned->value)
            addOperandUse(*returned->value);
    }
    else if (const auto *load =
                 std::get_if<ArrayLoadInstruction>(&instruction))
    {
        addOperandUse(load->index);
        definitions.push_back(load->result);
    }
    else if (const auto *store =
                 std::get_if<ArrayStoreInstruction>(&instruction))
    {
        addOperandUse(store->index);
        addOperandUse(store->value);
    }
    else if (std::holds_alternative<ArrayZeroInstruction>(instruction))
    {
        return;
    }
}

class ProgramVerifier
{
public:
    explicit ProgramVerifier(const TacProgram &program) noexcept
        : program_(program)
    {
    }

    DiagnosticList run()
    {
        verifySymbols();
        verifyGlobals();
        verifyFunctionMetadata();
        verifyFunctionBodies();
        return diagnostics_;
    }

private:
    void report(
        const char *code, std::string detail,
        const SourceSpan &span = {},
        const TacFunction *function = nullptr,
        std::optional<std::size_t> blockIndex = std::nullopt,
        std::optional<std::size_t> instructionIndex = std::nullopt)
    {
        std::string message;
        if (function != nullptr)
        {
            message = "function '" + function->sourceName +
                      "' [symbol " +
                      std::to_string(function->symbol) + "]";
            if (blockIndex)
            {
                message += ", block index " +
                           std::to_string(*blockIndex);
                if (*blockIndex < function->blocks.size())
                {
                    message += " [id " +
                               std::to_string(
                                   function->blocks[*blockIndex].id) +
                               "]";
                }
            }
            if (instructionIndex)
            {
                message += ", instruction " +
                           std::to_string(*instructionIndex);
            }
            message += ": ";
        }
        message += std::move(detail);
        diagnostics_.push_back(
            Diagnostic{
                code, std::move(message), span,
                DiagnosticSeverity::Error});
    }

    const TacSymbolInfo *symbolById(SymbolId id) const noexcept
    {
        const auto found = symbolsById_.find(id);
        return found == symbolsById_.end() ? nullptr : found->second;
    }

    const TacFunction *functionBySymbol(SymbolId id) const noexcept
    {
        const auto found = functionsBySymbol_.find(id);
        return found == functionsBySymbol_.end()
                   ? nullptr
                   : found->second;
    }

    void verifySymbols()
    {
        for (std::size_t index = 0; index < program_.symbols.size(); ++index)
        {
            const TacSymbolInfo &symbol = program_.symbols[index];
            if (symbol.id == 0)
            {
                report("E_IR_INVALID_SYMBOL_ID",
                       "symbol has zero SymbolId");
            }
            else if (!symbolsById_.emplace(
                         symbol.id, &symbol).second)
            {
                report("E_IR_DUPLICATE_SYMBOL_ID",
                       "duplicate SymbolId " +
                           std::to_string(symbol.id));
            }
        }

        for (const TacSymbolInfo &symbol : program_.symbols)
        {
            const std::string label =
                "symbol " + std::to_string(symbol.id) +
                " ('" + symbol.sourceName + "')";
            if (!validSymbolKind(symbol.kind))
            {
                report("E_IR_INVALID_SYMBOL_KIND",
                       label + " has an invalid SymbolKind");
                continue;
            }
            if (symbol.sourceName.empty())
            {
                report("E_IR_INVALID_SYMBOL_METADATA",
                       label + " has an empty sourceName");
            }
            if (!validTacType(symbol.type))
            {
                report("E_IR_INVALID_SYMBOL_TYPE",
                       label + " has an invalid TacType");
            }
            if (symbol.arrayLength)
            {
                if (symbol.kind != SymbolKind::GLOBAL_VARIABLE &&
                    symbol.kind != SymbolKind::LOCAL_VARIABLE)
                {
                    report("E_IR_ARRAY_METADATA",
                           label +
                               " is not a variable but carries arrayLength");
                }
                if (*symbol.arrayLength < 1U ||
                    *symbol.arrayLength > 65536U)
                {
                    report("E_IR_INVALID_ARRAY_LENGTH",
                           label + " has invalid arrayLength " +
                               std::to_string(*symbol.arrayLength));
                }
                if (!scalarTacType(symbol.type))
                {
                    report("E_IR_ARRAY_ELEMENT_TYPE",
                           label +
                               " has invalid array element type " +
                               typeName(symbol.type));
                }
            }

            if (symbol.kind == SymbolKind::FUNCTION)
            {
                if (symbol.ownerFunction)
                {
                    report("E_IR_INVALID_SYMBOL_METADATA",
                           label +
                               " is a function with ownerFunction");
                }
                for (const TacType parameterType :
                     symbol.parameterTypes)
                {
                    if (!scalarTacType(parameterType))
                    {
                        report("E_IR_INVALID_SYMBOL_TYPE",
                               label +
                                   " has a non-scalar parameter type " +
                                   typeName(parameterType));
                    }
                }
                continue;
            }

            if (!symbol.arrayLength &&
                (symbol.type == TacType::VOID ||
                 !scalarTacType(symbol.type)))
            {
                report("E_IR_INVALID_SYMBOL_TYPE",
                       label + " variable type must be non-void scalar");
            }
            if (symbol.hasDefinition)
            {
                report("E_IR_INVALID_SYMBOL_METADATA",
                       label +
                           " is not a function but hasDefinition is true");
            }
            if (!symbol.parameterTypes.empty())
            {
                report("E_IR_INVALID_SYMBOL_METADATA",
                       label +
                           " is not a function but carries parameterTypes");
            }

            if (symbol.kind == SymbolKind::GLOBAL_VARIABLE)
            {
                if (symbol.ownerFunction)
                {
                    report("E_IR_INVALID_SYMBOL_OWNER",
                           label +
                               " is global but has an ownerFunction");
                }
            }
            else
            {
                if (!symbol.ownerFunction)
                {
                    report("E_IR_INVALID_SYMBOL_OWNER",
                           label + " has no ownerFunction");
                }
                else
                {
                    const TacSymbolInfo *owner =
                        symbolById(*symbol.ownerFunction);
                    if (owner == nullptr ||
                        owner->kind != SymbolKind::FUNCTION ||
                        !owner->hasDefinition)
                    {
                        report("E_IR_INVALID_SYMBOL_OWNER",
                               label +
                                   " refers to a missing or undefined "
                                   "owner function");
                    }
                }
            }
        }

    }

    void verifyGlobals()
    {
        std::unordered_set<SymbolId> mapped;
        std::uint64_t arrayBytes = 0;
        constexpr std::uint64_t kGlobalArrayLimit = 8388608U;
        for (std::size_t index = 0;
             index < program_.globals.size(); ++index)
        {
            const TacGlobal &global = program_.globals[index];
            const TacSymbolInfo *symbol =
                symbolById(global.symbol);
            if (symbol == nullptr ||
                symbol->kind != SymbolKind::GLOBAL_VARIABLE)
            {
                report("E_IR_GLOBAL_MAPPING",
                       "TacGlobal at index " +
                           std::to_string(index) +
                           " does not reference a global symbol");
                continue;
            }
            if (!mapped.insert(global.symbol).second)
            {
                report("E_IR_GLOBAL_MAPPING",
                       "global symbol " +
                           std::to_string(global.symbol) +
                           " has multiple TacGlobal entries");
                continue;
            }
            const TacConstant *scalarInitializer =
                std::get_if<TacConstant>(&global.initializer);
            const ArrayZeroInitializer *arrayInitializer =
                std::get_if<ArrayZeroInitializer>(
                    &global.initializer);
            if (symbol->arrayLength)
            {
                if (!scalarTacType(symbol->type) ||
                    arrayInitializer == nullptr)
                {
                    report("E_IR_GLOBAL_INITIALIZER_TYPE",
                           "array global symbol " +
                               std::to_string(symbol->id) +
                               " requires ArrayZeroInitializer");
                }
                const auto elementSize =
                    arrayElementSize(symbol->type);
                if (elementSize && *symbol->arrayLength >= 1U &&
                    *symbol->arrayLength <= 65536U)
                {
                    const std::uint64_t length =
                        *symbol->arrayLength;
                    if (length >
                        std::numeric_limits<std::uint64_t>::max() /
                            *elementSize)
                    {
                        report("E_IR_ARRAY_MEMORY_LIMIT",
                               "global array storage overflows uint64");
                    }
                    else
                    {
                        const std::uint64_t bytes =
                            length * *elementSize;
                        if (bytes > kGlobalArrayLimit ||
                            arrayBytes > kGlobalArrayLimit - bytes)
                        {
                            report("E_IR_ARRAY_MEMORY_LIMIT",
                                   "global array storage exceeds 8 MiB");
                        }
                        else
                        {
                            arrayBytes += bytes;
                        }
                    }
                }
            }
            else if (!scalarTacType(symbol->type) ||
                     scalarInitializer == nullptr ||
                     !constantMatchesType(
                         *scalarInitializer, symbol->type))
            {
                report("E_IR_GLOBAL_INITIALIZER_TYPE",
                       "global symbol " +
                           std::to_string(global.symbol) +
                           " initializer type does not match its symbol");
            }
        }

        for (const TacSymbolInfo &symbol : program_.symbols)
        {
            if (symbol.kind == SymbolKind::GLOBAL_VARIABLE &&
                mapped.find(symbol.id) == mapped.end())
            {
                report("E_IR_GLOBAL_MAPPING",
                       "global symbol " +
                           std::to_string(symbol.id) +
                           " has no TacGlobal initializer");
            }
        }
    }

    void verifyFunctionMetadata()
    {
        for (std::size_t index = 0;
             index < program_.functions.size(); ++index)
        {
            const TacFunction &function = program_.functions[index];
            const TacSymbolInfo *symbol =
                symbolById(function.symbol);
            if (symbol == nullptr ||
                symbol->kind != SymbolKind::FUNCTION ||
                !symbol->hasDefinition)
            {
                report("E_IR_FUNCTION_SYMBOL_MISMATCH",
                       "TacFunction has no defined function symbol",
                       {}, &function);
            }
            else
            {
                if (!functionsBySymbol_.emplace(
                         function.symbol, &function).second)
                {
                    report("E_IR_DUPLICATE_FUNCTION_DEFINITION",
                           "duplicate TacFunction definition",
                           {}, &function);
                }
                if (function.sourceName != symbol->sourceName)
                {
                    report("E_IR_FUNCTION_SYMBOL_MISMATCH",
                           "function sourceName does not match symbol",
                           {}, &function);
                }
                if (!validTacType(function.returnType) ||
                    function.returnType != symbol->type)
                {
                    report("E_IR_FUNCTION_SYMBOL_MISMATCH",
                           "function return type does not match symbol",
                           {}, &function);
                }
            }

            if (function.tempCount > kMaxTempCount)
            {
                report("E_IR_INVALID_TEMP_COUNT",
                       "tempCount exceeds UINT32_MAX + 1",
                       {}, &function);
            }
            if (function.blocks.empty())
            {
                report("E_IR_EMPTY_FUNCTION",
                       "function has no basic blocks",
                       {}, &function);
            }

            std::unordered_set<BlockId> blockIds;
            for (std::size_t blockIndex = 0;
                 blockIndex < function.blocks.size(); ++blockIndex)
            {
                const BlockId id = function.blocks[blockIndex].id;
                if (!blockIds.insert(id).second)
                {
                    report("E_IR_DUPLICATE_BLOCK_ID",
                           "duplicate BlockId " +
                               std::to_string(id),
                           {}, &function, blockIndex);
                }
                else if (id != static_cast<BlockId>(blockIndex))
                {
                    report("E_IR_INVALID_BLOCK_ID",
                           "BlockId must equal its blocks vector index",
                           {}, &function, blockIndex);
                }
            }

            if (!function.blocks.empty() &&
                blockIds.find(function.entryBlock) == blockIds.end())
            {
                report("E_IR_INVALID_ENTRY_BLOCK",
                       "entryBlock does not reference an existing block",
                       {}, &function);
            }

            if (symbol != nullptr &&
                symbol->kind == SymbolKind::FUNCTION)
            {
                verifyFunctionSymbolMetadata(function, *symbol);
            }
        }

        for (const TacSymbolInfo &symbol : program_.symbols)
        {
            if (symbol.kind != SymbolKind::FUNCTION)
                continue;
            const bool hasFunction =
                functionsBySymbol_.find(symbol.id) !=
                functionsBySymbol_.end();
            if (symbol.hasDefinition != hasFunction)
            {
                report("E_IR_FUNCTION_MAPPING",
                       "function symbol " +
                           std::to_string(symbol.id) +
                           (symbol.hasDefinition
                                ? " has no TacFunction definition"
                                : " has a TacFunction despite hasDefinition=false"));
            }
        }
    }

    void verifyFunctionSymbolMetadata(
        const TacFunction &function,
        const TacSymbolInfo &symbol)
    {
        if (symbol.parameterTypes.size() !=
            function.parameters.size())
        {
            report("E_IR_PARAMETER_MISMATCH",
                   "parameter count does not match function symbol",
                   {}, &function);
        }

        std::unordered_set<SymbolId> parameters;
        for (std::size_t index = 0;
             index < function.parameters.size(); ++index)
        {
            const TacParameter &parameter =
                function.parameters[index];
            const TacSymbolInfo *parameterSymbol =
                symbolById(parameter.symbol);
            if (parameterSymbol == nullptr ||
                parameterSymbol->kind != SymbolKind::PARAMETER ||
                parameterSymbol->ownerFunction != function.symbol)
            {
                report("E_IR_PARAMETER_MISMATCH",
                       "parameter " + std::to_string(index) +
                           " references an invalid parameter symbol",
                       {}, &function);
                continue;
            }
            if (parameterSymbol->arrayLength)
            {
                report("E_IR_ARRAY_METADATA",
                       "parameter symbol " +
                           std::to_string(parameter.symbol) +
                           " cannot carry arrayLength",
                       {}, &function);
            }
            if (!parameters.insert(parameter.symbol).second)
            {
                report("E_IR_PARAMETER_MISMATCH",
                       "parameter symbol " +
                           std::to_string(parameter.symbol) +
                           " appears more than once",
                       {}, &function);
            }
            if (parameterSymbol->sourceName !=
                parameter.sourceName)
            {
                report("E_IR_PARAMETER_MISMATCH",
                       "parameter sourceName does not match symbol",
                       {}, &function);
            }
            if (!scalarTacType(parameter.type) ||
                parameter.type != parameterSymbol->type ||
                index >= symbol.parameterTypes.size() ||
                parameter.type != symbol.parameterTypes[index])
            {
                report("E_IR_PARAMETER_MISMATCH",
                       "parameter type metadata is inconsistent",
                       {}, &function);
            }
        }
        for (const TacSymbolInfo &candidate : program_.symbols)
        {
            if (candidate.kind == SymbolKind::PARAMETER &&
                candidate.ownerFunction == function.symbol &&
                parameters.find(candidate.id) == parameters.end())
            {
                report("E_IR_PARAMETER_MISMATCH",
                       "owned parameter symbol " +
                           std::to_string(candidate.id) +
                           " is absent from TacFunction.parameters",
                       {}, &function);
            }
        }

        std::unordered_set<SymbolId> locals;
        std::uint64_t localArrayBytes = 0;
        constexpr std::uint64_t kLocalArrayLimit = 1048576U;
        for (std::size_t index = 0; index < function.locals.size(); ++index)
        {
            const TacLocal &local = function.locals[index];
            const TacSymbolInfo *localSymbol =
                symbolById(local.symbol);
            if (localSymbol == nullptr ||
                localSymbol->kind != SymbolKind::LOCAL_VARIABLE ||
                localSymbol->ownerFunction != function.symbol)
            {
                report("E_IR_LOCAL_MISMATCH",
                       "local " + std::to_string(index) +
                           " references an invalid local symbol",
                       {}, &function);
                continue;
            }
            const bool firstOccurrence =
                locals.insert(local.symbol).second;
            if (!firstOccurrence)
            {
                report("E_IR_LOCAL_MISMATCH",
                       "local symbol " +
                           std::to_string(local.symbol) +
                           " appears more than once",
                       {}, &function);
            }
            if (localSymbol->sourceName != local.sourceName ||
                !scalarTacType(local.type) ||
                local.type != localSymbol->type)
            {
                report("E_IR_LOCAL_MISMATCH",
                       "local type or sourceName metadata is inconsistent",
                       {}, &function);
            }
            if (localSymbol->arrayLength)
            {
                const std::uint32_t length =
                    *localSymbol->arrayLength;
                if (length < 1U || length > 65536U)
                {
                    report("E_IR_INVALID_ARRAY_LENGTH",
                           "local array symbol " +
                               std::to_string(local.symbol) +
                               " has invalid arrayLength " +
                               std::to_string(length),
                           {}, &function);
                }
                else if (firstOccurrence)
                {
                    const auto elementSize =
                        arrayElementSize(localSymbol->type);
                    if (!elementSize)
                    {
                        report("E_IR_ARRAY_ELEMENT_TYPE",
                               "local array symbol " +
                                   std::to_string(local.symbol) +
                                   " has invalid element type",
                               {}, &function);
                    }
                    else if (
                        static_cast<std::uint64_t>(length) >
                        std::numeric_limits<std::uint64_t>::max() /
                            *elementSize)
                    {
                        report("E_IR_ARRAY_MEMORY_LIMIT",
                               "local array storage overflows uint64",
                               {}, &function);
                    }
                    else
                    {
                        const std::uint64_t bytes =
                            static_cast<std::uint64_t>(length) *
                            *elementSize;
                        if (bytes > kLocalArrayLimit ||
                            localArrayBytes >
                                kLocalArrayLimit - bytes)
                        {
                            report("E_IR_ARRAY_MEMORY_LIMIT",
                                   "local array storage exceeds 1 MiB",
                                   {}, &function);
                        }
                        else
                        {
                            localArrayBytes += bytes;
                        }
                    }
                }
            }
        }
        for (const TacSymbolInfo &candidate : program_.symbols)
        {
            if (candidate.kind == SymbolKind::LOCAL_VARIABLE &&
                candidate.ownerFunction == function.symbol &&
                locals.find(candidate.id) == locals.end())
            {
                report("E_IR_LOCAL_MISMATCH",
                       "owned local symbol " +
                           std::to_string(candidate.id) +
                           " is absent from TacFunction.locals",
                       {}, &function);
            }
        }
    }

    void verifyFunctionBodies()
    {
        for (const TacFunction &function : program_.functions)
        {
            std::unordered_map<BlockId, std::size_t>
                blockIndexById;
            for (std::size_t index = 0;
                 index < function.blocks.size(); ++index)
                blockIndexById.emplace(
                    function.blocks[index].id, index);

            std::unordered_map<TempId, TacType> tempTypes;
            std::unordered_map<TempId,
                               std::vector<DefinitionSite>>
                definitions;
            std::unordered_set<TempId> definedTempIds;
            collectTempDefinitions(
                function, tempTypes, definitions,
                definedTempIds);
            verifyTempCoverage(
                function, definedTempIds);
            verifyAllInstructionSchemas(
                function, tempTypes);

            std::vector<std::vector<std::size_t>>
                successors(function.blocks.size());
            std::vector<std::vector<std::size_t>>
                predecessors(function.blocks.size());
            verifyBlocksAndBuildCfg(
                function, blockIndexById,
                successors, predecessors);

            std::optional<std::size_t> entryIndex;
            const auto entryFound =
                blockIndexById.find(function.entryBlock);
            if (entryFound != blockIndexById.end())
            {
                entryIndex = entryFound->second;
                if (!predecessors[*entryIndex].empty())
                {
                    report("E_IR_ENTRY_HAS_PREDECESSOR",
                           "entry block has a predecessor",
                           {}, &function, *entryIndex);
                }
            }

            std::vector<bool> reachable(
                function.blocks.size(), false);
            if (entryIndex)
                computeReachable(
                    *entryIndex, successors, reachable);
            verifyTempMustAssignment(
                function, definedTempIds,
                predecessors, reachable, entryIndex);
            verifyArrayInitialization(
                function, predecessors, reachable, entryIndex);
            verifyCallSnapshots(
                function, definitions, predecessors, reachable,
                entryIndex);
        }
    }

    void collectTempDefinitions(
        const TacFunction &function,
        std::unordered_map<TempId, TacType> &tempTypes,
        std::unordered_map<TempId,
                           std::vector<DefinitionSite>> &definitions,
        std::unordered_set<TempId> &definedTempIds)
    {
        const auto addDefinition =
            [&](TempId id, TacType type,
                std::size_t blockIndex,
                std::size_t instructionIndex,
                const TacInstruction *instruction)
            {
                if (static_cast<std::uint64_t>(id) >=
                    function.tempCount)
                {
                    report("E_IR_TEMP_OUT_OF_RANGE",
                           "TempId " + std::to_string(id) +
                               " is outside tempCount",
                           {}, &function, blockIndex,
                           instructionIndex);
                    return;
                }
                definedTempIds.insert(id);
                definitions[id].push_back(
                    DefinitionSite{
                        blockIndex, instructionIndex,
                        instruction});
                if (!scalarTacType(type))
                {
                    report("E_IR_INVALID_TEMP_TYPE",
                           "TempId " + std::to_string(id) +
                               " has an invalid definition type",
                           {}, &function, blockIndex,
                           instructionIndex);
                    return;
                }
                const auto inserted =
                    tempTypes.emplace(id, type);
                if (!inserted.second &&
                    inserted.first->second != type)
                {
                    report("E_IR_TEMP_TYPE_MISMATCH",
                           "TempId " + std::to_string(id) +
                               " is defined with conflicting types",
                           {}, &function, blockIndex,
                           instructionIndex);
                }
            };

        for (std::size_t blockIndex = 0;
             blockIndex < function.blocks.size(); ++blockIndex)
        {
            const TacBlock &block =
                function.blocks[blockIndex];
            for (std::size_t instructionIndex = 0;
                 instructionIndex < block.instructions.size();
                 ++instructionIndex)
            {
                const TacInstruction &instruction =
                    block.instructions[instructionIndex];
                if (const auto *assign =
                        std::get_if<AssignInstruction>(
                            &instruction))
                {
                    if (const auto *temp =
                            std::get_if<TempRef>(
                                &assign->target.storage))
                    {
                        addDefinition(
                            temp->id, assign->target.type,
                            blockIndex, instructionIndex,
                            &instruction);
                    }
                }
                else if (const auto *unary =
                             std::get_if<UnaryInstruction>(
                                 &instruction))
                {
                    addDefinition(
                        unary->result, unary->resultType,
                        blockIndex, instructionIndex,
                        &instruction);
                }
                else if (const auto *binary =
                             std::get_if<BinaryInstruction>(
                                 &instruction))
                {
                    addDefinition(
                        binary->result, binary->resultType,
                        blockIndex, instructionIndex,
                        &instruction);
                }
                else if (const auto *compare =
                             std::get_if<CompareInstruction>(
                                 &instruction))
                {
                    addDefinition(
                        compare->result, TacType::INT,
                        blockIndex, instructionIndex,
                        &instruction);
                }
                else if (const auto *cast =
                             std::get_if<CastInstruction>(
                                 &instruction))
                {
                    addDefinition(
                        cast->result, cast->resultType,
                        blockIndex, instructionIndex,
                        &instruction);
                }
                else if (const auto *call =
                             std::get_if<CallInstruction>(
                                 &instruction))
                {
                    if (call->result)
                    {
                        addDefinition(
                            *call->result, call->resultType,
                            blockIndex, instructionIndex,
                            &instruction);
                    }
                }
                else if (const auto *load =
                             std::get_if<ArrayLoadInstruction>(
                                 &instruction))
                {
                    addDefinition(
                        load->result, load->resultType,
                        blockIndex, instructionIndex,
                        &instruction);
                }
                else if (
                    std::holds_alternative<ArrayZeroInstruction>(
                        instruction) ||
                    std::holds_alternative<ArrayStoreInstruction>(
                        instruction))
                {
                    continue;
                }
            }
        }

        std::vector<TempId> duplicateResultIds;
        for (const auto &entry : definitions)
        {
            if (entry.second.size() <= 1U)
                continue;
            duplicateResultIds.push_back(entry.first);
        }
        std::sort(
            duplicateResultIds.begin(),
            duplicateResultIds.end());
        for (const TempId id : duplicateResultIds)
        {
            const auto found = definitions.find(id);
            if (found == definitions.end())
                continue;
            for (const DefinitionSite &site : found->second)
            {
                if (std::holds_alternative<ArrayLoadInstruction>(
                        *site.instruction))
                {
                    report("E_IR_ARRAY_LOAD_RESULT_DUPLICATE",
                           "ARRAY_LOAD result TempId " +
                               std::to_string(id) +
                               " must have exactly one definition",
                           instructionSpan(*site.instruction),
                           &function, site.blockIndex,
                           site.instructionIndex);
                    report("E_IR_INVALID_ARRAY_LOAD",
                           "ARRAY_LOAD result TempId " +
                               std::to_string(id) +
                               " is defined more than once",
                           instructionSpan(*site.instruction),
                           &function, site.blockIndex,
                           site.instructionIndex);
                }
            }
        }
    }

    void verifyTempCoverage(
        const TacFunction &function,
        const std::unordered_set<TempId> &definedTempIds)
    {
        if (function.tempCount > kMaxTempCount)
            return;

        std::vector<TempId> sorted(
            definedTempIds.begin(), definedTempIds.end());
        std::sort(sorted.begin(), sorted.end());
        std::uint64_t expected = 0;
        for (const TempId id : sorted)
        {
            if (static_cast<std::uint64_t>(id) != expected)
                break;
            ++expected;
        }
        if (expected != function.tempCount)
        {
            report("E_IR_TEMP_DEFINITION_MISSING",
                   "TempId " + std::to_string(expected) +
                       " has no definition, but tempCount is " +
                       std::to_string(function.tempCount),
                   {}, &function);
        }
    }

    bool validateOperand(
        const TacOperand &operand,
        const TacFunction &function,
        const std::unordered_map<TempId, TacType> &tempTypes,
        std::size_t blockIndex,
        std::size_t instructionIndex)
    {
        if (!scalarTacType(operand.type))
        {
            report("E_IR_INVALID_OPERAND_TYPE",
                   "operand has non-scalar or invalid TacType",
                   {}, &function, blockIndex,
                   instructionIndex);
            return false;
        }

        if (const auto *constant =
                std::get_if<TacConstant>(&operand.storage))
        {
            if (!constantMatchesType(*constant, operand.type))
            {
                report("E_IR_CONSTANT_TYPE_MISMATCH",
                       "constant alternative does not match operand type",
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            return true;
        }

        if (const auto *symbolRef =
                std::get_if<SymbolRef>(&operand.storage))
        {
            const TacSymbolInfo *symbol =
                symbolById(symbolRef->id);
            if (symbol == nullptr)
            {
                report("E_IR_UNKNOWN_SYMBOL",
                       "operand references unknown SymbolId " +
                           std::to_string(symbolRef->id),
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            if (symbol->kind == SymbolKind::FUNCTION ||
                !validSymbolKind(symbol->kind))
            {
                report("E_IR_SYMBOL_KIND_MISMATCH",
                       "operand references a non-variable symbol",
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            if (symbol->arrayLength)
            {
                report("E_IR_ARRAY_AS_SCALAR",
                       "operand references an array SymbolId " +
                           std::to_string(symbolRef->id),
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            if (symbol->kind != SymbolKind::GLOBAL_VARIABLE &&
                symbol->ownerFunction != function.symbol)
            {
                report("E_IR_CROSS_FUNCTION_SYMBOL",
                       "operand references a local or parameter "
                       "owned by another function",
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            if (!scalarTacType(symbol->type) ||
                symbol->type != operand.type)
            {
                report("E_IR_SYMBOL_TYPE_MISMATCH",
                       "operand type does not match symbol type",
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            return true;
        }

        const auto *temp =
            std::get_if<TempRef>(&operand.storage);
        if (temp == nullptr)
        {
            report("E_IR_INVALID_OPERAND",
                   "operand has an unsupported storage variant",
                   {}, &function, blockIndex,
                   instructionIndex);
            return false;
        }
        if (static_cast<std::uint64_t>(temp->id) >=
            function.tempCount)
        {
            report("E_IR_TEMP_OUT_OF_RANGE",
                   "operand TempId " +
                       std::to_string(temp->id) +
                       " is outside tempCount",
                   {}, &function, blockIndex,
                   instructionIndex);
            return false;
        }
        const auto typeFound = tempTypes.find(temp->id);
        if (typeFound == tempTypes.end())
        {
            report("E_IR_TEMP_TYPE_MISMATCH",
                   "TempId " + std::to_string(temp->id) +
                       " has no known definition type",
                   {}, &function, blockIndex,
                   instructionIndex);
            return false;
        }
        if (typeFound->second != operand.type)
        {
            report("E_IR_TEMP_TYPE_MISMATCH",
                   "operand type does not match TempId definition type",
                   {}, &function, blockIndex,
                   instructionIndex);
            return false;
        }
        return true;
    }

    bool validateTarget(
        const TacTarget &target,
        const TacFunction &function,
        const std::unordered_map<TempId, TacType> &tempTypes,
        std::size_t blockIndex,
        std::size_t instructionIndex)
    {
        if (!scalarTacType(target.type))
        {
            report("E_IR_INVALID_TARGET_TYPE",
                   "target has non-scalar or invalid TacType",
                   {}, &function, blockIndex,
                   instructionIndex);
            return false;
        }
        if (const auto *symbolRef =
                std::get_if<SymbolRef>(&target.storage))
        {
            const TacSymbolInfo *symbol =
                symbolById(symbolRef->id);
            if (symbol == nullptr)
            {
                report("E_IR_UNKNOWN_SYMBOL",
                       "target references unknown SymbolId " +
                           std::to_string(symbolRef->id),
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            if (symbol->kind == SymbolKind::FUNCTION ||
                !validSymbolKind(symbol->kind))
            {
                report("E_IR_SYMBOL_KIND_MISMATCH",
                       "target references a non-variable symbol",
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            if (symbol->arrayLength)
            {
                report("E_IR_ARRAY_AS_SCALAR",
                       "target references an array SymbolId " +
                           std::to_string(symbolRef->id),
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            if (symbol->kind != SymbolKind::GLOBAL_VARIABLE &&
                symbol->ownerFunction != function.symbol)
            {
                report("E_IR_CROSS_FUNCTION_SYMBOL",
                       "target references a local or parameter "
                       "owned by another function",
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            if (!scalarTacType(symbol->type) ||
                symbol->type != target.type)
            {
                report("E_IR_SYMBOL_TYPE_MISMATCH",
                       "target type does not match symbol type",
                       {}, &function, blockIndex,
                       instructionIndex);
                return false;
            }
            return true;
        }

        const auto *temp =
            std::get_if<TempRef>(&target.storage);
        if (temp == nullptr)
        {
            report("E_IR_INVALID_TARGET",
                   "target has an unsupported storage variant",
                   {}, &function, blockIndex,
                   instructionIndex);
            return false;
        }
        if (static_cast<std::uint64_t>(temp->id) >=
            function.tempCount)
        {
            report("E_IR_TEMP_OUT_OF_RANGE",
                   "target TempId " +
                       std::to_string(temp->id) +
                       " is outside tempCount",
                   {}, &function, blockIndex,
                   instructionIndex);
            return false;
        }
        const auto typeFound = tempTypes.find(temp->id);
        if (typeFound == tempTypes.end() ||
            typeFound->second != target.type)
        {
            report("E_IR_TEMP_TYPE_MISMATCH",
                   "target type does not match TempId definition type",
                   {}, &function, blockIndex,
                   instructionIndex);
            return false;
        }
        return true;
    }

    bool validateResultTemp(
        TempId id,
        TacType expectedType,
        const TacFunction &function,
        const std::unordered_map<TempId, TacType> &tempTypes,
        std::size_t blockIndex,
        std::size_t instructionIndex)
    {
        if (static_cast<std::uint64_t>(id) >=
            function.tempCount)
        {
            report("E_IR_TEMP_OUT_OF_RANGE",
                   "result TempId " + std::to_string(id) +
                       " is outside tempCount",
                   {}, &function, blockIndex,
                   instructionIndex);
            return false;
        }
        bool valid = true;
        if (!scalarTacType(expectedType))
        {
            report("E_IR_INVALID_INSTRUCTION_TYPE",
                   "result type must be non-void scalar",
                   {}, &function, blockIndex,
                   instructionIndex);
            valid = false;
        }
        const auto found = tempTypes.find(id);
        if (found == tempTypes.end() ||
            found->second != expectedType)
        {
            report("E_IR_TEMP_TYPE_MISMATCH",
                   "result type conflicts with TempId definition type",
                   {}, &function, blockIndex,
                   instructionIndex);
            valid = false;
        }
        return valid;
    }

    void verifyAllInstructionSchemas(
        const TacFunction &function,
        const std::unordered_map<TempId, TacType> &tempTypes)
    {
        for (std::size_t blockIndex = 0;
             blockIndex < function.blocks.size(); ++blockIndex)
        {
            const TacBlock &block =
                function.blocks[blockIndex];
            for (std::size_t instructionIndex = 0;
                 instructionIndex < block.instructions.size();
                 ++instructionIndex)
            {
                verifyInstruction(
                    block.instructions[instructionIndex],
                    function, tempTypes, blockIndex,
                    instructionIndex);
            }
        }
    }

    void verifyInstruction(
        const TacInstruction &instruction,
        const TacFunction &function,
        const std::unordered_map<TempId, TacType> &tempTypes,
        std::size_t blockIndex,
        std::size_t instructionIndex)
    {
        if (const auto *assign =
                std::get_if<AssignInstruction>(&instruction))
        {
            const bool targetOk = validateTarget(
                assign->target, function, tempTypes,
                blockIndex, instructionIndex);
            const bool sourceOk = validateOperand(
                assign->source, function, tempTypes,
                blockIndex, instructionIndex);
            if (targetOk && sourceOk &&
                assign->target.type != assign->source.type)
            {
                report("E_IR_ASSIGN_TYPE_MISMATCH",
                       "ASSIGN target and source types differ",
                       assign->span, &function,
                       blockIndex, instructionIndex);
            }
            return;
        }

        if (const auto *unary =
                std::get_if<UnaryInstruction>(&instruction))
        {
            validateResultTemp(
                unary->result, unary->resultType,
                function, tempTypes, blockIndex,
                instructionIndex);
            const bool operandOk = validateOperand(
                unary->operand, function, tempTypes,
                blockIndex, instructionIndex);
            bool valid = validUnaryOp(unary->op) &&
                         scalarTacType(unary->operand.type) &&
                         validTacType(unary->resultType);
            if (valid && unary->op == UnaryOp::NEGATE)
            {
                valid =
                    (unary->operand.type == TacType::INT ||
                     unary->operand.type == TacType::FLOAT) &&
                    unary->resultType == unary->operand.type;
            }
            else if (valid &&
                     unary->op == UnaryOp::LOGICAL_NOT)
            {
                valid = unary->resultType == TacType::INT;
            }
            if (!valid || !operandOk)
            {
                report("E_IR_INVALID_UNARY",
                       "UNARY operator, operand, or result type is invalid",
                       unary->span, &function,
                       blockIndex, instructionIndex);
            }
            return;
        }

        if (const auto *binary =
                std::get_if<BinaryInstruction>(&instruction))
        {
            validateResultTemp(
                binary->result, binary->resultType,
                function, tempTypes, blockIndex,
                instructionIndex);
            const bool leftOk = validateOperand(
                binary->left, function, tempTypes,
                blockIndex, instructionIndex);
            const bool rightOk = validateOperand(
                binary->right, function, tempTypes,
                blockIndex, instructionIndex);
            bool valid =
                validBinaryOp(binary->op) &&
                (binary->resultType == TacType::INT ||
                 binary->resultType == TacType::FLOAT) &&
                binary->left.type == binary->right.type &&
                binary->left.type == binary->resultType;
            if (valid && binary->op == BinaryOp::MODULO)
                valid = binary->resultType == TacType::INT;
            if (!valid || !leftOk || !rightOk)
            {
                report("E_IR_INVALID_BINARY",
                       "BINARY operator or operand types are invalid",
                       binary->span, &function,
                       blockIndex, instructionIndex);
            }
            return;
        }

        if (const auto *compare =
                std::get_if<CompareInstruction>(&instruction))
        {
            validateResultTemp(
                compare->result, TacType::INT,
                function, tempTypes, blockIndex,
                instructionIndex);
            const bool leftOk = validateOperand(
                compare->left, function, tempTypes,
                blockIndex, instructionIndex);
            const bool rightOk = validateOperand(
                compare->right, function, tempTypes,
                blockIndex, instructionIndex);
            const bool valid =
                validCompareOp(compare->op) &&
                (compare->operandType == TacType::INT ||
                 compare->operandType == TacType::FLOAT) &&
                compare->left.type == compare->operandType &&
                compare->right.type == compare->operandType;
            if (!valid || !leftOk || !rightOk)
            {
                report("E_IR_INVALID_COMPARE",
                       "COMPARE metadata or operand types are invalid",
                       compare->span, &function,
                       blockIndex, instructionIndex);
            }
            return;
        }

        if (const auto *cast =
                std::get_if<CastInstruction>(&instruction))
        {
            validateResultTemp(
                cast->result, cast->resultType,
                function, tempTypes, blockIndex,
                instructionIndex);
            const bool operandOk = validateOperand(
                cast->operand, function, tempTypes,
                blockIndex, instructionIndex);
            const bool valid =
                validCastKind(cast->kind) &&
                cast->operand.type == castSourceType(cast->kind) &&
                cast->resultType == castTargetType(cast->kind);
            if (!valid || !operandOk)
            {
                report("E_IR_INVALID_CAST",
                       "CAST kind, source type, or target type is invalid",
                       cast->span, &function,
                       blockIndex, instructionIndex);
            }
            return;
        }

        if (const auto *call =
                std::get_if<CallInstruction>(&instruction))
        {
            verifyCallInstruction(
                *call, function, tempTypes,
                blockIndex, instructionIndex);
            return;
        }

        if (const auto *branch =
                std::get_if<BranchInstruction>(&instruction))
        {
            const bool conditionOk = validateOperand(
                branch->condition, function, tempTypes,
                blockIndex, instructionIndex);
            if (!conditionOk ||
                !scalarTacType(branch->condition.type))
            {
                report("E_IR_INVALID_BRANCH",
                       "BRANCH condition is not a numeric scalar",
                       branch->span, &function,
                       blockIndex, instructionIndex);
            }
            return;
        }

        if (const auto *returned =
                std::get_if<ReturnInstruction>(&instruction))
        {
            verifyReturnInstruction(
                *returned, function, tempTypes,
                blockIndex, instructionIndex);
            return;
        }

        if (std::holds_alternative<JumpInstruction>(instruction))
            return;

        if (const auto *zero =
                std::get_if<ArrayZeroInstruction>(&instruction))
        {
            verifyArrayZeroInstruction(
                *zero, function, blockIndex, instructionIndex);
            return;
        }

        if (const auto *load =
                std::get_if<ArrayLoadInstruction>(&instruction))
        {
            verifyArrayLoadInstruction(
                *load, function, tempTypes,
                blockIndex, instructionIndex);
            return;
        }

        if (const auto *store =
                std::get_if<ArrayStoreInstruction>(&instruction))
        {
            verifyArrayStoreInstruction(
                *store, function, tempTypes,
                blockIndex, instructionIndex);
            return;
        }

        report("E_IR_INVALID_INSTRUCTION",
               "instruction variant is not supported",
               {}, &function, blockIndex, instructionIndex);
    }

    void verifyArrayZeroInstruction(
        const ArrayZeroInstruction &zero,
        const TacFunction &function,
        std::size_t blockIndex,
        std::size_t instructionIndex)
    {
        const TacSymbolInfo *array = symbolById(zero.array);
        if (array == nullptr)
        {
            report("E_IR_UNKNOWN_SYMBOL",
                   "ARRAY_ZERO references unknown SymbolId " +
                       std::to_string(zero.array),
                   zero.span, &function, blockIndex,
                   instructionIndex);
            return;
        }
        if (array->kind != SymbolKind::LOCAL_VARIABLE ||
            array->ownerFunction != function.symbol ||
            !array->arrayLength)
        {
            report("E_IR_INVALID_ARRAY_ZERO",
                   "ARRAY_ZERO requires an owned local array symbol",
                   zero.span, &function, blockIndex,
                   instructionIndex);
            return;
        }
        if (*array->arrayLength < 1U ||
            *array->arrayLength > 65536U)
        {
            report("E_IR_INVALID_ARRAY_LENGTH",
                   "ARRAY_ZERO target has invalid arrayLength",
                   zero.span, &function, blockIndex,
                   instructionIndex);
        }
        if (!arrayElementSize(array->type))
        {
            report("E_IR_ARRAY_ELEMENT_TYPE",
                   "ARRAY_ZERO target has invalid element type",
                   zero.span, &function, blockIndex,
                   instructionIndex);
        }
    }

    void verifyArrayLoadInstruction(
        const ArrayLoadInstruction &load,
        const TacFunction &function,
        const std::unordered_map<TempId, TacType> &tempTypes,
        std::size_t blockIndex,
        std::size_t instructionIndex)
    {
        const TacSymbolInfo *array = symbolById(load.array);
        bool arrayOk = array != nullptr && array->arrayLength.has_value();
        if (!arrayOk ||
            (array->kind != SymbolKind::GLOBAL_VARIABLE &&
             (array->kind != SymbolKind::LOCAL_VARIABLE ||
              array->ownerFunction != function.symbol)))
        {
            report("E_IR_ARRAY_SYMBOL_KIND",
                   "ARRAY_LOAD array is not a visible array symbol",
                   load.span, &function, blockIndex,
                   instructionIndex);
            arrayOk = false;
        }
        else if (*array->arrayLength < 1U ||
                 *array->arrayLength > 65536U)
        {
            report("E_IR_INVALID_ARRAY_LENGTH",
                   "ARRAY_LOAD array has invalid arrayLength",
                   load.span, &function, blockIndex,
                   instructionIndex);
            arrayOk = false;
        }

        const bool indexOk = validateOperand(
            load.index, function, tempTypes,
            blockIndex, instructionIndex);
        const bool indexTypeOk =
            indexOk && load.index.type == TacType::INT;
        if (!indexTypeOk)
        {
            report("E_IR_ARRAY_INDEX_TYPE",
                   "ARRAY_LOAD index must be an INT operand",
                   load.span, &function, blockIndex,
                   instructionIndex);
        }

        const bool resultOk = validateResultTemp(
            load.result, load.resultType,
            function, tempTypes, blockIndex,
            instructionIndex);
        const bool elementTypeOk =
            scalarTacType(load.resultType) &&
            (!arrayOk || load.resultType == array->type);
        if (!elementTypeOk)
        {
            report("E_IR_ARRAY_ELEMENT_TYPE",
                   "ARRAY_LOAD result type does not match element type",
                   load.span, &function, blockIndex,
                   instructionIndex);
        }
        if (!arrayOk || !indexTypeOk || !resultOk ||
            !elementTypeOk)
        {
            report("E_IR_INVALID_ARRAY_LOAD",
                   "ARRAY_LOAD array, index, or result is invalid",
                   load.span, &function, blockIndex,
                   instructionIndex);
        }
    }

    void verifyArrayStoreInstruction(
        const ArrayStoreInstruction &store,
        const TacFunction &function,
        const std::unordered_map<TempId, TacType> &tempTypes,
        std::size_t blockIndex,
        std::size_t instructionIndex)
    {
        const TacSymbolInfo *array = symbolById(store.array);
        bool arrayOk = array != nullptr && array->arrayLength.has_value();
        if (!arrayOk ||
            (array->kind != SymbolKind::GLOBAL_VARIABLE &&
             (array->kind != SymbolKind::LOCAL_VARIABLE ||
              array->ownerFunction != function.symbol)))
        {
            report("E_IR_ARRAY_SYMBOL_KIND",
                   "ARRAY_STORE array is not a visible array symbol",
                   store.span, &function, blockIndex,
                   instructionIndex);
            arrayOk = false;
        }
        else if (*array->arrayLength < 1U ||
                 *array->arrayLength > 65536U)
        {
            report("E_IR_INVALID_ARRAY_LENGTH",
                   "ARRAY_STORE array has invalid arrayLength",
                   store.span, &function, blockIndex,
                   instructionIndex);
            arrayOk = false;
        }

        const bool indexOk = validateOperand(
            store.index, function, tempTypes,
            blockIndex, instructionIndex);
        const bool indexTypeOk =
            indexOk && store.index.type == TacType::INT;
        if (!indexTypeOk)
        {
            report("E_IR_ARRAY_INDEX_TYPE",
                   "ARRAY_STORE index must be an INT operand",
                   store.span, &function, blockIndex,
                   instructionIndex);
        }

        const bool valueOk = validateOperand(
            store.value, function, tempTypes,
            blockIndex, instructionIndex);
        const bool elementTypeOk =
            valueOk &&
            (!arrayOk || store.value.type == array->type);
        if (!elementTypeOk)
        {
            report("E_IR_ARRAY_ELEMENT_TYPE",
                   "ARRAY_STORE value type does not match element type",
                   store.span, &function, blockIndex,
                   instructionIndex);
        }
        if (!arrayOk || !indexTypeOk || !elementTypeOk)
        {
            report("E_IR_INVALID_ARRAY_STORE",
                   "ARRAY_STORE array, index, or value is invalid",
                   store.span, &function, blockIndex,
                   instructionIndex);
        }
    }

    void verifyCallInstruction(
        const CallInstruction &call,
        const TacFunction &function,
        const std::unordered_map<TempId, TacType> &tempTypes,
        std::size_t blockIndex,
        std::size_t instructionIndex)
    {
        const TacSymbolInfo *target =
            symbolById(call.targetFunction);
        if (target == nullptr ||
            target->kind != SymbolKind::FUNCTION ||
            !target->hasDefinition)
        {
            report("E_IR_INVALID_CALL_TARGET",
                   "CALL target is missing or not a defined function",
                   call.span, &function,
                   blockIndex, instructionIndex);
        }

        if (!validTacType(call.resultType))
        {
            report("E_IR_CALL_RESULT_TYPE_MISMATCH",
                   "CALL resultType is invalid",
                   call.span, &function,
                   blockIndex, instructionIndex);
        }
        if (target != nullptr &&
            target->kind == SymbolKind::FUNCTION &&
            call.resultType != target->type)
        {
            report("E_IR_CALL_RESULT_TYPE_MISMATCH",
                   "CALL resultType does not match function symbol",
                   call.span, &function,
                   blockIndex, instructionIndex);
        }

        if (call.resultType == TacType::VOID)
        {
            if (call.result)
            {
                report("E_IR_CALL_RESULT_UNEXPECTED",
                       "void CALL must not carry a result Temp",
                       call.span, &function,
                       blockIndex, instructionIndex);
            }
        }
        else if (scalarTacType(call.resultType))
        {
            if (!call.result)
            {
                report("E_IR_CALL_RESULT_MISSING",
                       "non-void CALL must carry a result Temp",
                       call.span, &function,
                       blockIndex, instructionIndex);
            }
            else
            {
                validateResultTemp(
                    *call.result, call.resultType,
                    function, tempTypes, blockIndex,
                    instructionIndex);
            }
        }

        if (target != nullptr &&
            target->kind == SymbolKind::FUNCTION)
        {
            if (call.arguments.size() !=
                target->parameterTypes.size())
            {
                report("E_IR_CALL_ARGUMENT_COUNT",
                       "CALL argument count does not match signature",
                       call.span, &function,
                       blockIndex, instructionIndex);
            }
            const std::size_t count =
                std::min(call.arguments.size(),
                         target->parameterTypes.size());
            for (std::size_t index = 0; index < count; ++index)
            {
                const TempId id = call.arguments[index].id;
                if (static_cast<std::uint64_t>(id) >=
                    function.tempCount)
                {
                    report("E_IR_TEMP_OUT_OF_RANGE",
                           "CALL argument TempId is outside tempCount",
                           call.span, &function,
                           blockIndex, instructionIndex);
                    continue;
                }
                const auto found = tempTypes.find(id);
                if (found == tempTypes.end() ||
                    found->second != target->parameterTypes[index])
                {
                    report("E_IR_CALL_ARGUMENT_TYPE",
                           "CALL argument type does not match parameter",
                           call.span, &function,
                           blockIndex, instructionIndex);
                }
            }
        }
    }

    void verifyReturnInstruction(
        const ReturnInstruction &returned,
        const TacFunction &function,
        const std::unordered_map<TempId, TacType> &tempTypes,
        std::size_t blockIndex,
        std::size_t instructionIndex)
    {
        if (!validTacType(function.returnType))
        {
            report("E_IR_INVALID_RETURN",
                   "RETURN appears in a function with invalid returnType",
                   returned.span, &function,
                   blockIndex, instructionIndex);
            return;
        }
        if (function.returnType == TacType::VOID)
        {
            if (returned.value)
            {
                report("E_IR_INVALID_RETURN",
                       "void function RETURN must not carry a value",
                       returned.span, &function,
                       blockIndex, instructionIndex);
            }
            return;
        }
        if (!returned.value)
        {
            report("E_IR_INVALID_RETURN",
                   "non-void function RETURN requires a value",
                   returned.span, &function,
                   blockIndex, instructionIndex);
            return;
        }
        const bool operandOk = validateOperand(
            *returned.value, function, tempTypes,
            blockIndex, instructionIndex);
        if (!operandOk ||
            returned.value->type != function.returnType)
        {
            report("E_IR_INVALID_RETURN",
                   "RETURN value type does not match function return type",
                   returned.span, &function,
                   blockIndex, instructionIndex);
        }
    }

    void verifyBlocksAndBuildCfg(
        const TacFunction &function,
        const std::unordered_map<BlockId, std::size_t> &blockIndexById,
        std::vector<std::vector<std::size_t>> &successors,
        std::vector<std::vector<std::size_t>> &predecessors)
    {
        const auto addEdge =
            [&](std::size_t from, BlockId target,
                const SourceSpan &span,
                std::size_t instructionIndex)
            {
                const auto found = blockIndexById.find(target);
                if (found == blockIndexById.end())
                {
                    report("E_IR_INVALID_BLOCK_TARGET",
                           "terminator targets missing BlockId " +
                               std::to_string(target),
                           span, &function, from,
                           instructionIndex);
                    return;
                }
                successors[from].push_back(found->second);
                predecessors[found->second].push_back(from);
            };

        for (std::size_t blockIndex = 0;
             blockIndex < function.blocks.size(); ++blockIndex)
        {
            const TacBlock &block =
                function.blocks[blockIndex];
            if (block.instructions.empty())
            {
                report("E_IR_EMPTY_BLOCK",
                       "basic block is empty",
                       {}, &function, blockIndex);
                continue;
            }

            std::size_t terminatorCount = 0;
            std::size_t terminatorIndex = 0;
            for (std::size_t index = 0;
                 index < block.instructions.size(); ++index)
            {
                if (!isTerminator(block.instructions[index]))
                    continue;
                if (terminatorCount == 0)
                    terminatorIndex = index;
                ++terminatorCount;
            }

            if (terminatorCount == 0)
            {
                report("E_IR_MISSING_TERMINATOR",
                       "basic block has no Terminator",
                       instructionSpan(block.instructions.back()),
                       &function, blockIndex);
                continue;
            }
            if (terminatorCount > 1)
            {
                report("E_IR_MULTIPLE_TERMINATORS",
                       "basic block has multiple Terminators",
                       instructionSpan(
                           block.instructions[terminatorIndex]),
                       &function, blockIndex, terminatorIndex);
                continue;
            }
            if (terminatorIndex + 1 != block.instructions.size())
            {
                report("E_IR_TERMINATOR_NOT_LAST",
                       "Terminator is not the last instruction",
                       instructionSpan(
                           block.instructions[terminatorIndex]),
                       &function, blockIndex, terminatorIndex);
                continue;
            }

            const TacInstruction &terminator =
                block.instructions[terminatorIndex];
            if (const auto *jump =
                    std::get_if<JumpInstruction>(&terminator))
            {
                addEdge(
                    blockIndex, jump->target, jump->span,
                    terminatorIndex);
            }
            else if (const auto *branch =
                         std::get_if<BranchInstruction>(
                             &terminator))
            {
                addEdge(
                    blockIndex, branch->trueBlock,
                    branch->span, terminatorIndex);
                addEdge(
                    blockIndex, branch->falseBlock,
                    branch->span, terminatorIndex);
            }
        }
    }

    void computeReachable(
        std::size_t entryIndex,
        const std::vector<std::vector<std::size_t>> &successors,
        std::vector<bool> &reachable) const
    {
        std::vector<std::size_t> worklist{entryIndex};
        while (!worklist.empty())
        {
            const std::size_t current = worklist.back();
            worklist.pop_back();
            if (reachable[current])
                continue;
            reachable[current] = true;
            for (const std::size_t successor :
                 successors[current])
                worklist.push_back(successor);
        }
    }

    std::vector<std::uint64_t> transferTemps(
        const TacBlock &block,
        std::vector<std::uint64_t> input,
        const std::unordered_map<TempId, std::size_t> &tempIndex,
        const TacFunction &function,
        std::size_t blockIndex,
        bool requireDefined)
    {
        const auto test =
            [&](std::size_t index)
            {
                return (input[index / 64U] &
                        (std::uint64_t{1} << (index % 64U))) != 0;
            };
        const auto set =
            [&](std::size_t index)
            {
                input[index / 64U] |=
                    std::uint64_t{1} << (index % 64U);
            };

        for (std::size_t instructionIndex = 0;
             instructionIndex < block.instructions.size();
             ++instructionIndex)
        {
            std::vector<TempId> uses;
            std::vector<TempId> definitions;
            collectInstructionUsesAndDefinitions(
                block.instructions[instructionIndex],
                uses, definitions);
            for (const TempId id : uses)
            {
                const auto found = tempIndex.find(id);
                if (found == tempIndex.end())
                {
                    if (requireDefined)
                    {
                        report("E_IR_TEMP_USED_BEFORE_DEFINITION",
                               "TempId " +
                                   std::to_string(id) +
                                   " is used without a definition",
                               instructionSpan(
                                   block.instructions[
                                       instructionIndex]),
                               &function, blockIndex,
                               instructionIndex);
                    }
                    continue;
                }
                if (requireDefined && !test(found->second))
                {
                    report("E_IR_TEMP_USED_BEFORE_DEFINITION",
                           "TempId " +
                               std::to_string(id) +
                               " is not definitely assigned",
                           instructionSpan(
                               block.instructions[instructionIndex]),
                           &function, blockIndex,
                           instructionIndex);
                }
            }
            for (const TempId id : definitions)
            {
                const auto found = tempIndex.find(id);
                if (found != tempIndex.end())
                    set(found->second);
            }
        }
        return input;
    }

    void verifyTempMustAssignment(
        const TacFunction &function,
        const std::unordered_set<TempId> &definedTempIds,
        const std::vector<std::vector<std::size_t>> &predecessors,
        const std::vector<bool> &reachable,
        const std::optional<std::size_t> &entryIndex)
    {
        if (!entryIndex ||
            static_cast<std::uint64_t>(definedTempIds.size()) !=
                function.tempCount)
            return;

        std::vector<TempId> universe(
            definedTempIds.begin(), definedTempIds.end());
        std::sort(universe.begin(), universe.end());
        std::unordered_map<TempId, std::size_t> tempIndex;
        for (std::size_t index = 0; index < universe.size(); ++index)
            tempIndex.emplace(universe[index], index);

        const std::size_t universeSize = universe.size();
        const TempBitSet all = TempBitSet::full(universeSize);
        const TempBitSet none((universeSize + 63U) / 64U);
        std::vector<TempBitSet> in(
            function.blocks.size(), all);
        std::vector<TempBitSet> out(
            function.blocks.size(), all);

        in[*entryIndex] = none;

        auto transferBits =
            [&](const TacBlock &block, const TempBitSet &inputBits,
                std::size_t blockIndex, bool requireDefined)
            {
                std::vector<std::uint64_t> state;
                state.resize((universeSize + 63U) / 64U, 0);
                for (std::size_t bit = 0; bit < universeSize; ++bit)
                {
                    if (inputBits.test(bit))
                        state[bit / 64U] |=
                            std::uint64_t{1} << (bit % 64U);
                }
                const std::vector<std::uint64_t> output =
                    transferTemps(
                        block, std::move(state), tempIndex,
                        function, blockIndex, requireDefined);
                TempBitSet result(output.size());
                std::vector<std::uint64_t> words = output;
                for (std::size_t index = 0; index < words.size(); ++index)
                {
                    for (std::size_t bit = 0; bit < 64U; ++bit)
                    {
                        if ((words[index] &
                             (std::uint64_t{1} << bit)) != 0)
                            result.set(index * 64U + bit);
                    }
                }
                return result;
            };

        out[*entryIndex] = transferBits(
            function.blocks[*entryIndex], none,
            *entryIndex, false);

        bool changed = true;
        while (changed)
        {
            changed = false;
            for (std::size_t blockIndex = 0;
                 blockIndex < function.blocks.size(); ++blockIndex)
            {
                if (blockIndex == *entryIndex ||
                    !reachable[blockIndex])
                    continue;

                TempBitSet nextIn = all;
                bool hasReachablePredecessor = false;
                for (const std::size_t predecessor :
                     predecessors[blockIndex])
                {
                    if (!reachable[predecessor])
                        continue;
                    if (!hasReachablePredecessor)
                    {
                        nextIn = out[predecessor];
                        hasReachablePredecessor = true;
                    }
                    else
                    {
                        nextIn.intersectWith(out[predecessor]);
                    }
                }
                const TempBitSet nextOut = transferBits(
                    function.blocks[blockIndex], nextIn,
                    blockIndex, false);
                if (nextIn != in[blockIndex] ||
                    nextOut != out[blockIndex])
                {
                    in[blockIndex] = nextIn;
                    out[blockIndex] = nextOut;
                    changed = true;
                }
            }
        }

        for (std::size_t blockIndex = 0;
             blockIndex < function.blocks.size(); ++blockIndex)
        {
            if (!reachable[blockIndex])
                continue;
            (void)transferBits(
                function.blocks[blockIndex], in[blockIndex],
                blockIndex, true);
        }
    }

    void verifyArrayInitialization(
        const TacFunction &function,
        const std::vector<std::vector<std::size_t>> &predecessors,
        const std::vector<bool> &reachable,
        const std::optional<std::size_t> &entryIndex)
    {
        if (!entryIndex)
            return;

        std::vector<SymbolId> universe;
        std::unordered_set<SymbolId> seen;
        for (const TacLocal &local : function.locals)
        {
            const TacSymbolInfo *symbol = symbolById(local.symbol);
            if (symbol != nullptr && symbol->arrayLength &&
                seen.insert(local.symbol).second)
                universe.push_back(local.symbol);
        }
        if (universe.empty())
            return;
        std::sort(universe.begin(), universe.end());

        std::unordered_map<SymbolId, std::size_t> arrayIndex;
        for (std::size_t index = 0; index < universe.size(); ++index)
            arrayIndex.emplace(universe[index], index);

        const std::size_t universeSize = universe.size();
        const TempBitSet all = TempBitSet::full(universeSize);
        const TempBitSet none((universeSize + 63U) / 64U);
        std::vector<TempBitSet> in(function.blocks.size(), all);
        std::vector<TempBitSet> out(function.blocks.size(), all);
        in[*entryIndex] = none;

        const auto transfer =
            [&](const TacBlock &block, const TempBitSet &inputBits,
                std::size_t blockIndex, bool diagnose) -> TempBitSet
        {
            TempBitSet state = inputBits;
            for (std::size_t instructionIndex = 0;
                 instructionIndex < block.instructions.size();
                 ++instructionIndex)
            {
                const TacInstruction &instruction =
                    block.instructions[instructionIndex];
                const SymbolId *usedArray = nullptr;
                if (const auto *load =
                        std::get_if<ArrayLoadInstruction>(&instruction))
                    usedArray = &load->array;
                else if (const auto *store =
                             std::get_if<ArrayStoreInstruction>(&instruction))
                    usedArray = &store->array;

                if (usedArray != nullptr)
                {
                    const auto found = arrayIndex.find(*usedArray);
                    if (found != arrayIndex.end() &&
                        !state.test(found->second) && diagnose)
                    {
                        report("E_IR_ARRAY_NOT_INITIALIZED",
                               "local array SymbolId " +
                                   std::to_string(*usedArray) +
                                   " is not definitely initialized",
                               instructionSpan(instruction),
                               &function, blockIndex,
                               instructionIndex);
                    }
                    continue;
                }

                const auto *zero =
                    std::get_if<ArrayZeroInstruction>(&instruction);
                if (zero == nullptr)
                    continue;
                const auto found = arrayIndex.find(zero->array);
                if (found != arrayIndex.end())
                    state.set(found->second);
            }
            return state;
        };

        out[*entryIndex] =
            transfer(function.blocks[*entryIndex], none,
                     *entryIndex, false);

        bool changed = true;
        while (changed)
        {
            changed = false;
            for (std::size_t blockIndex = 0;
                 blockIndex < function.blocks.size(); ++blockIndex)
            {
                if (blockIndex == *entryIndex || !reachable[blockIndex])
                    continue;

                TempBitSet nextIn = all;
                bool hasReachablePredecessor = false;
                for (const std::size_t predecessor :
                     predecessors[blockIndex])
                {
                    if (!reachable[predecessor])
                        continue;
                    if (!hasReachablePredecessor)
                    {
                        nextIn = out[predecessor];
                        hasReachablePredecessor = true;
                    }
                    else
                    {
                        nextIn.intersectWith(out[predecessor]);
                    }
                }
                const TempBitSet nextOut =
                    transfer(function.blocks[blockIndex], nextIn,
                             blockIndex, false);
                if (nextIn != in[blockIndex] ||
                    nextOut != out[blockIndex])
                {
                    in[blockIndex] = nextIn;
                    out[blockIndex] = nextOut;
                    changed = true;
                }
            }
        }

        for (std::size_t blockIndex = 0;
             blockIndex < function.blocks.size(); ++blockIndex)
        {
            if (!reachable[blockIndex])
                continue;
            (void)transfer(
                function.blocks[blockIndex], in[blockIndex],
                blockIndex, true);
        }
    }

    void verifyCallSnapshots(
        const TacFunction &function,
        const std::unordered_map<TempId,
                                 std::vector<DefinitionSite>>
            &definitions,
        const std::vector<std::vector<std::size_t>> &predecessors,
        const std::vector<bool> &reachable,
        const std::optional<std::size_t> &entryIndex)
    {
        std::unordered_map<TempId, std::vector<UseSite>> allUses;
        std::unordered_map<TempId, std::vector<CallArgumentSite>>
            callArguments;

        for (std::size_t blockIndex = 0;
             blockIndex < function.blocks.size(); ++blockIndex)
        {
            const TacBlock &block =
                function.blocks[blockIndex];
            for (std::size_t instructionIndex = 0;
                 instructionIndex < block.instructions.size();
                 ++instructionIndex)
            {
                const TacInstruction &instruction =
                    block.instructions[instructionIndex];
                std::vector<TempId> uses;
                std::vector<TempId> defs;
                collectInstructionUsesAndDefinitions(
                    instruction, uses, defs);
                const auto *call =
                    std::get_if<CallInstruction>(&instruction);
                for (const TempId id : uses)
                {
                    if (static_cast<std::uint64_t>(id) >=
                        function.tempCount)
                        continue;
                    allUses[id].push_back(
                        UseSite{
                            blockIndex, instructionIndex,
                            call != nullptr});
                }
                if (call != nullptr)
                {
                    for (std::size_t argumentIndex = 0;
                         argumentIndex < call->arguments.size();
                         ++argumentIndex)
                    {
                        const TempId id =
                            call->arguments[argumentIndex].id;
                        if (static_cast<std::uint64_t>(id) >=
                            function.tempCount)
                            continue;
                        callArguments[id].push_back(
                            CallArgumentSite{
                                call, blockIndex,
                                instructionIndex, argumentIndex});
                    }
                }
            }
        }

        std::vector<std::vector<std::uint64_t>> dominators;
        if (entryIndex && !callArguments.empty())
            dominators = computeDominators(
                function.blocks.size(), predecessors,
                reachable, *entryIndex);

        const auto isReachable =
            [&](std::size_t index)
            {
                return index < reachable.size() &&
                       reachable[index];
            };
        const auto dominates =
            [&](std::size_t definitionBlock,
                std::size_t callBlock)
            {
                return definitionBlock < dominators.size() &&
                       callBlock < dominators.size() &&
                       !dominators[callBlock].empty() &&
                       definitionBlock / 64U <
                           dominators[callBlock].size() &&
                       (dominators[callBlock][definitionBlock / 64U] &
                        (std::uint64_t{1} <<
                         (definitionBlock % 64U))) != 0;
            };

        std::unordered_set<TempId> reportedReuse;
        for (const auto &entry : callArguments)
        {
            const TempId temp = entry.first;
            const std::vector<CallArgumentSite> &sites = entry.second;
            if (sites.size() > 1 &&
                reportedReuse.insert(temp).second)
            {
                report("E_IR_CALL_ARGUMENT_REUSED",
                       "TempId " + std::to_string(temp) +
                           " is reused across CALL argument positions",
                       sites.front().call->span, &function,
                       sites.front().blockIndex,
                       sites.front().instructionIndex);
            }

            const auto allUseFound = allUses.find(temp);
            if (allUseFound == allUses.end() ||
                allUseFound->second.size() != 1)
            {
                report("E_IR_CALL_SNAPSHOT_REUSED",
                       "CALL snapshot TempId " +
                           std::to_string(temp) +
                           " is consumed more than once",
                       sites.front().call->span, &function,
                       sites.front().blockIndex,
                       sites.front().instructionIndex);
            }

            const auto defsFound = definitions.find(temp);
            if (defsFound == definitions.end() ||
                defsFound->second.empty())
            {
                report("E_IR_CALL_SNAPSHOT_MISSING",
                       "CALL argument TempId " +
                           std::to_string(temp) +
                           " has no snapshot ASSIGN",
                       sites.front().call->span, &function,
                       sites.front().blockIndex,
                       sites.front().instructionIndex);
                continue;
            }
            if (defsFound->second.size() != 1)
            {
                report("E_IR_CALL_SNAPSHOT_MULTIPLE_DEFINITIONS",
                       "CALL snapshot TempId " +
                           std::to_string(temp) +
                           " must have exactly one definition",
                       sites.front().call->span, &function,
                       sites.front().blockIndex,
                       sites.front().instructionIndex);
                continue;
            }

            const DefinitionSite &definition =
                defsFound->second.front();
            const auto *assignment =
                std::get_if<AssignInstruction>(
                    definition.instruction);
            const auto *targetTemp =
                assignment == nullptr
                    ? nullptr
                    : std::get_if<TempRef>(
                          &assignment->target.storage);
            if (assignment == nullptr ||
                targetTemp == nullptr ||
                targetTemp->id != temp)
            {
                report("E_IR_CALL_SNAPSHOT_NOT_ASSIGN",
                       "CALL snapshot definition is not an ASSIGN "
                       "to the argument Temp",
                       sites.front().call->span, &function,
                       sites.front().blockIndex,
                       sites.front().instructionIndex);
            }

            for (const CallArgumentSite &site : sites)
            {
                bool definedBefore = false;
                if (definition.blockIndex == site.blockIndex)
                {
                    definedBefore =
                        definition.instructionIndex <
                        site.instructionIndex;
                }
                else if (isReachable(site.blockIndex))
                {
                    definedBefore =
                        dominates(
                            definition.blockIndex,
                            site.blockIndex);
                }
                if (!definedBefore)
                {
                    report("E_IR_CALL_SNAPSHOT_NOT_DEFINED_BEFORE",
                           "CALL snapshot is not defined before the CALL",
                           site.call->span, &function,
                           site.blockIndex,
                           site.instructionIndex);
                }
            }
        }
    }

    std::vector<std::vector<std::uint64_t>> computeDominators(
        std::size_t blockCount,
        const std::vector<std::vector<std::size_t>> &predecessors,
        const std::vector<bool> &reachable,
        std::size_t entryIndex) const
    {
        const std::size_t words = (blockCount + 63U) / 64U;
        std::vector<std::vector<std::uint64_t>> dominators(
            blockCount, std::vector<std::uint64_t>(words, 0));
        if (entryIndex >= blockCount ||
            !reachable[entryIndex])
            return dominators;

        std::vector<std::uint64_t> top(words, 0);
        for (std::size_t index = 0; index < blockCount; ++index)
        {
            if (reachable[index])
                top[index / 64U] |=
                    std::uint64_t{1} << (index % 64U);
        }
        dominators[entryIndex][entryIndex / 64U] |=
            std::uint64_t{1} << (entryIndex % 64U);
        for (std::size_t index = 0; index < blockCount; ++index)
        {
            if (index != entryIndex && reachable[index])
                dominators[index] = top;
        }

        bool changed = true;
        while (changed)
        {
            changed = false;
            for (std::size_t blockIndex = 0;
                 blockIndex < blockCount; ++blockIndex)
            {
                if (blockIndex == entryIndex ||
                    !reachable[blockIndex])
                    continue;
                std::vector<std::uint64_t> next = top;
                bool first = true;
                for (const std::size_t predecessor :
                     predecessors[blockIndex])
                {
                    if (!reachable[predecessor])
                        continue;
                    if (first)
                    {
                        next = dominators[predecessor];
                        first = false;
                    }
                    else
                    {
                        for (std::size_t word = 0;
                             word < words; ++word)
                            next[word] &=
                                dominators[predecessor][word];
                    }
                }
                next[blockIndex / 64U] |=
                    std::uint64_t{1} << (blockIndex % 64U);
                if (next != dominators[blockIndex])
                {
                    dominators[blockIndex] = std::move(next);
                    changed = true;
                }
            }
        }
        return dominators;
    }

    const TacProgram &program_;
    DiagnosticList diagnostics_;
    std::unordered_map<SymbolId, const TacSymbolInfo *> symbolsById_;
    std::unordered_map<SymbolId, const TacFunction *>
        functionsBySymbol_;
};

} // namespace

IrVerificationResult IrVerifier::verify(
    const TacProgram &program) const
{
    ProgramVerifier verifier(program);
    DiagnosticList diagnostics = verifier.run();
    if (!diagnostics.empty())
        return IrVerificationResult(std::move(diagnostics));
    return IrVerificationResult(VerifiedTacProgram(program));
}

} // namespace cfront
