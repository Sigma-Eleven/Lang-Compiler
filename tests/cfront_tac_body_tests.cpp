#include "cfront/tac_generator.hpp"

#include "cfront/ast.hpp"
#include "cfront/parser.hpp"
#include "cfront/semantic_analyzer.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>

namespace
{

using namespace cfront;

struct Failure : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

void check(bool condition, const std::string &message)
{
    if (!condition)
        throw Failure(message);
}

SourceSpan span(std::size_t offset, std::size_t line, std::size_t column)
{
    return {{offset, line, column}, {offset + 1, line, column + 1}};
}

struct Fixture
{
    ParseResult parsed;
    SemanticResult semantic;
};

Fixture analyzeSource(std::string source)
{
    Parser parser(std::move(source));
    ParseResult parsed = parser.parse();
    check(!parsed.hasErrors() && parsed.translationUnit != nullptr,
          "fixture source failed to parse");

    SemanticAnalyzer analyzer;
    SemanticResult semantic =
        analyzer.analyze(*parsed.translationUnit);
    check(semantic.success && semantic.model != nullptr &&
              !semantic.hasErrors(),
          "fixture source failed semantic analysis");
    return Fixture{std::move(parsed), std::move(semantic)};
}

TacGenerationResult generate(Fixture &fixture)
{
    TacGenerator generator;
    return generator.generate(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
}

const Diagnostic *findDiagnostic(
    const DiagnosticList &diagnostics, const char *code)
{
    for (const Diagnostic &diagnostic : diagnostics)
    {
        if (diagnostic.code == code)
            return &diagnostic;
    }
    return nullptr;
}

std::uint64_t bitsOf(double value)
{
    return floatConstantFromDouble(value).binary64Bits;
}

const TacSymbolInfo &tacSymbol(
    const TacProgram &program, SymbolId id)
{
    for (const TacSymbolInfo &symbol : program.symbols)
    {
        if (symbol.id == id)
            return symbol;
    }
    throw Failure("TacProgram is missing SymbolId " +
                  std::to_string(id));
}

const TacFunction &functionNamed(
    const TacProgram &program, const std::string &name)
{
    const TacFunction *found = nullptr;
    for (const TacFunction &function : program.functions)
    {
        if (function.sourceName == name)
        {
            check(found == nullptr,
                  "duplicate TacFunction for '" + name + "'");
            found = &function;
        }
    }
    check(found != nullptr,
          "TacProgram is missing function '" + name + "'");
    return *found;
}

SymbolId functionIdNamed(
    Fixture &fixture, const std::string &name)
{
    for (const DeclarationPtr &declaration :
         fixture.parsed.translationUnit->declarations)
    {
        if (const auto *definition =
                dynamic_cast<const FunctionDefinition *>(
                    declaration.get()))
        {
            if (definition->signature.name == name)
            {
                const std::optional<SymbolId> id =
                    fixture.semantic.model->declarationSymbol(
                        *definition);
                check(id.has_value(),
                      "function has no declaration symbol");
                return *id;
            }
        }
    }
    throw Failure("AST is missing function '" + name + "'");
}

SymbolId globalIdNamed(
    Fixture &fixture, const std::string &name)
{
    for (const DeclarationPtr &declaration :
         fixture.parsed.translationUnit->declarations)
    {
        if (const auto *variable =
                dynamic_cast<const VariableDeclaration *>(
                    declaration.get()))
        {
            if (variable->name == name)
            {
                const std::optional<SymbolId> id =
                    fixture.semantic.model->declarationSymbol(
                        *variable);
                check(id.has_value(),
                      "global has no declaration symbol");
                return *id;
            }
        }
    }
    throw Failure("AST is missing global '" + name + "'");
}

SymbolId ownedIdNamed(
    Fixture &fixture, const std::string &functionName,
    SymbolKind kind, const std::string &name,
    std::size_t occurrence = 0)
{
    const SymbolId owner =
        functionIdNamed(fixture, functionName);
    std::size_t seen = 0;
    for (const Symbol &symbol :
         fixture.semantic.model->symbolTable().symbols())
    {
        if (symbol.kind != kind ||
            symbol.ownerFunction != owner ||
            symbol.name != name)
            continue;
        if (seen == occurrence)
            return symbol.id;
        ++seen;
    }
    throw Failure("missing " + std::string(
                      kind == SymbolKind::PARAMETER
                          ? "parameter '"
                          : "local '") +
                  name + "' in function '" + functionName + "'");
}

const TacBlock &blockAt(
    const TacFunction &function, BlockId id,
    const std::string &label)
{
    check(id < function.blocks.size() &&
              function.blocks[id].id == id,
          label + ": missing or non-dense block");
    return function.blocks[id];
}

const TacInstruction &instructionAt(
    const TacBlock &block, std::size_t index,
    const std::string &label)
{
    check(index < block.instructions.size(),
          label + ": instruction index is out of range");
    return block.instructions[index];
}

const AssignInstruction &requireAssign(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *value =
        std::get_if<AssignInstruction>(&instruction);
    check(value != nullptr, label + ": expected ASSIGN");
    return *value;
}

const CastInstruction &requireCast(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *value =
        std::get_if<CastInstruction>(&instruction);
    check(value != nullptr, label + ": expected CAST");
    return *value;
}

const BinaryInstruction &requireBinary(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *value =
        std::get_if<BinaryInstruction>(&instruction);
    check(value != nullptr, label + ": expected BINARY");
    return *value;
}

const CallInstruction &requireCall(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *value =
        std::get_if<CallInstruction>(&instruction);
    check(value != nullptr, label + ": expected CALL");
    return *value;
}

const BranchInstruction &requireBranch(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *value =
        std::get_if<BranchInstruction>(&instruction);
    check(value != nullptr, label + ": expected BRANCH");
    return *value;
}

const JumpInstruction &requireJump(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *value =
        std::get_if<JumpInstruction>(&instruction);
    check(value != nullptr, label + ": expected JUMP");
    return *value;
}

const ReturnInstruction &requireReturn(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *value =
        std::get_if<ReturnInstruction>(&instruction);
    check(value != nullptr, label + ": expected RETURN");
    return *value;
}

void requireTempOperand(
    const TacOperand &operand, TacType type, TempId id,
    const std::string &label)
{
    check(operand.type == type &&
              std::holds_alternative<TempRef>(operand.storage) &&
              std::get<TempRef>(operand.storage).id == id,
          label + ": expected matching TempRef operand");
}

void requireSymbolOperand(
    const TacOperand &operand, TacType type, SymbolId id,
    const std::string &label)
{
    check(operand.type == type &&
              std::holds_alternative<SymbolRef>(operand.storage) &&
              std::get<SymbolRef>(operand.storage).id == id,
          label + ": expected matching SymbolRef operand");
}

void requireSymbolTarget(
    const TacTarget &target, TacType type, SymbolId id,
    const std::string &label)
{
    check(target.type == type &&
              std::holds_alternative<SymbolRef>(target.storage) &&
              std::get<SymbolRef>(target.storage).id == id,
          label + ": expected matching symbol target");
}

void requireIntConstant(
    const TacOperand &operand, std::int64_t expected,
    const std::string &label)
{
    check(operand.type == TacType::INT &&
              std::holds_alternative<TacConstant>(operand.storage) &&
              std::holds_alternative<IntConstant>(
                  std::get<TacConstant>(operand.storage)) &&
              std::get<IntConstant>(
                  std::get<TacConstant>(operand.storage)).value ==
                  expected,
          label + ": expected integer constant");
}

void validateTempOperand(
    const TacOperand &operand, TempCount tempCount,
    const std::string &label)
{
    if (const auto *temp =
            std::get_if<TempRef>(&operand.storage))
    {
        check(static_cast<TempCount>(temp->id) < tempCount,
              label + ": operand TempId is out of range");
    }
}

void validateInstructionTemps(
    const TacInstruction &instruction, TempCount tempCount,
    const std::string &label)
{
    std::visit(
        [&](const auto &item)
        {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, AssignInstruction>)
            {
                validateTempOperand(item.source, tempCount, label);
                if (const auto *temp =
                        std::get_if<TempRef>(
                            &item.target.storage))
                {
                    check(static_cast<TempCount>(temp->id) <
                              tempCount,
                          label +
                              ": target TempId is out of range");
                }
            }
            else if constexpr (std::is_same_v<T, UnaryInstruction>)
            {
                check(static_cast<TempCount>(item.result) <
                          tempCount,
                      label + ": unary result is out of range");
                validateTempOperand(
                    item.operand, tempCount, label);
            }
            else if constexpr (
                std::is_same_v<T, BinaryInstruction>)
            {
                check(static_cast<TempCount>(item.result) <
                          tempCount,
                      label + ": binary result is out of range");
                validateTempOperand(
                    item.left, tempCount, label);
                validateTempOperand(
                    item.right, tempCount, label);
            }
            else if constexpr (
                std::is_same_v<T, CompareInstruction>)
            {
                check(static_cast<TempCount>(item.result) <
                          tempCount,
                      label + ": compare result is out of range");
                validateTempOperand(
                    item.left, tempCount, label);
                validateTempOperand(
                    item.right, tempCount, label);
            }
            else if constexpr (std::is_same_v<T, CastInstruction>)
            {
                check(static_cast<TempCount>(item.result) <
                          tempCount,
                      label + ": cast result is out of range");
                validateTempOperand(
                    item.operand, tempCount, label);
            }
            else if constexpr (std::is_same_v<T, CallInstruction>)
            {
                if (item.result)
                {
                    check(static_cast<TempCount>(*item.result) <
                              tempCount,
                          label + ": call result is out of range");
                }
                for (const TempRef argument : item.arguments)
                {
                    check(static_cast<TempCount>(argument.id) <
                              tempCount,
                          label +
                              ": call argument is out of range");
                }
            }
            else if constexpr (
                std::is_same_v<T, BranchInstruction>)
            {
                validateTempOperand(
                    item.condition, tempCount, label);
            }
            else if constexpr (std::is_same_v<T, ReturnInstruction>)
            {
                if (item.value)
                    validateTempOperand(
                        *item.value, tempCount, label);
            }
        },
        instruction);
}

void collectInstructionTemps(
    const TacInstruction &instruction,
    std::vector<TempId> &uses,
    std::vector<TempId> &definitions)
{
    const auto addUse =
        [&](const TacOperand &operand)
        {
            if (const auto *temp =
                    std::get_if<TempRef>(&operand.storage))
                uses.push_back(temp->id);
        };

    std::visit(
        [&](const auto &item)
        {
            using T = std::decay_t<decltype(item)>;
            if constexpr (std::is_same_v<T, AssignInstruction>)
            {
                addUse(item.source);
                if (const auto *temp =
                        std::get_if<TempRef>(
                            &item.target.storage))
                    definitions.push_back(temp->id);
            }
            else if constexpr (std::is_same_v<T, UnaryInstruction>)
            {
                addUse(item.operand);
                definitions.push_back(item.result);
            }
            else if constexpr (
                std::is_same_v<T, BinaryInstruction>)
            {
                definitions.push_back(item.result);
                addUse(item.left);
                addUse(item.right);
            }
            else if constexpr (
                std::is_same_v<T, CompareInstruction>)
            {
                addUse(item.left);
                addUse(item.right);
                definitions.push_back(item.result);
            }
            else if constexpr (std::is_same_v<T, CastInstruction>)
            {
                addUse(item.operand);
                definitions.push_back(item.result);
            }
            else if constexpr (std::is_same_v<T, CallInstruction>)
            {
                for (const TempRef argument : item.arguments)
                    uses.push_back(argument.id);
                if (item.result)
                    definitions.push_back(*item.result);
            }
            else if constexpr (
                std::is_same_v<T, BranchInstruction>)
            {
                addUse(item.condition);
            }
            else if constexpr (std::is_same_v<T, ReturnInstruction>)
            {
                if (item.value)
                    addUse(*item.value);
            }
        },
        instruction);
}

std::vector<bool> transferTemps(
    const TacBlock &block, std::vector<bool> input,
    bool requireAssigned)
{
    std::vector<bool> state = std::move(input);
    for (const TacInstruction &instruction :
         block.instructions)
    {
        std::vector<TempId> uses;
        std::vector<TempId> definitions;
        collectInstructionTemps(
            instruction, uses, definitions);
        for (const TempId id : uses)
        {
            check(id < state.size(),
                  "temp use is outside tempCount");
            if (requireAssigned)
                check(state[id],
                      "temp used before definite assignment");
        }
        for (const TempId id : definitions)
        {
            check(id < state.size(),
                  "temp definition is outside tempCount");
            state[id] = true;
        }
    }
    return state;
}

void validateTempMustAssignment(const TacFunction &function)
{
    check(function.tempCount <=
              static_cast<TempCount>(
                  std::numeric_limits<TempId>::max()) +
                  1U,
          "tempCount exceeds representable TempId range");
    const std::size_t blockCount = function.blocks.size();
    std::vector<std::vector<BlockId>> predecessors(blockCount);
    for (const TacBlock &block : function.blocks)
    {
        const TacInstruction &terminator =
            block.instructions.back();
        if (const auto *jump =
                std::get_if<JumpInstruction>(&terminator))
            predecessors[jump->target].push_back(block.id);
        else if (const auto *branch =
                     std::get_if<BranchInstruction>(&terminator))
        {
            predecessors[branch->trueBlock].push_back(block.id);
            predecessors[branch->falseBlock].push_back(block.id);
        }
    }

    const std::size_t tempSlots =
        static_cast<std::size_t>(function.tempCount);
    const std::vector<bool> allTemps(tempSlots, true);
    const std::vector<bool> noTemps(tempSlots, false);
    std::vector<std::vector<bool>> in(
        blockCount, allTemps);
    std::vector<std::vector<bool>> out(
        blockCount, allTemps);
    in[function.entryBlock] = noTemps;
    out[function.entryBlock] = transferTemps(
        function.blocks[function.entryBlock],
        noTemps, false);

    bool changed = true;
    while (changed)
    {
        changed = false;
        for (std::size_t index = 0; index < blockCount; ++index)
        {
            if (index == function.entryBlock)
                continue;
            check(!predecessors[index].empty(),
                  "reachable block has no predecessor");
            std::vector<bool> nextIn = allTemps;
            for (const BlockId predecessor :
                 predecessors[index])
            {
                for (std::size_t temp = 0;
                     temp < tempSlots; ++temp)
                    nextIn[temp] =
                        nextIn[temp] &&
                        out[predecessor][temp];
            }
            const std::vector<bool> nextOut =
                transferTemps(
                    function.blocks[index], nextIn, false);
            if (nextIn != in[index] ||
                nextOut != out[index])
            {
                in[index] = nextIn;
                out[index] = nextOut;
                changed = true;
            }
        }
    }

    for (std::size_t index = 0; index < blockCount; ++index)
        (void)transferTemps(
            function.blocks[index], in[index], true);
}

void validateFunctionCfg(const TacFunction &function)
{
    check(!function.blocks.empty() &&
              function.entryBlock < function.blocks.size(),
          "function has no valid entry block");
    std::vector<std::vector<BlockId>> successors(
        function.blocks.size());
    std::vector<std::size_t> predecessors(
        function.blocks.size(), 0);

    for (std::size_t i = 0; i < function.blocks.size(); ++i)
    {
        const TacBlock &block = function.blocks[i];
        check(block.id == i, "block IDs are not dense");
        check(!block.instructions.empty(), "basic block is empty");
        std::size_t terminatorCount = 0;
        for (std::size_t j = 0;
             j < block.instructions.size(); ++j)
        {
            const bool terminator =
                isTerminator(block.instructions[j]);
            if (terminator)
                ++terminatorCount;
            check(!terminator ||
                      j + 1 == block.instructions.size(),
                  "terminator is not the final instruction");
            validateInstructionTemps(
                block.instructions[j], function.tempCount,
                "function CFG");
        }
        check(terminatorCount == 1,
              "basic block does not have exactly one terminator");

        const TacInstruction &terminator =
            block.instructions.back();
        if (const auto *jump =
                std::get_if<JumpInstruction>(&terminator))
        {
            check(jump->target < function.blocks.size(),
                  "JUMP target does not exist");
            successors[i].push_back(jump->target);
            ++predecessors[jump->target];
        }
        else if (const auto *branch =
                     std::get_if<BranchInstruction>(&terminator))
        {
            check(branch->trueBlock < function.blocks.size() &&
                      branch->falseBlock < function.blocks.size(),
                  "BRANCH target does not exist");
            successors[i].push_back(branch->trueBlock);
            successors[i].push_back(branch->falseBlock);
            ++predecessors[branch->trueBlock];
            ++predecessors[branch->falseBlock];
        }
        else
        {
            check(std::holds_alternative<ReturnInstruction>(
                      terminator),
                  "unknown terminator kind");
        }
    }

    check(predecessors[function.entryBlock] == 0,
          "entry block has a predecessor");

    std::vector<bool> reachable(function.blocks.size(), false);
    std::vector<BlockId> worklist{function.entryBlock};
    while (!worklist.empty())
    {
        const BlockId block = worklist.back();
        worklist.pop_back();
        if (reachable[block])
            continue;
        reachable[block] = true;
        for (const BlockId successor : successors[block])
            worklist.push_back(successor);
    }
    for (const bool seen : reachable)
        check(seen, "unreachable block generated");

    validateTempMustAssignment(function);
}

void testEmptyFunctionImplicitVoidReturn()
{
    Fixture fixture = analyzeSource("void empty() {}\n");
    TacGenerationResult result = generate(fixture);
    check(result.succeeded() && result.program() != nullptr &&
              result.diagnostics().empty(),
          "empty void function generation failed");

    const TacFunction &function =
        functionNamed(*result.program(), "empty");
    const SymbolId functionId =
        functionIdNamed(fixture, "empty");
    check(function.symbol == functionId &&
              function.returnType == TacType::VOID &&
              function.parameters.empty() &&
              function.locals.empty() &&
              function.tempCount == 0 &&
              function.entryBlock == 0 &&
              function.blocks.size() == 1,
          "empty function metadata or block count mismatch");
    const TacBlock &entry = function.blocks[0];
    check(entry.instructions.size() == 1,
          "empty function must contain only implicit RETURN");
    const ReturnInstruction &returned =
        requireReturn(entry.instructions[0], "empty function");
    check(!returned.value,
          "implicit void RETURN unexpectedly carries a value");
    validateFunctionCfg(function);
}

void testParametersAndReturnConversion()
{
    Fixture fixture = analyzeSource(
        "int convert(int x, char c) { return c; }\n");
    TacGenerationResult result = generate(fixture);
    check(result.succeeded() && result.program() != nullptr,
          "parameter function generation failed");

    const TacFunction &function =
        functionNamed(*result.program(), "convert");
    const SymbolId xId = ownedIdNamed(
        fixture, "convert", SymbolKind::PARAMETER, "x");
    const SymbolId cId = ownedIdNamed(
        fixture, "convert", SymbolKind::PARAMETER, "c");
    check(function.parameters.size() == 2 &&
              function.parameters[0].symbol == xId &&
              function.parameters[0].type == TacType::INT &&
              function.parameters[1].symbol == cId &&
              function.parameters[1].type == TacType::CHAR &&
              function.locals.empty(),
          "parameter metadata mismatch");

    const TacBlock &entry = blockAt(function, 0, "convert");
    check(entry.instructions.size() == 2,
          "parameter conversion instruction count mismatch");
    const CastInstruction &cast = requireCast(
        entry.instructions[0], "return char implicit cast");
    check(cast.kind == CastKind::CHAR_TO_INT &&
              cast.result == 0 &&
              cast.resultType == TacType::INT,
          "return implicit conversion kind or result mismatch");
    requireSymbolOperand(
        cast.operand, TacType::CHAR, cId,
        "return char source");
    const ReturnInstruction &returned =
        requireReturn(entry.instructions[1], "convert return");
    check(returned.value.has_value(),
          "non-void return carries no value");
    requireTempOperand(
        *returned.value, TacType::INT, 0,
        "converted return value");
    validateFunctionCfg(function);
}

void testIndependentFunctionIdsAndMultipleFunctions()
{
    Fixture fixture = analyzeSource(
        "int first(int x) { return x + 1; }\n"
        "int second(int y) { return y + 2; }\n");
    TacGenerationResult result = generate(fixture);
    check(result.succeeded() && result.program() != nullptr,
          "multi-function translation unit failed");
    check(result.program()->functions.size() == 2,
          "multi-function count mismatch");

    for (const TacFunction &function :
         result.program()->functions)
    {
        check(function.tempCount == 2 &&
                  function.blocks.size() == 1 &&
                  function.entryBlock == 0,
              "function-local Temp/Block numbering was not reset");
        const TacBlock &entry = function.blocks[0];
        const AssignInstruction &snapshot =
            requireAssign(entry.instructions.at(0),
                          "binary left snapshot");
        check(snapshot.target.type == TacType::INT &&
                  std::holds_alternative<TempRef>(
                      snapshot.target.storage) &&
                  std::get<TempRef>(
                      snapshot.target.storage).id == 0 &&
                  snapshot.source.type == TacType::INT &&
                  std::holds_alternative<SymbolRef>(
                      snapshot.source.storage),
              "per-function left-symbol snapshot mismatch");
        const BinaryInstruction &binary =
            requireBinary(entry.instructions.at(1),
                          "function return add");
        check(binary.result == 1 &&
                  binary.op == BinaryOp::ADD &&
                  binary.resultType == TacType::INT,
              "per-function binary temp mismatch");
        check(requireReturn(
                  entry.instructions.at(2),
                  "function return").value.has_value(),
              "non-void function return value missing");
        validateFunctionCfg(function);
    }
}

void testGlobalInitializersAndNoFunctionPrologue()
{
    Fixture fixture = analyzeSource(
        "int gi;\n"
        "float gf = 1.5;\n"
        "char gc = 'A';\n"
        "void f() { gi = 1; }\n");
    TacGenerationResult result = generate(fixture);
    check(result.succeeded() && result.program() != nullptr,
          "global plus function generation failed");

    const TacProgram &program = *result.program();
    const SymbolId giId = globalIdNamed(fixture, "gi");
    const SymbolId gfId = globalIdNamed(fixture, "gf");
    const SymbolId gcId = globalIdNamed(fixture, "gc");
    check(program.globals.size() == 3,
          "global initializer metadata count mismatch");
    check(program.globals[0].symbol == giId &&
              std::holds_alternative<TacConstant>(
                  program.globals[0].initializer) &&
              std::holds_alternative<IntConstant>(
                  std::get<TacConstant>(
                      program.globals[0].initializer)) &&
              std::get<IntConstant>(
                  std::get<TacConstant>(
                      program.globals[0].initializer)).value == 0,
          "global int zero initializer mismatch");
    check(program.globals[1].symbol == gfId &&
              std::holds_alternative<TacConstant>(
                  program.globals[1].initializer) &&
              std::holds_alternative<FloatConstant>(
                  std::get<TacConstant>(
                      program.globals[1].initializer)) &&
              std::get<FloatConstant>(
                  std::get<TacConstant>(
                      program.globals[1].initializer)).binary64Bits ==
                  bitsOf(1.5),
          "global explicit float initializer mismatch");
    check(program.globals[2].symbol == gcId &&
              std::holds_alternative<TacConstant>(
                  program.globals[2].initializer) &&
              std::holds_alternative<CharConstant>(
                  std::get<TacConstant>(
                      program.globals[2].initializer)) &&
              std::get<CharConstant>(
                  std::get<TacConstant>(
                      program.globals[2].initializer)).value == 65,
          "global explicit char initializer mismatch");

    const TacFunction &function =
        functionNamed(program, "f");
    check(function.blocks.size() == 1 &&
              function.tempCount == 1,
          "function unexpectedly has global initialization prologue");
    const TacBlock &entry = function.blocks[0];
    check(entry.instructions.size() == 3,
          "function body should contain only assignment and RETURN");
    const AssignInstruction &store =
        requireAssign(entry.instructions[0],
                      "global assignment statement");
    requireSymbolTarget(
        store.target, TacType::INT, giId,
        "global assignment target");
    requireIntConstant(
        store.source, 1, "global assignment value");
    const AssignInstruction &resultSnapshot =
        requireAssign(entry.instructions[1],
                      "assignment result snapshot");
    check(std::holds_alternative<TempRef>(
              resultSnapshot.target.storage),
          "global assignment result must be a Temp");
    check(!requireReturn(entry.instructions[2],
                         "global assignment function return")
               .value,
          "void function return must be value-less");
    validateFunctionCfg(function);
}

void testLocalZeroSelfAndExplicitInitialization()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int p) {\n"
            "  int x = x;\n"
            "  int y;\n"
            "  float z;\n"
            "  char c;\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "local initialization fixture failed");

        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId xId = ownedIdNamed(
            fixture, "f", SymbolKind::LOCAL_VARIABLE, "x");
        const SymbolId yId = ownedIdNamed(
            fixture, "f", SymbolKind::LOCAL_VARIABLE, "y");
        const SymbolId zId = ownedIdNamed(
            fixture, "f", SymbolKind::LOCAL_VARIABLE, "z");
        const SymbolId cId = ownedIdNamed(
            fixture, "f", SymbolKind::LOCAL_VARIABLE, "c");
        check(function.locals.size() == 4,
              "local metadata count mismatch");

        const TacBlock &entry = function.blocks[0];
        check(entry.instructions.size() == 6,
              "local initialization instruction count mismatch");
        const AssignInstruction &xZero =
            requireAssign(entry.instructions[0],
                          "x zero initialization");
        requireSymbolTarget(
            xZero.target, TacType::INT, xId,
            "x zero target");
        requireIntConstant(
            xZero.source, 0, "x zero value");

        const AssignInstruction &xSelf =
            requireAssign(entry.instructions[1],
                          "x self initialization");
        requireSymbolTarget(
            xSelf.target, TacType::INT, xId,
            "x self target");
        requireSymbolOperand(
            xSelf.source, TacType::INT, xId,
            "x self source");

        const AssignInstruction &yZero =
            requireAssign(entry.instructions[2],
                          "y zero initialization");
        requireSymbolTarget(
            yZero.target, TacType::INT, yId,
            "y zero target");
        requireIntConstant(
            yZero.source, 0, "y zero value");

        const AssignInstruction &zZero =
            requireAssign(entry.instructions[3],
                          "z zero initialization");
        requireSymbolTarget(
            zZero.target, TacType::FLOAT, zId,
            "z zero target");
        check(zZero.source.type == TacType::FLOAT &&
                  std::holds_alternative<TacConstant>(
                      zZero.source.storage) &&
                  std::holds_alternative<FloatConstant>(
                      std::get<TacConstant>(
                          zZero.source.storage)) &&
                  std::get<FloatConstant>(
                      std::get<TacConstant>(
                          zZero.source.storage))
                          .binary64Bits == 0,
              "float local zero initialization mismatch");

        const AssignInstruction &cZero =
            requireAssign(entry.instructions[4],
                          "c zero initialization");
        requireSymbolTarget(
            cZero.target, TacType::CHAR, cId,
            "c zero target");
        check(cZero.source.type == TacType::CHAR &&
                  std::get<CharConstant>(
                      std::get<TacConstant>(
                          cZero.source.storage)).value == 0,
              "char local zero initialization mismatch");
        check(!requireReturn(entry.instructions[5],
                             "local function return")
                   .value,
              "void function return mismatch");
        check(function.tempCount == 0,
              "local self initialization unexpectedly allocated a Temp");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int i) {\n"
            "  int a = i;\n"
            "  float b = a;\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "explicit local initialization failed");

        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId iId = ownedIdNamed(
            fixture, "f", SymbolKind::PARAMETER, "i");
        const SymbolId aId = ownedIdNamed(
            fixture, "f", SymbolKind::LOCAL_VARIABLE, "a");
        const SymbolId bId = ownedIdNamed(
            fixture, "f", SymbolKind::LOCAL_VARIABLE, "b");
        const TacBlock &entry = function.blocks[0];
        check(entry.instructions.size() == 6,
              "explicit local initialization count mismatch");
        requireSymbolTarget(
            requireAssign(entry.instructions[0],
                          "a zero").target,
            TacType::INT, aId, "a zero target");
        requireSymbolOperand(
            requireAssign(entry.instructions[1],
                          "a explicit initializer").source,
            TacType::INT, iId, "a initializer");
        requireSymbolTarget(
            requireAssign(entry.instructions[2],
                          "b zero").target,
            TacType::FLOAT, bId, "b zero target");
        const CastInstruction &cast = requireCast(
            entry.instructions[3], "b initializer conversion");
        check(cast.kind == CastKind::INT_TO_FLOAT &&
                  cast.resultType == TacType::FLOAT &&
                  cast.result == 0,
              "local initializer conversion mismatch");
        requireSymbolOperand(
            cast.operand, TacType::INT, aId,
            "local initializer cast source");
        const AssignInstruction &bStore =
            requireAssign(entry.instructions[4],
                          "b explicit initializer");
        requireSymbolTarget(
            bStore.target, TacType::FLOAT, bId,
            "b initializer target");
        requireTempOperand(
            bStore.source, TacType::FLOAT, 0,
            "b initializer source");
        check(!requireReturn(entry.instructions[5],
                             "explicit init return")
                   .value,
              "void return mismatch");
        validateFunctionCfg(function);
    }
}

