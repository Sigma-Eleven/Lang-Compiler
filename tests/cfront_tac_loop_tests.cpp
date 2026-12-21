#include "cfront/tac_generator.hpp"

#include "tac_generator_internal.hpp"

#include "cfront/ast.hpp"
#include "cfront/parser.hpp"
#include "cfront/semantic_analyzer.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <memory>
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

bool sameSpan(const SourceSpan &left, const SourceSpan &right)
{
    return left.start.byteOffset == right.start.byteOffset &&
           left.start.line == right.start.line &&
           left.start.column == right.start.column &&
           left.end.byteOffset == right.end.byteOffset &&
           left.end.line == right.end.line &&
           left.end.column == right.end.column;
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
    throw Failure("missing owned symbol '" + name +
                  "' in function '" + functionName + "'");
}

FunctionDefinition &functionAt(
    TranslationUnit &unit, std::size_t index)
{
    auto *definition = dynamic_cast<FunctionDefinition *>(
        unit.declarations.at(index).get());
    check(definition != nullptr,
          "fixture declaration is not a function");
    return *definition;
}

void collectBreakNodes(
    const Statement &statement,
    std::vector<const BreakStatement *> &breaks,
    std::vector<const ContinueStatement *> &continues)
{
    if (const auto *block =
            dynamic_cast<const BlockStatement *>(&statement))
    {
        for (const StatementPtr &child : block->statements)
            collectBreakNodes(*child, breaks, continues);
        return;
    }
    if (const auto *broken =
            dynamic_cast<const BreakStatement *>(&statement))
    {
        breaks.push_back(broken);
        return;
    }
    if (const auto *continued =
            dynamic_cast<const ContinueStatement *>(&statement))
    {
        continues.push_back(continued);
        return;
    }
    if (const auto *selection =
            dynamic_cast<const IfStatement *>(&statement))
    {
        collectBreakNodes(*selection->thenBranch, breaks, continues);
        if (selection->elseBranch)
            collectBreakNodes(
                *selection->elseBranch, breaks, continues);
        return;
    }
    if (const auto *loop =
            dynamic_cast<const WhileStatement *>(&statement))
    {
        collectBreakNodes(*loop->body, breaks, continues);
        return;
    }
    if (const auto *loop =
            dynamic_cast<const DoWhileStatement *>(&statement))
    {
        collectBreakNodes(*loop->body, breaks, continues);
        return;
    }
    if (const auto *loop =
            dynamic_cast<const ForStatement *>(&statement))
    {
        collectBreakNodes(*loop->body, breaks, continues);
    }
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

const AssignInstruction &requireAssign(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *value =
        std::get_if<AssignInstruction>(&instruction);
    check(value != nullptr, label + ": expected ASSIGN");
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

bool isIntConstant(
    const TacOperand &operand, std::int64_t expected)
{
    return operand.type == TacType::INT &&
           std::holds_alternative<TacConstant>(operand.storage) &&
           std::holds_alternative<IntConstant>(
               std::get<TacConstant>(operand.storage)) &&
           std::get<IntConstant>(
               std::get<TacConstant>(operand.storage)).value ==
               expected;
}

const JumpInstruction &jumpWithSpan(
    const TacFunction &function, const SourceSpan &expected,
    const std::string &label)
{
    const JumpInstruction *found = nullptr;
    for (const TacBlock &block : function.blocks)
    {
        for (const TacInstruction &instruction :
             block.instructions)
        {
            const auto *jump =
                std::get_if<JumpInstruction>(&instruction);
            if (jump == nullptr ||
                !sameSpan(jump->span, expected))
                continue;
            check(found == nullptr,
                  label + ": multiple matching JUMP instructions");
            found = jump;
        }
    }
    check(found != nullptr,
          label + ": JUMP with expected span not found");
    return *found;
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
                          label + ": target TempId out of range");
                }
            }
            else if constexpr (std::is_same_v<T, UnaryInstruction>)
            {
                check(static_cast<TempCount>(item.result) <
                          tempCount,
                      label + ": unary result out of range");
                validateTempOperand(
                    item.operand, tempCount, label);
            }
            else if constexpr (
                std::is_same_v<T, BinaryInstruction>)
            {
                check(static_cast<TempCount>(item.result) <
                          tempCount,
                      label + ": binary result out of range");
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
                      label + ": compare result out of range");
                validateTempOperand(
                    item.left, tempCount, label);
                validateTempOperand(
                    item.right, tempCount, label);
            }
            else if constexpr (std::is_same_v<T, CastInstruction>)
            {
                check(static_cast<TempCount>(item.result) <
                          tempCount,
                      label + ": cast result out of range");
                validateTempOperand(
                    item.operand, tempCount, label);
            }
            else if constexpr (std::is_same_v<T, CallInstruction>)
            {
                if (item.result)
                {
                    check(static_cast<TempCount>(*item.result) <
                              tempCount,
                          label + ": call result out of range");
                }
                for (const TempRef argument : item.arguments)
                {
                    check(static_cast<TempCount>(argument.id) <
                              tempCount,
                          label + ": call argument out of range");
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

void validateFunctionCfg(const TacFunction &function)
{
    check(!function.blocks.empty() &&
              function.entryBlock < function.blocks.size(),
          "function has no valid entry block");
    const std::size_t blockCount = function.blocks.size();
    std::vector<std::vector<BlockId>> successors(blockCount);
    std::vector<std::vector<BlockId>> predecessors(blockCount);
    std::vector<std::size_t> predecessorCounts(blockCount, 0);

    for (std::size_t i = 0; i < blockCount; ++i)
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
              "block does not have exactly one terminator");

        const TacInstruction &terminator =
            block.instructions.back();
        if (const auto *jump =
                std::get_if<JumpInstruction>(&terminator))
        {
            check(jump->target < blockCount,
                  "JUMP target does not exist");
            successors[i].push_back(jump->target);
            predecessors[jump->target].push_back(block.id);
            ++predecessorCounts[jump->target];
        }
        else if (const auto *branch =
                     std::get_if<BranchInstruction>(&terminator))
        {
            check(branch->trueBlock < blockCount &&
                      branch->falseBlock < blockCount,
                  "BRANCH target does not exist");
            successors[i].push_back(branch->trueBlock);
            successors[i].push_back(branch->falseBlock);
            predecessors[branch->trueBlock].push_back(block.id);
            predecessors[branch->falseBlock].push_back(block.id);
            ++predecessorCounts[branch->trueBlock];
            ++predecessorCounts[branch->falseBlock];
        }
        else
        {
            check(std::holds_alternative<ReturnInstruction>(
                      terminator),
                  "unknown terminator kind");
        }
    }

    check(predecessorCounts[function.entryBlock] == 0,
          "entry block has a predecessor");

    std::vector<bool> reachable(blockCount, false);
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

    check(function.tempCount <=
              static_cast<TempCount>(
                  std::numeric_limits<TempId>::max()) +
                  1U,
          "tempCount exceeds TempId range");
    const std::size_t tempSlots =
        static_cast<std::size_t>(function.tempCount);
    const std::vector<bool> allTemps(tempSlots, true);
    const std::vector<bool> noTemps(tempSlots, false);
    std::vector<std::vector<bool>> in(blockCount, allTemps);
    std::vector<std::vector<bool>> out(blockCount, allTemps);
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

void testWhileCoreCfgs()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int x) { while (x) { x = 1; } }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "ordinary while failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId xId = ownedIdNamed(
            fixture, "f", SymbolKind::PARAMETER, "x");
        check(function.blocks.size() == 4 &&
                  function.tempCount == 1,
              "ordinary while block/temp count mismatch");
        check(requireJump(
                  function.blocks[0].instructions.back(),
                  "while preheader").target == 1,
              "while preheader target mismatch");
        const BranchInstruction &condition =
            requireBranch(function.blocks[1].instructions.back(),
                          "while condition");
        requireSymbolOperand(
            condition.condition, TacType::INT, xId,
            "while condition operand");
        check(condition.trueBlock == 2 &&
                  condition.falseBlock == 3,
              "while condition targets mismatch");
        const TacBlock &body = function.blocks[2];
        check(body.instructions.size() == 3,
              "while assignment body count mismatch");
        requireSymbolTarget(
            requireAssign(body.instructions[0],
                          "while body store").target,
            TacType::INT, xId, "while body target");
        check(requireJump(body.instructions[2],
                          "while back edge").target == 1,
              "while body did not jump to condition block");
        check(!requireReturn(
                   function.blocks[3].instructions.back(),
                   "while implicit return")
                   .value,
              "while end did not receive implicit RETURN");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { while (x) {} }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "empty while failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 4 &&
                  function.blocks[2].instructions.size() == 1 &&
                  requireJump(function.blocks[2].instructions[0],
                              "empty while body")
                          .target == 1,
              "empty while body back edge mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "int f(int x) { while (x) { return 1; } return 0; }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "while containing return failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 4,
              "while return CFG block count mismatch");
        const ReturnInstruction &bodyReturn =
            requireReturn(function.blocks[2].instructions.back(),
                          "while body return");
        check(isIntConstant(*bodyReturn.value, 1),
              "while body return value mismatch");
        const ReturnInstruction &endReturn =
            requireReturn(function.blocks[3].instructions.back(),
                          "while continuation return");
        check(isIntConstant(*endReturn.value, 0),
              "while continuation return value mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { while (x) { break; } }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "while break failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 4 &&
                  function.blocks[2].instructions.size() == 1 &&
                  requireJump(function.blocks[2].instructions[0],
                              "while break")
                          .target == 3,
              "while break did not target loop end");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { while (x) { continue; } }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "while continue failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 4 &&
                  function.blocks[2].instructions.size() == 1 &&
                  requireJump(function.blocks[2].instructions[0],
                              "while continue")
                          .target == 1,
              "while continue did not target condition block");
        validateFunctionCfg(function);
    }
}

