#include "cfront/tac_printer.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace cfront
{

namespace
{

std::string unsignedDecimal(std::uint64_t value)
{
    if (value == 0)
        return "0";

    std::string result;
    while (value != 0)
    {
        result.push_back(
            static_cast<char>('0' + value % 10U));
        value /= 10U;
    }
    std::reverse(result.begin(), result.end());
    return result;
}

std::string signedDecimal(std::int64_t value)
{
    if (value >= 0)
    {
        return unsignedDecimal(
            static_cast<std::uint64_t>(value));
    }

    const std::uint64_t magnitude =
        static_cast<std::uint64_t>(-(value + 1)) + 1U;
    return "-" + unsignedDecimal(magnitude);
}

std::string hex64(std::uint64_t value)
{
    static constexpr char digits[] =
        "0123456789abcdef";
    std::string result(16, '0');
    for (std::size_t index = 0; index < 16; ++index)
    {
        const std::size_t shift = (15U - index) * 4U;
        result[index] =
            digits[(value >> shift) & 0xFU];
    }
    return result;
}

std::string printConstant(const TacConstant &constant)
{
    if (const auto *integer =
            std::get_if<IntConstant>(&constant))
    {
        return "i:" + signedDecimal(integer->value);
    }
    if (const auto *floating =
            std::get_if<FloatConstant>(&constant))
    {
        return "f64:0x" + hex64(floating->binary64Bits);
    }
    if (const auto *character =
            std::get_if<CharConstant>(&constant))
    {
        return "c:" +
               unsignedDecimal(
                   static_cast<std::uint64_t>(
                       character->value));
    }
    return {};
}

std::string printGlobalInitializer(
    const TacGlobalInitializer &initializer)
{
    if (const auto *constant =
            std::get_if<TacConstant>(&initializer))
        return printConstant(*constant);
    if (std::holds_alternative<ArrayZeroInitializer>(initializer))
        return "ZERO";
    return {};
}

std::string printSymbol(SymbolId id)
{
    return "s" + unsignedDecimal(id);
}

std::string printTemp(TempId id)
{
    return "%t" + unsignedDecimal(id);
}

std::string printBlock(BlockId id)
{
    return "bb" + unsignedDecimal(id);
}

std::string printOperand(const TacOperand &operand)
{
    if (const auto *constant =
            std::get_if<TacConstant>(&operand.storage))
    {
        return printConstant(*constant);
    }
    if (const auto *symbol =
            std::get_if<SymbolRef>(&operand.storage))
    {
        return printSymbol(symbol->id);
    }
    if (const auto *temp =
            std::get_if<TempRef>(&operand.storage))
    {
        return printTemp(temp->id);
    }
    return {};
}

std::string printTempTarget(
    TempId id, TacType type)
{
    return printTemp(id) + " : " +
           tacTypeName(type);
}

std::string printValueType(
    TacType type,
    const std::optional<std::uint32_t> &arrayLength)
{
    std::string result = tacTypeName(type);
    if (arrayLength)
    {
        result += '[';
        result += unsignedDecimal(*arrayLength);
        result += ']';
    }
    return result;
}

std::string printCallArguments(
    const std::vector<TempRef> &arguments)
{
    std::string result = "(";
    for (std::size_t index = 0;
         index < arguments.size(); ++index)
    {
        if (index != 0)
            result += ", ";
        result += printTemp(arguments[index].id);
    }
    result += ")";
    return result;
}

std::string printInstruction(
    const TacInstruction &instruction)
{
    if (const auto *assign =
            std::get_if<AssignInstruction>(&instruction))
    {
        if (const auto *symbol =
                std::get_if<SymbolRef>(
                    &assign->target.storage))
        {
            return "ASSIGN " + printSymbol(symbol->id) +
                   ", " + printOperand(assign->source);
        }
        if (const auto *temp =
                std::get_if<TempRef>(
                    &assign->target.storage))
        {
            return printTempTarget(
                       temp->id, assign->target.type) +
                   " = ASSIGN " +
                   printOperand(assign->source);
        }
        return {};
    }

    if (const auto *unary =
            std::get_if<UnaryInstruction>(&instruction))
    {
        return printTempTarget(
                   unary->result, unary->resultType) +
               " = UNARY " +
               unaryOpName(unary->op) +
               " " + printOperand(unary->operand);
    }

    if (const auto *binary =
            std::get_if<BinaryInstruction>(&instruction))
    {
        return printTempTarget(
                   binary->result, binary->resultType) +
               " = BINARY " +
               binaryOpName(binary->op) +
               " " + printOperand(binary->left) +
               ", " + printOperand(binary->right);
    }

    if (const auto *compare =
            std::get_if<CompareInstruction>(&instruction))
    {
        return printTempTarget(
                   compare->result, TacType::INT) +
               " = COMPARE " +
               compareOpName(compare->op) +
               " " + printOperand(compare->left) +
               ", " + printOperand(compare->right);
    }

    if (const auto *cast =
            std::get_if<CastInstruction>(&instruction))
    {
        return printTempTarget(
                   cast->result, cast->resultType) +
               " = CAST " +
               castKindName(cast->kind) +
               " " + printOperand(cast->operand);
    }

    if (const auto *call =
            std::get_if<CallInstruction>(&instruction))
    {
        std::string result;
        if (call->result)
        {
            result = printTempTarget(
                         *call->result,
                         call->resultType) +
                     " = ";
        }
        result += "CALL " +
                  printSymbol(call->targetFunction) +
                  printCallArguments(call->arguments);
        return result;
    }

    if (const auto *jump =
            std::get_if<JumpInstruction>(&instruction))
    {
        return "JUMP " + printBlock(jump->target);
    }

    if (const auto *branch =
            std::get_if<BranchInstruction>(&instruction))
    {
        return "BRANCH " +
               printOperand(branch->condition) +
               ", " + printBlock(branch->trueBlock) +
               ", " + printBlock(branch->falseBlock);
    }

    if (const auto *returned =
            std::get_if<ReturnInstruction>(&instruction))
    {
        if (returned->value)
            return "RETURN " + printOperand(*returned->value);
        return "RETURN";
    }

    if (const auto *zero =
            std::get_if<ArrayZeroInstruction>(&instruction))
    {
        return "ARRAY_ZERO " + printSymbol(zero->array);
    }

    if (const auto *load =
            std::get_if<ArrayLoadInstruction>(&instruction))
    {
        return printTempTarget(
                   load->result, load->resultType) +
               " = ARRAY_LOAD " +
               printSymbol(load->array) +
               "[" + printOperand(load->index) + "]";
    }

    if (const auto *store =
            std::get_if<ArrayStoreInstruction>(&instruction))
    {
        return "ARRAY_STORE " +
               printSymbol(store->array) +
               "[" + printOperand(store->index) +
               "], " + printOperand(store->value);
    }

    return {};
}

const TacSymbolInfo *findSymbol(
    const TacProgram &program, SymbolId id)
{
    for (const TacSymbolInfo &symbol : program.symbols)
    {
        if (symbol.id == id)
            return &symbol;
    }
    return nullptr;
}

} // namespace

std::string TacPrinter::print(
    const VerifiedTacProgram &verified) const
{
    const TacProgram &program = verified.program();
    std::string result;

    for (const TacGlobal &global : program.globals)
    {
        const TacSymbolInfo *symbol =
            findSymbol(program, global.symbol);
        if (symbol == nullptr)
            continue;
        result += "GLOBAL ";
        result += printSymbol(symbol->id);
        result += " " + symbol->sourceName;
        result += " : ";
        result += printValueType(
            symbol->type, symbol->arrayLength);
        result += " = ";
        result += printGlobalInitializer(global.initializer);
        result += '\n';
    }

    for (const TacFunction &function : program.functions)
    {
        result += "FUNCTION_BEGIN ";
        result += printSymbol(function.symbol);
        result += " " + function.sourceName + "(";
        for (std::size_t index = 0;
             index < function.parameters.size(); ++index)
        {
            if (index != 0)
                result += ", ";
            result += tacTypeName(
                function.parameters[index].type);
        }
        result += ") -> ";
        result += tacTypeName(function.returnType);
        result += '\n';

        for (const TacParameter &parameter :
             function.parameters)
        {
            result += "  PARAM ";
            result += printSymbol(parameter.symbol);
            result += " " + parameter.sourceName;
            result += " : ";
            result += tacTypeName(parameter.type);
            result += '\n';
        }

        for (const TacLocal &local : function.locals)
        {
            const TacSymbolInfo *symbol =
                findSymbol(program, local.symbol);
            if (symbol == nullptr)
                continue;
            result += "  LOCAL ";
            result += printSymbol(symbol->id);
            result += " " + symbol->sourceName;
            result += " : ";
            result += printValueType(
                local.type, symbol->arrayLength);
            result += '\n';
        }

        for (const TacBlock &block : function.blocks)
        {
            result += "  BLOCK ";
            result += printBlock(block.id);
            result += ":\n";
            for (const TacInstruction &instruction :
                 block.instructions)
            {
                result += "    ";
                result += printInstruction(instruction);
                result += '\n';
            }
        }

        result += "FUNCTION_END ";
        result += printSymbol(function.symbol);
        result += '\n';
    }

    return result;
}

} // namespace cfront