void testExpressionStatementsRetainAssignmentsAndCalls()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int x) { x = 25; }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "assignment expression statement failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId xId = ownedIdNamed(
            fixture, "f", SymbolKind::PARAMETER, "x");
        const TacBlock &entry = function.blocks[0];
        check(entry.instructions.size() == 3 &&
                  function.tempCount == 1,
              "assignment expression statement structure mismatch");
        const AssignInstruction &store =
            requireAssign(entry.instructions[0],
                          "assignment statement store");
        requireSymbolTarget(
            store.target, TacType::INT, xId,
            "assignment statement target");
        requireIntConstant(
            store.source, 25, "assignment statement value");
        const AssignInstruction &snapshot =
            requireAssign(entry.instructions[1],
                          "assignment statement result");
        check(snapshot.target.type == TacType::INT &&
                  std::holds_alternative<TempRef>(
                      snapshot.target.storage) &&
                  std::get<TempRef>(
                      snapshot.target.storage).id == 0,
              "discarded assignment did not retain result Temp");
        requireIntConstant(
            snapshot.source, 25,
            "assignment result snapshot value");
        check(!requireReturn(entry.instructions[2],
                             "assignment statement return")
                   .value,
              "void return mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void sink(int v) {}\n"
            "void caller(int x) { sink(x); }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "void call expression statement failed");
        const TacFunction &caller =
            functionNamed(*result.program(), "caller");
        const SymbolId xId = ownedIdNamed(
            fixture, "caller", SymbolKind::PARAMETER, "x");
        const SymbolId sinkId = functionIdNamed(fixture, "sink");
        const TacBlock &entry = caller.blocks[0];
        check(entry.instructions.size() == 3 &&
                  caller.tempCount == 1,
              "call expression statement structure mismatch");

        const AssignInstruction &snapshot =
            requireAssign(entry.instructions[0],
                          "call argument snapshot");
        check(snapshot.target.type == TacType::INT &&
                  std::holds_alternative<TempRef>(
                      snapshot.target.storage) &&
                  std::get<TempRef>(
                      snapshot.target.storage).id == 0,
              "call snapshot Temp mismatch");
        requireSymbolOperand(
            snapshot.source, TacType::INT, xId,
            "call snapshot source");

        const CallInstruction &call =
            requireCall(entry.instructions[1],
                        "discarded call statement");
        check(!call.result &&
                  call.resultType == TacType::VOID &&
                  call.targetFunction == sinkId &&
                  call.arguments.size() == 1 &&
                  call.arguments[0].id == 0,
              "discarded void CALL fields mismatch");
        check(!requireReturn(entry.instructions[2],
                             "caller return")
                   .value,
              "caller implicit return mismatch");
        validateFunctionCfg(caller);
    }
}