void testWhileConditionExpressions()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int a, int b, int c) {\n"
            "  while (a && b) { c = 1; }\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "short-circuit while condition failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId aId = ownedIdNamed(
            fixture, "f", SymbolKind::PARAMETER, "a");
        const SymbolId bId = ownedIdNamed(
            fixture, "f", SymbolKind::PARAMETER, "b");
        check(function.blocks.size() == 7 &&
                  function.tempCount == 2,
              "short-circuit while structure mismatch");
        check(requireJump(
                  function.blocks[0].instructions.back(),
                  "short-circuit while preheader").target == 1,
              "while preheader must jump to condition entry");

        const TacBlock &conditionEntry = function.blocks[1];
        check(conditionEntry.instructions.size() == 2,
              "while condition entry instruction count mismatch");
        const BranchInstruction &left =
            requireBranch(conditionEntry.instructions[1],
                          "while condition left branch");
        requireSymbolOperand(
            left.condition, TacType::INT, aId,
            "while condition left operand");
        check(left.trueBlock == 4 &&
                  left.falseBlock == 5,
              "while AND left targets mismatch");

        const BranchInstruction &right =
            requireBranch(function.blocks[4].instructions[0],
                          "while condition right branch");
        requireSymbolOperand(
            right.condition, TacType::INT, bId,
            "while condition right operand");
        check(right.trueBlock == 6 &&
                  right.falseBlock == 5,
              "while AND right targets mismatch");
        check(requireJump(function.blocks[6].instructions.back(),
                          "while AND true result")
                      .target == 5,
              "while AND result block did not reach join");

        const BranchInstruction &finalBranch =
            requireBranch(function.blocks[5].instructions.back(),
                          "while condition result branch");
        check(finalBranch.trueBlock == 2 &&
                  finalBranch.falseBlock == 3,
              "short-circuit while condition end targets mismatch");
        check(requireJump(function.blocks[2].instructions.back(),
                          "short-circuit while back edge")
                      .target == 1,
              "while back edge must target full condition entry");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "int check(int v) { return v; }\n"
            "void f(int x) { while (check(x)) { x = 1; } }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "call condition while failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId checkId =
            functionIdNamed(fixture, "check");
        const TacBlock &condition = function.blocks[1];
        check(condition.instructions.size() == 3,
              "call condition block count mismatch");
        requireAssign(condition.instructions[0],
                      "while call argument snapshot");
        const CallInstruction &call =
            requireCall(condition.instructions[1],
                        "while condition call");
        check(call.targetFunction == checkId &&
                  call.result.has_value(),
              "while condition CALL target/result mismatch");
        const BranchInstruction &branch =
            requireBranch(condition.instructions[2],
                          "while call condition branch");
        check(std::holds_alternative<TempRef>(
                  branch.condition.storage) &&
                  std::get<TempRef>(
                      branch.condition.storage).id ==
                      *call.result &&
                  branch.trueBlock == 2 &&
                  branch.falseBlock == 3,
              "while call result was not branched correctly");
        validateFunctionCfg(function);
    }
}

void testDoWhileCoreCfgs()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int x) { do { x = 1; } while (x); }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "ordinary do-while failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId xId = ownedIdNamed(
            fixture, "f", SymbolKind::PARAMETER, "x");
        check(function.blocks.size() == 4 &&
                  function.tempCount == 1,
              "ordinary do-while structure mismatch");
        check(requireJump(function.blocks[0].instructions.back(),
                          "do-while preheader")
                      .target == 1,
              "do-while must enter body first");
        check(requireJump(function.blocks[1].instructions.back(),
                          "do-while body fallthrough")
                      .target == 2,
              "do-while body did not jump to condition");
        const BranchInstruction &branch =
            requireBranch(function.blocks[2].instructions.back(),
                          "do-while condition");
        requireSymbolOperand(
            branch.condition, TacType::INT, xId,
            "do-while condition operand");
        check(branch.trueBlock == 1 &&
                  branch.falseBlock == 3,
              "do-while condition targets mismatch");
        check(!requireReturn(
                   function.blocks[3].instructions.back(),
                   "do-while implicit return")
                   .value,
              "do-while end return mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { do {} while (x); }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "empty do-while failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 4 &&
                  function.blocks[1].instructions.size() == 1 &&
                  requireJump(function.blocks[1].instructions[0],
                              "empty do body")
                          .target == 2,
              "empty do-while body did not jump to condition");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "int f(int x) { do { return 1; } while (x); }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "do-while return failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 2,
              "unreachable do-while condition/end blocks were generated");
        check(requireJump(function.blocks[0].instructions.back(),
                          "do-while return preheader")
                      .target == 1 &&
                  isIntConstant(
                      *requireReturn(
                           function.blocks[1].instructions.back(),
                           "do-while return")
                           .value,
                      1),
              "do-while return CFG mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { do { break; } while (x); }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "do-while break failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 3 &&
                  requireJump(function.blocks[1].instructions.back(),
                              "do-while break")
                          .target == 2,
              "do-while break did not target loop end");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { do { continue; } while (x); }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "do-while continue failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 4 &&
                  requireJump(function.blocks[1].instructions.back(),
                              "do-while continue")
                          .target == 2,
              "do-while continue did not target condition block");
        const BranchInstruction &branch =
            requireBranch(function.blocks[2].instructions.back(),
                          "do-while continue condition");
        check(branch.trueBlock == 1 &&
                  branch.falseBlock == 3,
              "do-while continue condition targets mismatch");
        validateFunctionCfg(function);
    }
}