void testThenOnlyIfAndIfElse()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int x) { if (x) x = 1; }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "then-only if generation failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId xId = ownedIdNamed(
            fixture, "f", SymbolKind::PARAMETER, "x");
        check(function.blocks.size() == 3 &&
                  function.tempCount == 1,
              "then-only if block or temp count mismatch");

        const TacBlock &entry =
            blockAt(function, 0, "then-only if entry");
        check(entry.instructions.size() == 1,
              "entry should contain only BRANCH");
        const BranchInstruction &branch =
            requireBranch(entry.instructions[0],
                          "then-only if branch");
        requireSymbolOperand(
            branch.condition, TacType::INT, xId,
            "then-only if condition");
        check(branch.trueBlock == 1 &&
                  branch.falseBlock == 2,
              "then-only if targets mismatch");

        const TacBlock &thenBlock =
            blockAt(function, 1, "then block");
        check(thenBlock.instructions.size() == 3,
              "then block instruction count mismatch");
        const AssignInstruction &store =
            requireAssign(thenBlock.instructions[0],
                          "then assignment store");
        requireSymbolTarget(
            store.target, TacType::INT, xId,
            "then assignment target");
        requireIntConstant(
            store.source, 1, "then assignment value");
        const AssignInstruction &snapshot =
            requireAssign(thenBlock.instructions[1],
                          "then assignment result snapshot");
        check(std::holds_alternative<TempRef>(
                  snapshot.target.storage),
              "then assignment result must be temp");
        check(requireJump(thenBlock.instructions[2],
                          "then block jump")
                  .target == 2,
              "then block does not jump to join");

        const TacBlock &join =
            blockAt(function, 2, "if join");
        check(join.instructions.size() == 1 &&
                  !requireReturn(join.instructions[0],
                                 "if join implicit return")
                       .value,
              "then-only if join did not receive implicit RETURN");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "int pick(int x) {\n"
            "  if (x) return 1; else return 2;\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "if-else generation failed");
        const TacFunction &function =
            functionNamed(*result.program(), "pick");
        check(function.blocks.size() == 3 &&
                  function.tempCount == 0,
              "if-else block count mismatch");
        const BranchInstruction &branch =
            requireBranch(function.blocks[0].instructions.back(),
                          "if-else branch");
        check(branch.trueBlock == 1 &&
                  branch.falseBlock == 2,
              "if-else branch targets mismatch");
        const ReturnInstruction &thenReturn =
            requireReturn(function.blocks[1].instructions.back(),
                          "then return");
        check(thenReturn.value.has_value(),
              "then return missing value");
        requireIntConstant(
            *thenReturn.value, 1, "then return value");
        const ReturnInstruction &elseReturn =
            requireReturn(function.blocks[2].instructions.back(),
                          "else return");
        check(elseReturn.value.has_value(),
              "else return missing value");
        requireIntConstant(
            *elseReturn.value, 2, "else return value");
        validateFunctionCfg(function);
    }
}