void testDoWhileConditionExpressions()
{
    Fixture fixture = analyzeSource(
        "void f(int a, int b) { do { b = 0; } while (a && b); }\n");
    TacGenerationResult result = generate(fixture);
    check(result.succeeded() && result.program() != nullptr,
          "short-circuit do-while condition failed");
    const TacFunction &function =
        functionNamed(*result.program(), "f");
    const SymbolId aId = ownedIdNamed(
        fixture, "f", SymbolKind::PARAMETER, "a");
    const SymbolId bId = ownedIdNamed(
        fixture, "f", SymbolKind::PARAMETER, "b");
    check(function.blocks.size() == 7 &&
              function.tempCount == 2,
          "short-circuit do-while structure mismatch");
    check(requireJump(function.blocks[0].instructions.back(),
                      "do-while short preheader")
                  .target == 1 &&
              requireJump(function.blocks[1].instructions.back(),
                          "do-while short body")
                      .target == 2,
          "do-while short-circuit entry flow mismatch");
    const BranchInstruction &left =
        requireBranch(function.blocks[2].instructions[1],
                      "do-while condition left");
    requireSymbolOperand(
        left.condition, TacType::INT, aId,
        "do-while left operand");
    check(left.trueBlock == 4 &&
              left.falseBlock == 5,
          "do-while AND left targets mismatch");
    const BranchInstruction &right =
        requireBranch(function.blocks[4].instructions[0],
                      "do-while condition right");
    requireSymbolOperand(
        right.condition, TacType::INT, bId,
        "do-while right operand");
    check(right.trueBlock == 6 &&
              right.falseBlock == 5,
          "do-while AND right targets mismatch");
    const BranchInstruction &finalBranch =
        requireBranch(function.blocks[5].instructions.back(),
                      "do-while condition result");
    check(finalBranch.trueBlock == 1 &&
              finalBranch.falseBlock == 3,
          "do-while condition final targets mismatch");
    validateFunctionCfg(function);
}

void testForCoreCfgs()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int n) {\n"
            "  for (int i = 0; i < n; i = i + 1) { n = n + 1; }\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "full for loop failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId iId = ownedIdNamed(
            fixture, "f", SymbolKind::LOCAL_VARIABLE, "i");
        check(function.blocks.size() == 5 &&
                  function.tempCount == 8,
              "full for loop structure mismatch");
        const TacBlock &entry = function.blocks[0];
        check(entry.instructions.size() == 3,
              "for declaration initializer must execute once in preheader");
        requireSymbolTarget(
            requireAssign(entry.instructions[0],
                          "for declaration zero").target,
            TacType::INT, iId, "for declaration zero target");
        check(isIntConstant(
                  requireAssign(entry.instructions[0],
                                "for declaration zero").source,
                  0),
              "for declaration zero value mismatch");
        requireSymbolTarget(
            requireAssign(entry.instructions[1],
                          "for declaration explicit init").target,
            TacType::INT, iId, "for declaration init target");
        check(requireJump(entry.instructions[2],
                          "for preheader jump")
                      .target == 1,
              "for preheader did not jump to condition");

        const BranchInstruction &condition =
            requireBranch(function.blocks[1].instructions.back(),
                          "for condition");
        check(condition.trueBlock == 2 &&
                  condition.falseBlock == 3,
              "for condition targets mismatch");
        check(requireJump(function.blocks[2].instructions.back(),
                          "for body to update")
                      .target == 4,
              "for body did not jump to update");
        const TacBlock &update = function.blocks[4];
        check(update.instructions.size() == 5 &&
                  requireJump(update.instructions.back(),
                              "for update back edge")
                          .target == 1,
              "for update did not jump back to condition");
        const BinaryInstruction &updateAdd =
            requireBinary(update.instructions[1],
                          "for update add");
        check(updateAdd.op == BinaryOp::ADD &&
                  updateAdd.resultType == TacType::INT,
              "for update arithmetic mismatch");
        const ReturnInstruction &endReturn =
            requireReturn(function.blocks[3].instructions.back(),
                          "for end return");
        check(!endReturn.value,
              "void for continuation return mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int i, int n) {\n"
            "  for (i = 0; i < n; i = i + 1) {}\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "expression-initializer for failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId iId = ownedIdNamed(
            fixture, "f", SymbolKind::PARAMETER, "i");
        const TacBlock &entry = function.blocks[0];
        check(entry.instructions.size() == 3,
              "for expression initializer count mismatch");
        requireSymbolTarget(
            requireAssign(entry.instructions[0],
                          "for expression init").target,
            TacType::INT, iId, "for expression init target");
        check(requireJump(entry.instructions[2],
                          "for expression preheader")
                      .target == 1,
              "for expression initializer did not precede loop header");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int i, int n) {\n"
            "  for (; i < n; i = i + 1) {}\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "none-initializer for failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks[0].instructions.size() == 1 &&
                  requireJump(function.blocks[0].instructions[0],
                              "for no-init preheader")
                          .target == 1,
              "for with no initializer generated unexpected setup");
        validateFunctionCfg(function);
    }
}

void testForOptionalClauses()
{
    {
        Fixture fixture = analyzeSource(
            "void f() { for (;;) { break; } }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "unconditional for failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 4,
              "unconditional for block count mismatch");
        const BranchInstruction &condition =
            requireBranch(function.blocks[1].instructions.back(),
                          "unconditional for condition");
        check(isIntConstant(condition.condition, 1) &&
                  condition.trueBlock == 2 &&
                  condition.falseBlock == 3,
              "unconditional for did not branch on constant truth");
        check(requireJump(function.blocks[2].instructions.back(),
                          "unconditional for break")
                      .target == 3,
              "unconditional for break target mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int i, int n) {\n"
            "  for (; i < n; ) {\n"
            "    if (i == 0) continue;\n"
            "    i = i + 1;\n"
            "  }\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "for without update failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        std::vector<const BreakStatement *> breaks;
        std::vector<const ContinueStatement *> continues;
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        collectBreakNodes(
            *definition.body, breaks, continues);
        check(breaks.empty() && continues.size() == 1,
              "for no-update fixture control nodes mismatch");
        const JumpInstruction &continued =
            jumpWithSpan(
                function, continues[0]->span,
                "for without update continue");
        check(continued.target == 1,
              "continue without update did not target condition");
        check(function.blocks.size() == 6,
              "for without update generated an update block");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "int bump(int x) { return x; }\n"
            "void f(int i) {\n"
            "  for (i = 0; i < 2; bump(i)) {}\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "for call update failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        const SymbolId bumpId =
            functionIdNamed(fixture, "bump");
        check(function.blocks.size() == 5,
              "for call update block count mismatch");
        const TacBlock &update = function.blocks[4];
        const CallInstruction *call = nullptr;
        for (const TacInstruction &instruction :
             update.instructions)
        {
            if (const auto *candidate =
                    std::get_if<CallInstruction>(&instruction))
                call = candidate;
        }
        check(call != nullptr &&
                  call->targetFunction == bumpId &&
                  requireJump(update.instructions.back(),
                              "for call update back edge")
                          .target == 1,
              "for update CALL or back edge mismatch");
        validateFunctionCfg(function);
    }
}

void testForContinueUpdateAndBreakExit()
{
    Fixture fixture = analyzeSource(
        "int f(int n) {\n"
        "  int s = 0;\n"
        "  for (int i = 0; i < n; i = i + 1) {\n"
        "    if (i == 2) break;\n"
        "    if (i == 1) continue;\n"
        "    s = s + i;\n"
        "  }\n"
        "  return s;\n"
        "}\n");
    TacGenerationResult result = generate(fixture);
    check(result.succeeded() && result.program() != nullptr,
          "mixed for break/continue failed");
    const TacFunction &function =
        functionNamed(*result.program(), "f");
    const SymbolId sId = ownedIdNamed(
        fixture, "f", SymbolKind::LOCAL_VARIABLE, "s");
    std::vector<const BreakStatement *> breaks;
    std::vector<const ContinueStatement *> continues;
    FunctionDefinition &definition =
        functionAt(*fixture.parsed.translationUnit, 0);
    collectBreakNodes(
        *definition.body, breaks, continues);
    check(breaks.size() == 1 && continues.size() == 1,
          "for break/continue fixture mismatch");

    check(function.blocks.size() == 9,
          "mixed for control-flow block count mismatch");
    const JumpInstruction &broken =
        jumpWithSpan(
            function, breaks[0]->span,
            "for break");
    const JumpInstruction &continued =
        jumpWithSpan(
            function, continues[0]->span,
            "for continue");
    check(broken.target == 3,
          "for break did not target loop end");
    check(continued.target == 4,
          "for continue did not target update block");
    check(requireJump(function.blocks[4].instructions.back(),
                      "for update back edge")
                  .target == 1,
          "for update did not jump to condition");
    check(requireJump(function.blocks[8].instructions.back(),
                      "for final body back edge")
                  .target == 4,
          "normal for body fallthrough did not target update");
    const ReturnInstruction &endReturn =
        requireReturn(function.blocks[3].instructions.back(),
                      "for mixed end return");
    requireSymbolOperand(
        *endReturn.value, TacType::INT, sId,
        "for mixed end return value");
    validateFunctionCfg(function);
}

void testForDeclarationAtExecutionPoint()
{
    Fixture fixture = analyzeSource(
        "int f(int n) {\n"
        "  if (n) {\n"
        "    for (int i = 0; i < 2; i = i + 1) {}\n"
        "  }\n"
        "  return 0;\n"
        "}\n");
    TacGenerationResult result = generate(fixture);
    check(result.succeeded() && result.program() != nullptr,
          "for declaration in branch failed");
    const TacFunction &function =
        functionNamed(*result.program(), "f");
    const SymbolId iId = ownedIdNamed(
        fixture, "f", SymbolKind::LOCAL_VARIABLE, "i");
    const TacBlock &entry = function.blocks[0];
    const BranchInstruction &outerBranch =
        requireBranch(entry.instructions.back(),
                      "outer if before for");
    check(outerBranch.trueBlock == 1 &&
              outerBranch.falseBlock == 2,
          "outer if structure mismatch");
    for (const TacInstruction &instruction : entry.instructions)
    {
        if (const auto *assign =
                std::get_if<AssignInstruction>(&instruction))
        {
            const auto *target =
                std::get_if<SymbolRef>(&assign->target.storage);
            check(target == nullptr || target->id != iId,
                  "for declaration initialization was hoisted to entry");
        }
    }

    const TacBlock &thenBlock = function.blocks[1];
    check(thenBlock.instructions.size() == 3,
          "for declaration-initializer block count mismatch");
    requireSymbolTarget(
        requireAssign(thenBlock.instructions[0],
                      "for in-branch zero").target,
        TacType::INT, iId, "for in-branch zero target");
    requireSymbolTarget(
        requireAssign(thenBlock.instructions[1],
                      "for in-branch init").target,
        TacType::INT, iId, "for in-branch init target");
    check(requireJump(thenBlock.instructions[2],
                      "for in-branch entry jump")
                  .target == 3,
          "for declaration did not enter condition after initialization");
    validateFunctionCfg(function);
}

void testNestedLoopKinds()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int a, int b) {\n"
            "  while (a) { while (b) { b = 0; } a = 0; }\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "while-in-while failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 7 &&
                  requireJump(function.blocks[2].instructions.back(),
                              "outer body to inner condition")
                          .target == 4,
              "nested while entry flow mismatch");
        const BranchInstruction &outer =
            requireBranch(function.blocks[1].instructions.back(),
                          "outer while condition");
        const BranchInstruction &inner =
            requireBranch(function.blocks[4].instructions.back(),
                          "inner while condition");
        check(outer.trueBlock == 2 && outer.falseBlock == 3 &&
                  inner.trueBlock == 5 && inner.falseBlock == 6,
              "nested while condition targets mismatch");
        check(requireJump(function.blocks[5].instructions.back(),
                          "inner while back edge")
                      .target == 4 &&
                  requireJump(function.blocks[6].instructions.back(),
                              "inner exit to outer back edge")
                          .target == 1,
              "nested while back edges mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int a, int b) {\n"
            "  while (a) { for (; b; ) { b = 0; } a = 0; }\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "for-in-while failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(requireJump(function.blocks[2].instructions.back(),
                          "outer while body to for")
                      .target == 4,
              "for-in-while preheader mismatch");
        const BranchInstruction &inner =
            requireBranch(function.blocks[4].instructions.back(),
                          "inner for condition");
        check(inner.trueBlock == 5 &&
                  inner.falseBlock == 6 &&
                  requireJump(function.blocks[5].instructions.back(),
                              "inner for back edge")
                          .target == 4 &&
                  requireJump(function.blocks[6].instructions.back(),
                              "inner for exit to outer back edge")
                          .target == 1,
              "for-in-while CFG targets mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int a, int b) {\n"
            "  for (; a; ) { while (b) { b = 0; } a = 0; }\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "while-in-for failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(requireJump(function.blocks[2].instructions.back(),
                          "for body to while")
                      .target == 4,
              "while-in-for preheader mismatch");
        const BranchInstruction &inner =
            requireBranch(function.blocks[4].instructions.back(),
                          "inner while condition");
        check(inner.trueBlock == 5 &&
                  inner.falseBlock == 6 &&
                  requireJump(function.blocks[5].instructions.back(),
                              "inner while back edge")
                          .target == 4 &&
                  requireJump(function.blocks[6].instructions.back(),
                              "inner while exit to outer for back edge")
                          .target == 1,
              "while-in-for CFG targets mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int a, int b) {\n"
            "  for (; a; ) { do { b = 0; } while (b); a = 0; }\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "do-while-in-for failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(requireJump(function.blocks[2].instructions.back(),
                          "for body to do body")
                      .target == 4 &&
                  requireJump(function.blocks[4].instructions.back(),
                              "do body to condition")
                          .target == 5,
              "do-while-in-for entry flow mismatch");
        const BranchInstruction &inner =
            requireBranch(function.blocks[5].instructions.back(),
                          "inner do condition");
        check(inner.trueBlock == 4 &&
                  inner.falseBlock == 6 &&
                  requireJump(function.blocks[6].instructions.back(),
                              "do exit to outer for back edge")
                          .target == 1,
              "do-while-in-for CFG targets mismatch");
        validateFunctionCfg(function);
    }
}

void testNestedLoopControlTargets()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int outer, int inner) {\n"
            "  while (outer) {\n"
            "    for (; inner; inner = inner - 1) {\n"
            "      if (outer) break; else continue;\n"
            "    }\n"
            "    outer = outer - 1;\n"
            "  }\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "nested loop controls failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        std::vector<const BreakStatement *> breaks;
        std::vector<const ContinueStatement *> continues;
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        collectBreakNodes(
            *definition.body, breaks, continues);
        check(breaks.size() == 1 && continues.size() == 1,
              "nested loop control nodes mismatch");
        const JumpInstruction &broken =
            jumpWithSpan(function, breaks[0]->span,
                         "inner loop break");
        const JumpInstruction &continued =
            jumpWithSpan(function, continues[0]->span,
                         "inner loop continue");
        check(broken.target == 6,
              "inner break escaped to outer loop end");
        check(continued.target == 7,
              "inner continue did not target inner update");
        check(requireJump(function.blocks[7].instructions.back(),
                          "inner update back edge")
                      .target == 4,
              "inner update did not return to inner condition");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int a, int b) {\n"
            "  while (a) { if (b) break; continue; }\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "outer loop controls failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        std::vector<const BreakStatement *> breaks;
        std::vector<const ContinueStatement *> continues;
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        collectBreakNodes(
            *definition.body, breaks, continues);
        check(breaks.size() == 1 && continues.size() == 1,
              "outer loop control nodes mismatch");
        const JumpInstruction &broken =
            jumpWithSpan(function, breaks[0]->span,
                         "outer loop break");
        const JumpInstruction &continued =
            jumpWithSpan(function, continues[0]->span,
                         "outer loop continue");
        check(broken.target == 3,
              "outer break did not target outer loop end");
        check(continued.target == 1,
              "outer continue did not target outer condition");
        validateFunctionCfg(function);
    }
}