void testIfBranchReturnFlows()
{
    {
        Fixture fixture = analyzeSource(
            "int f(int x) { if (x) return 1; return 2; }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "then-return flow failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 3,
              "then-return flow block count mismatch");
        const BranchInstruction &branch =
            requireBranch(function.blocks[0].instructions.back(),
                          "then-return branch");
        check(branch.trueBlock == 1 &&
                  branch.falseBlock == 2,
              "then-return branch targets mismatch");
        requireReturn(function.blocks[1].instructions.back(),
                      "then return");
        const ReturnInstruction &joinReturn =
            requireReturn(function.blocks[2].instructions.back(),
                          "continuation return");
        requireIntConstant(
            *joinReturn.value, 2,
            "continuation return value");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "int f(int x) {\n"
            "  if (x) { x = 3; } else return 1;\n"
            "  return x;\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "else-return flow failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId xId = ownedIdNamed(
            fixture, "f", SymbolKind::PARAMETER, "x");
        check(function.blocks.size() == 4 &&
                  function.tempCount == 1,
              "else-return flow structure mismatch");
        const BranchInstruction &outer =
            requireBranch(function.blocks[0].instructions.back(),
                          "else-return branch");
        check(outer.trueBlock == 1 &&
                  outer.falseBlock == 2,
              "else-return targets mismatch");
        const TacBlock &thenBlock = function.blocks[1];
        check(thenBlock.instructions.size() == 3,
              "else-return then block count mismatch");
        check(requireJump(thenBlock.instructions[2],
                          "else-return then jump")
                  .target == 3,
              "then block did not jump to join");
        const ReturnInstruction &elseReturn =
            requireReturn(function.blocks[2].instructions.back(),
                          "else return");
        requireIntConstant(
            *elseReturn.value, 1, "else return value");
        const ReturnInstruction &joinReturn =
            requireReturn(function.blocks[3].instructions.back(),
                          "join return");
        requireSymbolOperand(
            *joinReturn.value, TacType::INT, xId,
            "join return variable");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "int f(int x) {\n"
            "  if (x) return 1; else return 2;\n"
            "  return 3;\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "both-branch return flow failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 3,
              "both-branch return generated an unnecessary join");
        for (const TacBlock &block : function.blocks)
        {
            for (const TacInstruction &instruction :
                 block.instructions)
            {
                if (const auto *returned =
                        std::get_if<ReturnInstruction>(
                            &instruction))
                {
                    check(!returned->value ||
                              std::get<IntConstant>(
                                  std::get<TacConstant>(
                                      returned->value->storage))
                                      .value != 3,
                          "unreachable return produced TAC");
                }
            }
        }
        check(std::holds_alternative<ReturnInstruction>(
                  function.blocks[1].instructions.back()) &&
                  std::holds_alternative<ReturnInstruction>(
                      function.blocks[2].instructions.back()),
              "both-branch returns must both terminate");
        validateFunctionCfg(function);
    }
}

void testNestedIfAndBranchLocalDeclarations()
{
    Fixture fixture = analyzeSource(
        "int nested(int a, int b) {\n"
        "  if (a) {\n"
        "    if (b) { int x = 1; return x; }\n"
        "    int y = 2; return y;\n"
        "  } else {\n"
        "    int z = 3; return z;\n"
        "  }\n"
        "}\n");
    TacGenerationResult result = generate(fixture);
    check(result.succeeded() && result.program() != nullptr,
          "nested if generation failed");

    const TacFunction &function =
        functionNamed(*result.program(), "nested");
    const SymbolId xId = ownedIdNamed(
        fixture, "nested", SymbolKind::LOCAL_VARIABLE, "x");
    const SymbolId yId = ownedIdNamed(
        fixture, "nested", SymbolKind::LOCAL_VARIABLE, "y");
    const SymbolId zId = ownedIdNamed(
        fixture, "nested", SymbolKind::LOCAL_VARIABLE, "z");
    check(function.locals.size() == 3 &&
              function.blocks.size() == 5 &&
              function.tempCount == 0,
          "nested if metadata or CFG count mismatch");

    const BranchInstruction &outer =
        requireBranch(function.blocks[0].instructions.back(),
                      "outer branch");
    check(outer.trueBlock == 1 &&
              outer.falseBlock == 2,
          "outer if targets mismatch");
    const BranchInstruction &inner =
        requireBranch(function.blocks[1].instructions.back(),
                      "inner branch");
    check(inner.trueBlock == 3 &&
              inner.falseBlock == 4,
          "inner if targets mismatch");

    const TacBlock &innerThen = function.blocks[3];
    check(innerThen.instructions.size() == 3,
          "inner then block count mismatch");
    requireSymbolTarget(
        requireAssign(innerThen.instructions[0],
                      "x zero").target,
        TacType::INT, xId, "x zero target");
    requireIntConstant(
        requireAssign(innerThen.instructions[1],
                      "x explicit init").source,
        1, "x initializer");
    const ReturnInstruction &xReturn =
        requireReturn(innerThen.instructions[2],
                      "x return");
    requireSymbolOperand(
        *xReturn.value, TacType::INT, xId,
        "x return operand");

    const TacBlock &innerJoin = function.blocks[4];
    check(innerJoin.instructions.size() == 3,
          "inner join/local continuation count mismatch");
    requireSymbolTarget(
        requireAssign(innerJoin.instructions[0],
                      "y zero").target,
        TacType::INT, yId, "y zero target");
    requireIntConstant(
        requireAssign(innerJoin.instructions[1],
                      "y explicit init").source,
        2, "y initializer");
    const ReturnInstruction &yReturn =
        requireReturn(innerJoin.instructions[2],
                      "y return");
    requireSymbolOperand(
        *yReturn.value, TacType::INT, yId,
        "y return operand");

    const TacBlock &elseBlock = function.blocks[2];
    check(elseBlock.instructions.size() == 3,
          "outer else local block count mismatch");
    requireSymbolTarget(
        requireAssign(elseBlock.instructions[0],
                      "z zero").target,
        TacType::INT, zId, "z zero target");
    requireIntConstant(
        requireAssign(elseBlock.instructions[1],
                      "z explicit init").source,
        3, "z initializer");
    const ReturnInstruction &zReturn =
        requireReturn(elseBlock.instructions[2],
                      "z return");
    requireSymbolOperand(
        *zReturn.value, TacType::INT, zId,
        "z return operand");
    validateFunctionCfg(function);
}