void testLoopFunctionFlowAndExpressionRetention()
{
    {
        Fixture fixture = analyzeSource(
            "int f(int x) {\n"
            "  while (x) { if (x) return 1; else return 2; }\n"
            "  return 0;\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "all-return loop body failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 6,
              "all-return loop body generated a useless join");
        check(std::holds_alternative<ReturnInstruction>(
                  function.blocks[3].instructions.back()) &&
                  std::holds_alternative<ReturnInstruction>(
                      function.blocks[4].instructions.back()) &&
                  std::holds_alternative<ReturnInstruction>(
                      function.blocks[5].instructions.back()) &&
                  requireJump(function.blocks[0].instructions.back(),
                              "while preheader")
                          .target == 1,
              "all-return loop body structure mismatch");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "int f(int x) { while (x) {} return 1; x = 2; }\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "unreachable statement after loop return failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        bool foundTwo = false;
        for (const TacBlock &block : function.blocks)
        {
            for (const TacInstruction &instruction :
                 block.instructions)
            {
                if (const auto *assign =
                        std::get_if<AssignInstruction>(
                            &instruction))
                {
                    if (isIntConstant(assign->source, 2))
                        foundTwo = true;
                }
            }
        }
        check(!foundTwo,
              "statement after loop-following RETURN generated TAC");
        validateFunctionCfg(function);
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int a, int b, int c) {\n"
            "  for (; a && b; c && b) { a = 0; }\n"
            "}\n");
        TacGenerationResult result = generate(fixture);
        check(result.succeeded() && result.program() != nullptr,
              "short-circuit for condition/update failed");
        const TacFunction &function =
            functionNamed(*result.program(), "f");
        check(function.blocks.size() == 11,
              "short-circuit for CFG block count mismatch");
        const TacBlock &updateEntry = function.blocks[4];
        const BranchInstruction &updateLeft =
            requireBranch(updateEntry.instructions.back(),
                          "short-circuit update left");
        check(updateLeft.trueBlock == 8 &&
                  updateLeft.falseBlock == 9,
              "short-circuit update entry targets mismatch");
        check(requireJump(function.blocks[9].instructions.back(),
                          "short-circuit update back edge")
                      .target == 1,
              "short-circuit update did not jump to condition");
        validateFunctionCfg(function);
    }
}