void testIfConditionShortCircuitCfg()
{
    Fixture fixture = analyzeSource(
        "void f(int a, int b, int c) {\n"
        "  if (a && (b || c)) { c = 7; }\n"
        "}\n");
    TacGenerationResult result = generate(fixture);
    check(result.succeeded() && result.program() != nullptr,
          "short-circuit if condition generation failed");

    const TacFunction &function =
        functionNamed(*result.program(), "f");
    const SymbolId cId = ownedIdNamed(
        fixture, "f", SymbolKind::PARAMETER, "c");
    check(function.blocks.size() == 9 &&
              function.tempCount == 3,
          "short-circuit if CFG/temp count mismatch");
    const auto isAssignToTemp =
        [&](const TacInstruction &instruction,
            TempId expected)
        {
            const AssignInstruction &assign =
                requireAssign(instruction,
                              "logical result default/update");
            return assign.target.type == TacType::INT &&
                   std::holds_alternative<TempRef>(
                       assign.target.storage) &&
                   std::get<TempRef>(
                       assign.target.storage).id == expected &&
                   assign.source.type == TacType::INT &&
                   std::holds_alternative<TacConstant>(
                       assign.source.storage);
        };

    const TacBlock &entry = function.blocks[0];
    check(entry.instructions.size() == 2 &&
              isAssignToTemp(entry.instructions[0], 0),
          "outer AND default initialization missing in entry");
    const BranchInstruction &leftAnd =
        requireBranch(entry.instructions[1],
                      "outer AND branch");
    check(leftAnd.trueBlock == 1 &&
              leftAnd.falseBlock == 2,
          "outer AND target blocks mismatch");

    const BranchInstruction &leftOr =
        requireBranch(function.blocks[1].instructions[1],
                      "inner OR branch");
    check(function.blocks[1].instructions.size() == 2 &&
              isAssignToTemp(
                  function.blocks[1].instructions[0], 1) &&
              leftOr.trueBlock == 4 &&
              leftOr.falseBlock == 3,
          "inner OR preheader or targets mismatch");

    const TacBlock &orRhs = function.blocks[3];
    const BranchInstruction &orRight =
        requireBranch(orRhs.instructions[0],
                      "inner OR right branch");
    check(orRhs.instructions.size() == 1 &&
              orRight.trueBlock == 4 &&
              orRight.falseBlock == 5,
          "inner OR RHS branch mismatch");

    const TacBlock &orFalse = function.blocks[5];
    check(orFalse.instructions.size() == 2 &&
              isAssignToTemp(orFalse.instructions[0], 1) &&
              requireJump(orFalse.instructions[1],
                          "OR false path jump")
                      .target == 4,
          "inner OR false-result block mismatch");

    const TacBlock &innerJoin = function.blocks[4];
    const BranchInstruction &rightAnd =
        requireBranch(innerJoin.instructions.back(),
                      "outer AND right branch");
    check(rightAnd.trueBlock == 6 &&
              rightAnd.falseBlock == 2,
          "outer AND RHS branch targets mismatch");

    const TacBlock &andTrue = function.blocks[6];
    check(andTrue.instructions.size() == 2 &&
              isAssignToTemp(andTrue.instructions[0], 0) &&
              requireJump(andTrue.instructions[1],
                          "AND true jump")
                      .target == 2,
          "outer AND true-result block mismatch");

    const TacBlock &conditionEnd = function.blocks[2];
    const BranchInstruction &ifBranch =
        requireBranch(conditionEnd.instructions.back(),
                      "if condition result branch");
    check(ifBranch.trueBlock == 7 &&
              ifBranch.falseBlock == 8,
          "if branch targets mismatch");

    const TacBlock &thenBlock = function.blocks[7];
    check(thenBlock.instructions.size() == 3,
          "if then assignment block count mismatch");
    requireSymbolTarget(
        requireAssign(thenBlock.instructions[0],
                      "then c store").target,
        TacType::INT, cId, "then c target");
    requireIntConstant(
        requireAssign(thenBlock.instructions[0],
                      "then c store").source,
        7, "then c value");
    check(requireJump(thenBlock.instructions[2],
                      "then to join")
                  .target == 8,
          "then block join target mismatch");
    check(!requireReturn(
               function.blocks[8].instructions.back(),
               "short-circuit join implicit return")
               .value,
          "short-circuit join return mismatch");
    validateFunctionCfg(function);
}