void testLoopFailureAtomicity()
{
    {
        Fixture fixture = analyzeSource(
            "int first() { return 1; }\n"
            "void second(int x) { while (x) { x = 1; } }\n");
        FunctionDefinition &second =
            functionAt(*fixture.parsed.translationUnit, 1);
        auto *loop = dynamic_cast<WhileStatement *>(
            second.body->statements.at(0).get());
        check(loop != nullptr && loop->condition,
              "loop failure fixture is not a while");
        loop->condition =
            std::make_unique<IntegerLiteralExpression>(
                IntegerLiteralValue{1}, span(9100, 120, 1));

        TacGenerationResult result = generate(fixture);
        check(!result.succeeded() && result.program() == nullptr &&
                  result.takeProgram() == nullptr &&
                  findDiagnostic(
                      result.diagnostics(),
                      "E_TAC_MISSING_EXPRESSION_INFO") != nullptr,
              "later loop failure published a partial Program");
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { while (x) { x = 1; } }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        auto *loop = dynamic_cast<WhileStatement *>(
            definition.body->statements.at(0).get());
        check(loop != nullptr,
              "loop body failure fixture is not a while");
        auto *body = dynamic_cast<BlockStatement *>(
            loop->body.get());
        check(body != nullptr && body->statements.size() == 1,
              "loop body failure fixture is malformed");
        const SourceSpan replacementSpan = span(9200, 130, 1);
        body->statements[0] =
            std::make_unique<ExpressionStatement>(
                std::make_unique<IntegerLiteralExpression>(
                    IntegerLiteralValue{7}, replacementSpan),
                replacementSpan);

        TacGenerationResult result = generate(fixture);
        check(!result.succeeded() && result.program() == nullptr &&
                  result.takeProgram() == nullptr &&
                  findDiagnostic(
                      result.diagnostics(),
                      "E_TAC_MISSING_EXPRESSION_INFO") != nullptr,
              "loop body failure published a partial Program");
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { while (x) {} }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        auto *loop = dynamic_cast<WhileStatement *>(
            definition.body->statements.at(0).get());
        check(loop != nullptr,
              "loop flow mismatch fixture is not a while");
        fixture.semantic.model->recordStatementFlow(
            *loop, ControlFlowInfo{false, false, false});

        TacGenerationResult result = generate(fixture);
        check(!result.succeeded() && result.program() == nullptr &&
                  result.takeProgram() == nullptr &&
                  findDiagnostic(
                      result.diagnostics(),
                      "E_TAC_CONTROL_FLOW_MISMATCH") != nullptr,
              "inconsistent loop flow metadata was accepted");
    }
}