void testVoidReturnsAndUnreachableStatements()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int x) {\n"
            "  if (x) return;\n"
            "  x = 1;\n"
            "  return;\n"
            "  x = 2;\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "explicit void return generation failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 3 &&
                  function.tempCount == 1,
              "explicit void return CFG mismatch");
        const SymbolId xId = ownedIdNamed(
            fixture, "f", SymbolKind::PARAMETER, "x");
        check(!requireReturn(
                   function.blocks[1].instructions.back(),
                   "explicit then void return")
                   .value,
              "then void return carries value");
        const TacBlock &join = function.blocks[2];
        check(join.instructions.size() == 3,
              "unreachable assignment after return generated TAC");
        const AssignInstruction &store =
            requireAssign(join.instructions[0],
                          "reachable assignment before return");
        requireSymbolTarget(
            store.target, TacType::INT, xId,
            "reachable assignment target");
        requireIntConstant(
            store.source,
            1, "reachable assignment before return");
        const AssignInstruction &snapshot =
            requireAssign(join.instructions[1],
                          "reachable assignment result snapshot");
        check(std::holds_alternative<TempRef>(
                  snapshot.target.storage),
              "reachable assignment result missing Temp");
        check(!requireReturn(join.instructions.back(),
                             "explicit join return")
                   .value,
              "explicit join return carries value");
        std::size_t returnCount = 0;
        for (const TacBlock &block : function.blocks)
        {
            for (const TacInstruction &instruction :
                 block.instructions)
            {
                if (std::holds_alternative<ReturnInstruction>(
                        instruction))
                    ++returnCount;
            }
        }
        check(returnCount == 2,
              "unreachable statement or implicit return changed return count");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { if (x) return; }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "implicit void return after branch failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 3,
              "implicit void return branch blocks mismatch");
        check(!requireReturn(
                   function.blocks[1].instructions.back(),
                   "explicit return in if")
                   .value &&
                  !requireReturn(
                       function.blocks[2].instructions.back(),
                       "implicit return in join")
                       .value,
              "void branch/join returns mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { if (x) return; else return; }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "all-path void return failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 3,
              "all-path void return must not create an implicit join");
        std::size_t returnCount = 0;
        for (const TacBlock &block : function.blocks)
        {
            for (const TacInstruction &instruction :
                 block.instructions)
            {
                if (std::holds_alternative<ReturnInstruction>(
                        instruction))
                    ++returnCount;
            }
        }
        check(returnCount == 2,
              "all-path void function received an extra implicit RETURN");
        validateFunctionCfg(function);
    }
}