void testLoopControlDiagnostics()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int x) { while (x) { break; } x = 0; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        auto *loop = dynamic_cast<WhileStatement *>(
            definition.body->statements.at(0).get());
        check(loop != nullptr,
              "outside-break fixture is not a while");
        auto *loopBody = dynamic_cast<BlockStatement *>(
            loop->body.get());
        check(loopBody != nullptr &&
                  loopBody->statements.size() == 1,
              "outside-break fixture has no loop break");
        StatementPtr broken =
            std::move(loopBody->statements[0]);
        definition.body->statements[0] = std::move(broken);

        TacGenerationResult result = generate(fixture);
        check(!result.succeeded() && result.program() == nullptr &&
                  result.takeProgram() == nullptr &&
                  findDiagnostic(
                      result.diagnostics(),
                      "E_TAC_INVALID_LOOP_CONTROL") != nullptr,
              "break without loop context was not rejected");
    }

    {
        Fixture fixture = analyzeSource(
            "void f(int x) { while (x) { continue; } x = 0; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        auto *loop = dynamic_cast<WhileStatement *>(
            definition.body->statements.at(0).get());
        check(loop != nullptr,
              "outside-continue fixture is not a while");
        auto *loopBody = dynamic_cast<BlockStatement *>(
            loop->body.get());
        check(loopBody != nullptr &&
                  loopBody->statements.size() == 1,
              "outside-continue fixture has no continue");
        StatementPtr continued =
            std::move(loopBody->statements[0]);
        definition.body->statements[0] = std::move(continued);

        TacGenerationResult result = generate(fixture);
        check(!result.succeeded() && result.program() == nullptr &&
                  result.takeProgram() == nullptr &&
                  findDiagnostic(
                      result.diagnostics(),
                      "E_TAC_INVALID_LOOP_CONTROL") != nullptr,
              "continue without loop context was not rejected");
    }
}

void testLoopResourceExhaustion()
{
    {
        Fixture fixture = analyzeSource(
            "void f(int x) { while (x) { x = 1; } }\n");
        detail::GenerationContext context(
            *fixture.parsed.translationUnit,
            *fixture.semantic.model);
        check(context.buildMetadata(),
              "block exhaustion metadata failed");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        detail::FunctionBuilder builder(
            context.draftProgram().functions[0], 0,
            std::numeric_limits<BlockId>::max());
        BlockId entry = 0;
        check(builder.createEntryBlock(entry) ==
                  detail::FunctionBuildStatus::OK,
              "block exhaustion entry setup failed");
        detail::FunctionBodyLowerer lowerer(
            context, builder, entry, definition, TacType::VOID);
        check(!lowerer.lower() &&
                  findDiagnostic(
                      context.diagnostics(),
                      "E_TAC_BLOCK_ID_EXHAUSTED") != nullptr,
              "loop BlockId exhaustion was not rejected");
        TacGenerationResult result = context.finish();
        check(!result.succeeded() && result.program() == nullptr &&
                  result.takeProgram() == nullptr,
              "loop BlockId exhaustion published Program");
    }

    {
        constexpr std::uint64_t exhausted =
            static_cast<std::uint64_t>(
                std::numeric_limits<TempId>::max()) +
            1U;
        Fixture fixture = analyzeSource(
            "void f(int x) { while (x + 1) { x = 1; } }\n");
        detail::GenerationContext context(
            *fixture.parsed.translationUnit,
            *fixture.semantic.model);
        check(context.buildMetadata(),
              "temp exhaustion metadata failed");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        detail::FunctionBuilder builder(
            context.draftProgram().functions[0], exhausted, 0);
        BlockId entry = 0;
        check(builder.createEntryBlock(entry) ==
                  detail::FunctionBuildStatus::OK,
              "temp exhaustion entry setup failed");
        detail::FunctionBodyLowerer lowerer(
            context, builder, entry, definition, TacType::VOID);
        check(!lowerer.lower() &&
                  findDiagnostic(
                      context.diagnostics(),
                      "E_TAC_TEMP_ID_EXHAUSTED") != nullptr,
              "loop TempId exhaustion was not rejected");
        TacGenerationResult result = context.finish();
        check(!result.succeeded() && result.program() == nullptr &&
                  result.takeProgram() == nullptr,
              "loop TempId exhaustion published Program");
    }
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
        {"while core CFGs", testWhileCoreCfgs},
        {"while condition expressions",
         testWhileConditionExpressions},
        {"do-while core CFGs", testDoWhileCoreCfgs},
        {"do-while condition expressions",
         testDoWhileConditionExpressions},
        {"for core CFGs", testForCoreCfgs},
        {"for optional clauses", testForOptionalClauses},
        {"for continue update and break exit",
         testForContinueUpdateAndBreakExit},
        {"for declaration at execution point",
         testForDeclarationAtExecutionPoint},
        {"nested loop kinds", testNestedLoopKinds},
        {"nested loop control targets",
         testNestedLoopControlTargets},
        {"loop function flow and expression retention",
         testLoopFunctionFlowAndExpressionRetention},
        {"loop failure atomicity", testLoopFailureAtomicity},
        {"loop control diagnostics",
         testLoopControlDiagnostics},
        {"loop resource exhaustion",
         testLoopResourceExhaustion}
    };

    int passed = 0;
    int failed = 0;
    for (const TestCase &test : tests)
    {
        try
        {
            test.function();
            ++passed;
            std::cout << "PASS cfront TAC loop: " << test.name
                      << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront TAC loop: " << test.name
                      << ": " << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, " << passed
              << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