void testLaterFunctionFailureIsAtomic()
{
    Fixture fixture = analyzeSource(
        "int first() { return 1; }\n"
        "int second(int x) { return x; }\n");
    const auto *secondDefinition =
        dynamic_cast<const FunctionDefinition *>(
            fixture.parsed.translationUnit->declarations.at(1).get());
    check(secondDefinition != nullptr && secondDefinition->body &&
              !secondDefinition->body->statements.empty(),
          "multi-function failure fixture is malformed");
    auto *returned = dynamic_cast<ReturnStatement *>(
        secondDefinition->body->statements.front().get());
    check(returned != nullptr && returned->value,
          "multi-function failure fixture is not a return");
    returned->value = std::make_unique<IntegerLiteralExpression>(
        IntegerLiteralValue{7}, span(9000, 100, 1));

    TacGenerationResult result = generate(fixture);
    check(!result.succeeded() && !static_cast<bool>(result) &&
              result.program() == nullptr &&
              result.takeProgram() == nullptr,
          "later function failure published a partial TacProgram");
    const Diagnostic *diagnostic = findDiagnostic(
        result.diagnostics(),
        "E_TAC_MISSING_EXPRESSION_INFO");
    check(diagnostic != nullptr &&
              diagnostic->severity == DiagnosticSeverity::Error &&
              diagnostic->span.start.byteOffset == 9000 &&
              diagnostic->span.end.byteOffset == 9001,
          "later function failure diagnostic mismatch");
}

} // namespace

int main()
{
    struct TestCase
    {
        const char *name;
        void (*function)();
    };

    const TestCase tests[]{
        {"empty function implicit void return",
         testEmptyFunctionImplicitVoidReturn},
        {"parameters and return conversion",
         testParametersAndReturnConversion},
        {"independent function IDs and multiple functions",
         testIndependentFunctionIdsAndMultipleFunctions},
        {"global initializers and no function prologue",
         testGlobalInitializersAndNoFunctionPrologue},
        {"local zero, self and explicit initialization",
         testLocalZeroSelfAndExplicitInitialization},
        {"expression statements retain assignments and calls",
         testExpressionStatementsRetainAssignmentsAndCalls},
        {"then-only if and if-else", testThenOnlyIfAndIfElse},
        {"if branch return flows", testIfBranchReturnFlows},
        {"nested if and branch local declarations",
         testNestedIfAndBranchLocalDeclarations},
        {"if condition short-circuit CFG",
         testIfConditionShortCircuitCfg},
        {"void returns and unreachable statements",
         testVoidReturnsAndUnreachableStatements},
        {"later function failure is atomic",
         testLaterFunctionFailureIsAtomic}
    };

    int passed = 0;
    int failed = 0;
    for (const TestCase &test : tests)
    {
        try
        {
            test.function();
            ++passed;
            std::cout << "PASS cfront TAC body: " << test.name
                      << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront TAC body: " << test.name
                      << ": " << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, " << passed
              << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
