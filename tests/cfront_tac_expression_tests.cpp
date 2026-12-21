#include "cfront/tac_generator.hpp"

#include "tac_generator_internal.hpp"

#include "cfront/ast.hpp"
#include "cfront/parser.hpp"
#include "cfront/semantic_analyzer.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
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
    SemanticResult semantic = analyzer.analyze(*parsed.translationUnit);
    check(semantic.success && semantic.model != nullptr &&
              !semantic.hasErrors(),
          "fixture source failed semantic analysis");
    return Fixture{std::move(parsed), std::move(semantic)};
}

FunctionDefinition &functionAt(TranslationUnit &unit, std::size_t index)
{
    auto *definition = dynamic_cast<FunctionDefinition *>(
        unit.declarations.at(index).get());
    check(definition != nullptr, "fixture declaration is not a function");
    return *definition;
}

const Expression &expressionStatementAt(
    const FunctionDefinition &definition, std::size_t statementIndex)
{
    const auto *statement = dynamic_cast<const ExpressionStatement *>(
        definition.body->statements.at(statementIndex).get());
    check(statement != nullptr && statement->expression != nullptr,
          "fixture statement is not an expression");
    return *statement->expression;
}

struct ExpressionHarness
{
    Fixture fixture;
    std::size_t declarationIndex;
    std::size_t metadataFunctionIndex;
    detail::GenerationContext context;
    detail::FunctionBuilder builder;
    BlockId entryBlock = 0;

    explicit ExpressionHarness(
        std::string source, std::size_t declarationIndex_ = 0,
        std::size_t metadataFunctionIndex_ = 0,
        std::uint64_t nextTemp = 0, std::uint64_t nextBlock = 0)
        : fixture(analyzeSource(std::move(source))),
          declarationIndex(declarationIndex_),
          metadataFunctionIndex(metadataFunctionIndex_),
          context(*fixture.parsed.translationUnit, *fixture.semantic.model),
          builder(
              metadata(context, metadataFunctionIndex),
              nextTemp, nextBlock)
    {
        check(builder.createEntryBlock(entryBlock) ==
                      detail::FunctionBuildStatus::OK,
              "could not create expression test entry block");
    }

    static TacFunction metadata(
        detail::GenerationContext &context, std::size_t functionIndex)
    {
        check(context.buildMetadata(),
              "expression fixture metadata failed");
        check(functionIndex < context.draftProgram().functions.size(),
              "expression fixture function index is invalid");
        return context.draftProgram().functions[functionIndex];
    }

    FunctionDefinition &definition()
    {
        return functionAt(*fixture.parsed.translationUnit, declarationIndex);
    }
};

struct LoweredRun
{
    detail::LoweredExpression lowered;
    TacFunction function;
};

TacFunction finalizeWithSyntheticReturn(
    ExpressionHarness &harness, BlockId currentBlock)
{
    check(harness.builder.terminateBlock(
              currentBlock,
              ReturnInstruction{std::nullopt, span(9000, 100, 1)}) ==
              detail::FunctionBuildStatus::OK,
          "could not terminate expression test block");
    TacFunction function;
    check(harness.builder.finalize(function) ==
              detail::FunctionBuildStatus::OK,
          "could not finalize expression test function");
    return function;
}

LoweredRun lowerAndFinalize(
    ExpressionHarness &harness, const Expression &expression)
{
    detail::ExpressionLowerer lowerer(
        harness.context, harness.builder, harness.entryBlock);
    detail::LoweredExpression lowered = lowerer.lower(expression);
    check(lowered.succeeded && lowered.value &&
              harness.context.diagnostics().empty(),
          "expression lowering failed unexpectedly");
    return LoweredRun{
        lowered, finalizeWithSyntheticReturn(
                     harness, lowerer.currentBlock())};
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

void requireTemp(
    const std::optional<TacOperand> &operand, TacType type,
    TempId expectedId, const std::string &label)
{
    check(operand && operand->type == type &&
              std::holds_alternative<TempRef>(operand->storage) &&
              std::get<TempRef>(operand->storage).id == expectedId,
          label + ": expected temp operand mismatch");
}

const AssignInstruction &requireAssign(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *assign = std::get_if<AssignInstruction>(&instruction);
    check(assign != nullptr, label + ": expected ASSIGN");
    return *assign;
}

const CastInstruction &requireCast(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *cast = std::get_if<CastInstruction>(&instruction);
    check(cast != nullptr, label + ": expected CAST");
    return *cast;
}

const CallInstruction &requireCall(
    const TacInstruction &instruction, const std::string &label)
{
    const auto *call = std::get_if<CallInstruction>(&instruction);
    check(call != nullptr, label + ": expected CALL");
    return *call;
}

const TacBlock &requireBlock(
    const TacFunction &function, BlockId id, const std::string &label)
{
    check(id < function.blocks.size() &&
              function.blocks[id].id == id,
          label + ": missing or non-dense block");
    return function.blocks[id];
}

void validateBasicBlocks(const TacFunction &function)
{
    check(!function.blocks.empty() &&
              function.entryBlock < function.blocks.size(),
          "function has no valid entry block");
    std::vector<std::vector<BlockId>> successors(function.blocks.size());
    std::vector<std::size_t> predecessors(function.blocks.size(), 0);

    for (std::size_t i = 0; i < function.blocks.size(); ++i)
    {
        const TacBlock &block = function.blocks[i];
        check(block.id == i, "block IDs are not dense");
        check(!block.instructions.empty(),
              "basic block is empty");
        std::size_t terminatorCount = 0;
        for (std::size_t j = 0; j < block.instructions.size(); ++j)
        {
            const bool terminator =
                isTerminator(block.instructions[j]);
            if (terminator)
                ++terminatorCount;
            check(!terminator || j + 1 == block.instructions.size(),
                  "terminator is not the final instruction");
        }
        check(terminatorCount == 1,
              "basic block does not have exactly one terminator");

        const TacInstruction &terminator = block.instructions.back();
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
}

void testConstantsAndIdentifiers()
{
    {
        ExpressionHarness harness(
            "void f() { 42; 1.5; 'A'; }\n");
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        const FunctionDefinition &function = harness.definition();

        detail::LoweredExpression integer =
            lowerer.lower(expressionStatementAt(function, 0));
        check(integer.succeeded && integer.value &&
                  integer.value->type == TacType::INT &&
                  std::get<IntConstant>(
                      std::get<TacConstant>(integer.value->storage)).value == 42,
              "integer literal lowering mismatch");

        detail::LoweredExpression floating =
            lowerer.lower(expressionStatementAt(function, 1));
        check(floating.succeeded && floating.value &&
                  floating.value->type == TacType::FLOAT &&
                  std::get<FloatConstant>(
                      std::get<TacConstant>(floating.value->storage))
                          .binary64Bits ==
                      floatConstantFromDouble(1.5).binary64Bits,
              "float literal lowering mismatch");

        detail::LoweredExpression character =
            lowerer.lower(expressionStatementAt(function, 2));
        check(character.succeeded && character.value &&
                  character.value->type == TacType::CHAR &&
                  std::get<CharConstant>(
                      std::get<TacConstant>(character.value->storage)).value ==
                      65,
              "char literal lowering mismatch");

        TacFunction functionResult = finalizeWithSyntheticReturn(
            harness, lowerer.currentBlock());
        check(functionResult.blocks[0].instructions.size() == 1 &&
                  isTerminator(functionResult.blocks[0].instructions[0]),
              "constant expressions unexpectedly emitted instructions");
    }

    {
        ExpressionHarness harness(
            "int global_value;\n"
            "void f(int parameter) {\n"
            "  int local_value = 1;\n"
            "  global_value;\n"
            "  parameter;\n"
            "  local_value;\n"
            "}\n",
            1, 0);
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        const FunctionDefinition &function = harness.definition();
        const auto &model = *harness.fixture.semantic.model;
        for (std::size_t i = 0; i < 3; ++i)
        {
            const Expression &expression =
                expressionStatementAt(function, i + 1);
            const ExpressionInfo &info = model.expressionInfo(expression);
            detail::LoweredExpression lowered =
                lowerer.lower(expression);
            check(lowered.succeeded && lowered.value &&
                      lowered.value->type == TacType::INT &&
                      std::holds_alternative<SymbolRef>(
                          lowered.value->storage) &&
                      info.referencedSymbol &&
                      std::get<SymbolRef>(
                          lowered.value->storage).id ==
                          *info.referencedSymbol,
                  "variable identifier lowering mismatch");
        }
        TacFunction functionResult = finalizeWithSyntheticReturn(
            harness, lowerer.currentBlock());
        check(functionResult.blocks[0].instructions.size() == 1,
              "identifier expressions unexpectedly emitted instructions");
    }
}

void testImplicitConversions()
{
    ExpressionHarness harness(
        "void f(char c, int i, float x) {\n"
        "  c + c;\n"
        "  c * x;\n"
        "  i + x;\n"
        "}\n");
    detail::ExpressionLowerer lowerer(
        harness.context, harness.builder, harness.entryBlock);
    const FunctionDefinition &function = harness.definition();
    for (std::size_t i = 0; i < 3; ++i)
    {
        detail::LoweredExpression lowered =
            lowerer.lower(expressionStatementAt(function, i));
        check(lowered.succeeded && lowered.value,
              "implicit conversion expression failed");
    }
    TacFunction result = finalizeWithSyntheticReturn(
        harness, lowerer.currentBlock());
    const auto &instructions = result.blocks[0].instructions;
    check(instructions.size() == 8,
          "unexpected implicit conversion instruction count");
    const CastInstruction &leftChar1 =
        requireCast(instructions[0], "c+c left");
    const CastInstruction &rightChar1 =
        requireCast(instructions[1], "c+c right");
    check(leftChar1.kind == CastKind::CHAR_TO_INT &&
              leftChar1.resultType == TacType::INT &&
              rightChar1.kind == CastKind::CHAR_TO_INT,
          "char+char conversion mismatch");
    check(std::holds_alternative<BinaryInstruction>(instructions[2]),
          "char+char binary missing");

    const CastInstruction &charToFloat =
        requireCast(instructions[3], "c*x left");
    check(charToFloat.kind == CastKind::CHAR_TO_FLOAT &&
              charToFloat.resultType == TacType::FLOAT &&
              std::holds_alternative<BinaryInstruction>(instructions[4]),
          "char*float conversion mismatch");
    const CastInstruction &intToFloat =
        requireCast(instructions[5], "i+x left");
    check(intToFloat.kind == CastKind::INT_TO_FLOAT &&
              intToFloat.resultType == TacType::FLOAT &&
              std::holds_alternative<BinaryInstruction>(instructions[6]),
          "int+float conversion mismatch");
}

void testExplicitAndIdentityCasts()
{
    {
        ExpressionHarness harness(
            "void f(char c, int i, float x) {\n"
            "  (int)c; (float)c; (float)i; (char)i; (int)x; (char)x;\n"
            "}\n");
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        const FunctionDefinition &function = harness.definition();
        const CastKind expectedKinds[]{
            CastKind::CHAR_TO_INT, CastKind::CHAR_TO_FLOAT,
            CastKind::INT_TO_FLOAT, CastKind::INT_TO_CHAR,
            CastKind::FLOAT_TO_INT, CastKind::FLOAT_TO_CHAR};
        for (std::size_t i = 0; i < 6; ++i)
        {
            detail::LoweredExpression lowered =
                lowerer.lower(expressionStatementAt(function, i));
            check(lowered.succeeded && lowered.value,
                  "explicit cast expression failed");
        }
        TacFunction result = finalizeWithSyntheticReturn(
            harness, lowerer.currentBlock());
        const auto &instructions = result.blocks[0].instructions;
        check(instructions.size() == 7,
              "explicit cast instruction count mismatch");
        for (std::size_t i = 0; i < 6; ++i)
            check(requireCast(instructions[i], "explicit cast").kind ==
                      expectedKinds[i],
                  "explicit cast kind mismatch");
    }

    {
        ExpressionHarness harness(
            "void f(char c, int i, float x) {\n"
            "  (int)i; (char)c; (float)x; (int)i + x;\n"
            "}\n");
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        const FunctionDefinition &function = harness.definition();
        const auto &model = *harness.fixture.semantic.model;
        const TacType expectedTypes[]{
            TacType::INT, TacType::CHAR, TacType::FLOAT};
        for (std::size_t i = 0; i < 3; ++i)
        {
            const Expression &expression =
                expressionStatementAt(function, i);
            const auto *cast =
                dynamic_cast<const CastExpression *>(&expression);
            check(cast != nullptr &&
                      model.expressionInfo(expression).explicitCastTarget &&
                      model.expressionInfo(*cast->operand).type ==
                          *model.expressionInfo(expression).explicitCastTarget,
                  "identity cast AST or SemanticModel metadata missing");
            detail::LoweredExpression lowered =
                lowerer.lower(expression);
            check(lowered.succeeded && lowered.value &&
                      lowered.value->type == expectedTypes[i] &&
                      std::holds_alternative<SymbolRef>(
                          lowered.value->storage),
                  "identity cast did not return original operand");
        }

        detail::LoweredExpression outer =
            lowerer.lower(expressionStatementAt(function, 3));
        check(outer.succeeded && outer.value &&
                  outer.value->type == TacType::FLOAT,
              "identity cast outer conversion failed");
        TacFunction result = finalizeWithSyntheticReturn(
            harness, lowerer.currentBlock());
        const auto &instructions = result.blocks[0].instructions;
        check(instructions.size() == 3,
              "identity casts generated unexpected instructions");
        const CastInstruction &cast =
            requireCast(instructions[0], "(int)i + x");
        check(cast.kind == CastKind::INT_TO_FLOAT &&
                  cast.resultType == TacType::FLOAT &&
                  std::holds_alternative<BinaryInstruction>(instructions[1]),
              "identity cast lost outer implicit conversion");
    }
}

void testUnaryExpressions()
{
    ExpressionHarness harness(
        "void f(char c, int i, float x) {\n"
        "  +c; -i; -x; !c; !i; !x;\n"
        "}\n");
    detail::ExpressionLowerer lowerer(
        harness.context, harness.builder, harness.entryBlock);
    const FunctionDefinition &function = harness.definition();
    std::vector<TempId> expectedIds{0, 1, 2, 3, 4, 5};
    for (std::size_t i = 0; i < 6; ++i)
    {
        detail::LoweredExpression lowered =
            lowerer.lower(expressionStatementAt(function, i));
        check(lowered.succeeded && lowered.value,
              "unary expression failed");
        requireTemp(lowered.value, i == 2 ? TacType::FLOAT : TacType::INT,
                    expectedIds[i], "unary result");
    }
    TacFunction result = finalizeWithSyntheticReturn(
        harness, lowerer.currentBlock());
    const auto &instructions = result.blocks[0].instructions;
    check(instructions.size() == 7, "unary instruction count mismatch");

    const CastInstruction &promotion =
        requireCast(instructions[0], "+c promotion");
    check(promotion.kind == CastKind::CHAR_TO_INT &&
              promotion.resultType == TacType::INT,
          "+c conversion mismatch");

    const auto *negInt =
        std::get_if<UnaryInstruction>(&instructions[1]);
    const auto *negFloat =
        std::get_if<UnaryInstruction>(&instructions[2]);
    check(negInt && negInt->op == UnaryOp::NEGATE &&
              negInt->resultType == TacType::INT &&
              negFloat && negFloat->op == UnaryOp::NEGATE &&
              negFloat->resultType == TacType::FLOAT,
          "negate instructions mismatch");
    for (std::size_t i = 3; i < 6; ++i)
    {
        const auto *logical =
            std::get_if<UnaryInstruction>(&instructions[i]);
        check(logical && logical->op == UnaryOp::LOGICAL_NOT &&
                  logical->resultType == TacType::INT,
              "logical-not instruction mismatch");
    }
}

void testArithmeticAndComparisonExpressions()
{
    ExpressionHarness harness(
        "void f(int a, int b, float x, float y) {\n"
        "  a+b; a-b; a*b; a/b; a%b;\n"
        "  x+y; x-y; x*y; x/y;\n"
        "  a==b; a!=b; a<b; a<=b; a>b; a>=b; x<y;\n"
        "}\n");
    detail::ExpressionLowerer lowerer(
        harness.context, harness.builder, harness.entryBlock);
    const FunctionDefinition &function = harness.definition();
    for (std::size_t i = 0; i < 16; ++i)
    {
        detail::LoweredExpression lowered =
            lowerer.lower(expressionStatementAt(function, i));
        check(lowered.succeeded && lowered.value,
              "binary expression failed");
    }

    TacFunction result = finalizeWithSyntheticReturn(
        harness, lowerer.currentBlock());
    const auto &instructions = result.blocks[0].instructions;
    check(instructions.size() == 33,
          "binary expression instruction count mismatch");

    const BinaryOp arithmeticKinds[]{
        BinaryOp::ADD, BinaryOp::SUBTRACT, BinaryOp::MULTIPLY,
        BinaryOp::DIVIDE, BinaryOp::MODULO, BinaryOp::ADD,
        BinaryOp::SUBTRACT, BinaryOp::MULTIPLY, BinaryOp::DIVIDE};
    for (std::size_t i = 0; i < 9; ++i)
    {
        const AssignInstruction &snapshot =
            requireAssign(instructions[i * 2], "binary left snapshot");
        check(std::holds_alternative<TempRef>(snapshot.target.storage),
              "left snapshot target is not TempRef");
        const auto *binary = std::get_if<BinaryInstruction>(
            &instructions[i * 2 + 1]);
        check(binary != nullptr && binary->op == arithmeticKinds[i] &&
                  std::holds_alternative<TempRef>(binary->left.storage) &&
                  std::holds_alternative<SymbolRef>(binary->right.storage),
              "arithmetic instruction or stable-left mismatch");
    }

    const CompareOp compareKinds[]{
        CompareOp::EQUAL, CompareOp::NOT_EQUAL, CompareOp::LESS,
        CompareOp::LESS_EQUAL, CompareOp::GREATER,
        CompareOp::GREATER_EQUAL, CompareOp::LESS};
    for (std::size_t i = 0; i < 7; ++i)
    {
        const std::size_t base = 18 + i * 2;
        const AssignInstruction &snapshot =
            requireAssign(instructions[base], "compare left snapshot");
        const auto *compare =
            std::get_if<CompareInstruction>(&instructions[base + 1]);
        check(std::holds_alternative<TempRef>(snapshot.target.storage) &&
                  compare != nullptr && compare->op == compareKinds[i] &&
                  std::holds_alternative<TempRef>(compare->left.storage) &&
                  std::holds_alternative<SymbolRef>(compare->right.storage),
              "comparison instruction or stable-left mismatch");
    }
}

void testLeftOperandSnapshotOrdering()
{
    ExpressionHarness harness(
        "void f(int x) { x + (x = 5); x < (x = 10); }\n");
    detail::ExpressionLowerer lowerer(
        harness.context, harness.builder, harness.entryBlock);
    const FunctionDefinition &function = harness.definition();
    detail::LoweredExpression add =
        lowerer.lower(expressionStatementAt(function, 0));
    detail::LoweredExpression compare =
        lowerer.lower(expressionStatementAt(function, 1));
    check(add.succeeded && compare.succeeded,
          "left snapshot expressions failed");

    TacFunction result = finalizeWithSyntheticReturn(
        harness, lowerer.currentBlock());
    const auto &instructions = result.blocks[0].instructions;
    check(instructions.size() == 9,
          "left snapshot expression instruction count mismatch");

    const AssignInstruction &leftSnapshot =
        requireAssign(instructions[0], "x+(x=5) left snapshot");
    check(std::holds_alternative<TempRef>(leftSnapshot.target.storage) &&
              std::holds_alternative<SymbolRef>(
                  leftSnapshot.source.storage),
          "left snapshot is not Temp=ASSIGN Symbol");
    requireAssign(instructions[1], "x+(x=5) target store");
    requireAssign(instructions[2], "x+(x=5) result snapshot");
    const auto *addInstruction =
        std::get_if<BinaryInstruction>(&instructions[3]);
    check(addInstruction &&
              std::holds_alternative<TempRef>(
                  addInstruction->left.storage),
          "final ADD did not use stable left temp");

    requireAssign(instructions[4], "x<(x=10) left snapshot");
    requireAssign(instructions[5], "x<(x=10) target store");
    requireAssign(instructions[6], "x<(x=10) result snapshot");
    const auto *comparison =
        std::get_if<CompareInstruction>(&instructions[7]);
    check(comparison &&
              std::holds_alternative<TempRef>(
                  comparison->left.storage),
          "final COMPARE did not use stable left temp");
}

void testConstantsAndTempsAreNotResnapshotted()
{
    ExpressionHarness harness(
        "void f(int a, int b) { 1 + a; (a + b) + a; }\n");
    detail::ExpressionLowerer lowerer(
        harness.context, harness.builder, harness.entryBlock);
    const FunctionDefinition &function = harness.definition();
    check(lowerer.lower(expressionStatementAt(function, 0)).succeeded &&
              lowerer.lower(expressionStatementAt(function, 1)).succeeded,
          "constant/temp left expression failed");

    TacFunction result = finalizeWithSyntheticReturn(
        harness, lowerer.currentBlock());
    const auto &instructions = result.blocks[0].instructions;
    check(instructions.size() == 5,
          "constant/temp left operand caused extra snapshots");
    const auto *constantLeft =
        std::get_if<BinaryInstruction>(&instructions[0]);
    check(constantLeft &&
              std::holds_alternative<TacConstant>(
                  constantLeft->left.storage) &&
              std::holds_alternative<SymbolRef>(
                  constantLeft->right.storage),
          "constant left operand was unnecessarily snapshotted");
    requireAssign(instructions[1], "inner symbol snapshot");
    check(std::holds_alternative<BinaryInstruction>(instructions[2]),
          "inner binary missing");
    const auto *tempLeft =
        std::get_if<BinaryInstruction>(&instructions[3]);
    check(tempLeft &&
              std::holds_alternative<TempRef>(tempLeft->left.storage) &&
              std::holds_alternative<SymbolRef>(tempLeft->right.storage),
          "temp left operand was unnecessarily snapshotted");
}

void testAssignmentResultStability()
{
    {
        ExpressionHarness harness(
            "void f(int x) { (x = 1) + (x = 2); }\n");
        LoweredRun run = lowerAndFinalize(
            harness, expressionStatementAt(harness.definition(), 0));
        const auto &instructions = run.function.blocks[0].instructions;
        check(instructions.size() == 6,
              "(x=1)+(x=2) instruction count mismatch");
        const AssignInstruction &leftStore =
            requireAssign(instructions[0], "left assignment store");
        const AssignInstruction &leftResult =
            requireAssign(instructions[1], "left assignment result");
        const AssignInstruction &rightStore =
            requireAssign(instructions[2], "right assignment result/store");
        const AssignInstruction &rightResult =
            requireAssign(instructions[3], "right assignment result");
        check(std::holds_alternative<SymbolRef>(leftStore.target.storage) &&
                  std::holds_alternative<TempRef>(
                      leftResult.target.storage) &&
                  std::holds_alternative<SymbolRef>(
                      rightStore.target.storage) &&
                  std::holds_alternative<TempRef>(
                      rightResult.target.storage),
              "assignment store/result structure mismatch");
        const TempId leftTemp =
            std::get<TempRef>(leftResult.target.storage).id;
        const TempId rightTemp =
            std::get<TempRef>(rightResult.target.storage).id;
        check(leftTemp != rightTemp,
              "two assignments reused the same result TempId");
        const auto *add =
            std::get_if<BinaryInstruction>(&instructions[4]);
        check(add &&
                  std::get<TempRef>(add->left.storage).id == leftTemp &&
                  std::get<TempRef>(add->right.storage).id == rightTemp,
              "final ADD did not use both independent assignment results");
    }

    {
        ExpressionHarness harness(
            "void f(int x, int y) { x = (y = 3); }\n");
        LoweredRun run = lowerAndFinalize(
            harness, expressionStatementAt(harness.definition(), 0));
        const auto &instructions = run.function.blocks[0].instructions;
        check(instructions.size() == 5,
              "nested assignment instruction count mismatch");
        const AssignInstruction &innerStore =
            requireAssign(instructions[0], "inner assignment store");
        const AssignInstruction &innerResult =
            requireAssign(instructions[1], "inner assignment result");
        const AssignInstruction &outerStore =
            requireAssign(instructions[2], "outer assignment store");
        const AssignInstruction &outerResult =
            requireAssign(instructions[3], "outer assignment result");
        check(std::holds_alternative<SymbolRef>(innerStore.target.storage) &&
                  std::holds_alternative<TempRef>(
                      innerResult.target.storage) &&
                  std::holds_alternative<SymbolRef>(
                      outerStore.target.storage) &&
                  std::holds_alternative<TempRef>(
                      outerResult.target.storage) &&
                  std::holds_alternative<TempRef>(outerStore.source.storage),
              "right-associative assignment structure mismatch");
    }

    {
        ExpressionHarness harness(
            "void f(int x, int y) { (x = y) + 1; }\n");
        LoweredRun run = lowerAndFinalize(
            harness, expressionStatementAt(harness.definition(), 0));
        const auto &instructions = run.function.blocks[0].instructions;
        check(instructions.size() == 4,
              "(x=y)+1 instruction count mismatch");
        const AssignInstruction &store =
            requireAssign(instructions[0], "x=y store");
        const AssignInstruction &resultTemp =
            requireAssign(instructions[1], "x=y result");
        const auto *add =
            std::get_if<BinaryInstruction>(&instructions[2]);
        check(std::holds_alternative<TempRef>(store.source.storage) == false &&
                  std::holds_alternative<TempRef>(
                      resultTemp.target.storage) && add &&
                  std::holds_alternative<TempRef>(add->left.storage) &&
                  std::get<TempRef>(add->left.storage).id ==
                      std::get<TempRef>(resultTemp.target.storage).id,
              "assignment result was not a stable binary operand");
    }
}

void testAssignmentWithImplicitConversion()
{
    {
        ExpressionHarness harness(
            "void f(float x, int i) { x = i; }\n");
        const Expression &expression =
            expressionStatementAt(harness.definition(), 0);
        const auto &assignment =
            dynamic_cast<const AssignmentExpression &>(expression);
        const auto &model = *harness.fixture.semantic.model;
        const SymbolId targetId =
            *model.expressionInfo(*assignment.target).referencedSymbol;
        const SymbolId sourceId =
            *model.expressionInfo(*assignment.value).referencedSymbol;

        LoweredRun run = lowerAndFinalize(harness, expression);
        const auto &instructions = run.function.blocks[0].instructions;
        check(instructions.size() == 4,
              "implicit-conversion assignment instruction count mismatch");

        const CastInstruction &cast =
            requireCast(instructions[0], "x=i conversion");
        check(cast.kind == CastKind::INT_TO_FLOAT &&
                  cast.resultType == TacType::FLOAT &&
                  cast.operand.type == TacType::INT &&
                  std::holds_alternative<SymbolRef>(
                      cast.operand.storage) &&
                  std::get<SymbolRef>(cast.operand.storage).id == sourceId,
              "assignment RHS conversion source or kind mismatch");

        const AssignInstruction &targetStore =
            requireAssign(instructions[1], "x=i target store");
        const AssignInstruction &resultSnapshot =
            requireAssign(instructions[2], "x=i result snapshot");
        check(targetStore.target.type == TacType::FLOAT &&
                  std::holds_alternative<SymbolRef>(
                      targetStore.target.storage) &&
                  std::get<SymbolRef>(targetStore.target.storage).id ==
                      targetId &&
                  targetStore.source.type == TacType::FLOAT &&
                  std::holds_alternative<TempRef>(
                      targetStore.source.storage) &&
                  std::get<TempRef>(targetStore.source.storage).id ==
                      cast.result,
              "converted assignment target store mismatch");
        check(resultSnapshot.target.type == TacType::FLOAT &&
                  std::holds_alternative<TempRef>(
                      resultSnapshot.target.storage) &&
                  resultSnapshot.source.type == TacType::FLOAT &&
                  std::holds_alternative<TempRef>(
                      resultSnapshot.source.storage) &&
                  std::get<TempRef>(targetStore.source.storage).id ==
                      std::get<TempRef>(
                          resultSnapshot.source.storage).id,
              "assignment result did not snapshot converted RHS");
        const TempId resultId =
            std::get<TempRef>(resultSnapshot.target.storage).id;
        check(resultId != cast.result,
              "assignment result reused conversion TempId");
        requireTemp(run.lowered.value, TacType::FLOAT, resultId,
                    "x=i assignment result");
    }

    {
        ExpressionHarness harness(
            "void f(float x, int i) { (x = i) + x; }\n");
        const Expression &expression =
            expressionStatementAt(harness.definition(), 0);
        const auto &binary =
            dynamic_cast<const BinaryExpression &>(expression);
        const auto &assignment =
            dynamic_cast<const AssignmentExpression &>(*binary.left);
        const auto &model = *harness.fixture.semantic.model;
        const SymbolId targetId =
            *model.expressionInfo(*assignment.target).referencedSymbol;

        LoweredRun run = lowerAndFinalize(harness, expression);
        const auto &instructions = run.function.blocks[0].instructions;
        check(instructions.size() == 5,
              "(x=i)+x instruction count mismatch");

        const CastInstruction &cast =
            requireCast(instructions[0], "(x=i)+x conversion");
        const AssignInstruction &rootStore =
            requireAssign(instructions[1], "(x=i)+x target store");
        const AssignInstruction &resultSnapshot =
            requireAssign(instructions[2], "(x=i)+x result snapshot");
        const auto *add =
            std::get_if<BinaryInstruction>(&instructions[3]);
        check(cast.kind == CastKind::INT_TO_FLOAT &&
                  rootStore.target.type == TacType::FLOAT &&
                  std::holds_alternative<SymbolRef>(
                      rootStore.target.storage) &&
                  std::get<SymbolRef>(rootStore.target.storage).id ==
                      targetId &&
                  std::holds_alternative<TempRef>(
                      resultSnapshot.target.storage),
              "(x=i)+x conversion/store/result order mismatch");
        const TempId resultId =
            std::get<TempRef>(resultSnapshot.target.storage).id;
        check(add && add->op == BinaryOp::ADD &&
                  add->resultType == TacType::FLOAT &&
                  add->left.type == TacType::FLOAT &&
                  std::holds_alternative<TempRef>(add->left.storage) &&
                  std::get<TempRef>(add->left.storage).id == resultId &&
                  add->right.type == TacType::FLOAT &&
                  std::holds_alternative<SymbolRef>(add->right.storage) &&
                  std::get<SymbolRef>(add->right.storage).id == targetId,
              "(x=i)+x did not use assignment result Temp on the left");
        check(std::count_if(
                  instructions.begin(), instructions.end(),
                  [](const TacInstruction &instruction) {
                      return std::holds_alternative<CastInstruction>(
                          instruction);
                  }) == 1,
              "(x=i)+x duplicated INT_TO_FLOAT conversion");
    }
}

void testInt64MinimumForms()
{
    const char *sources[]{
        "void f() { -9223372036854775808; }\n",
        "void f() { -(9223372036854775808); }\n"};
    for (const char *source : sources)
    {
        ExpressionHarness harness(source);
        LoweredRun run = lowerAndFinalize(
            harness, expressionStatementAt(harness.definition(), 0));
        check(run.lowered.succeeded && run.lowered.value &&
                  run.lowered.value->type == TacType::INT &&
                  std::holds_alternative<TacConstant>(
                      run.lowered.value->storage) &&
                  std::get<IntConstant>(
                      std::get<TacConstant>(run.lowered.value->storage))
                          .value ==
                      std::numeric_limits<std::int64_t>::min(),
              "INT64_MIN did not become a safe IntConstant");
        check(run.function.blocks[0].instructions.size() == 1 &&
                  isTerminator(run.function.blocks[0].instructions[0]),
              "INT64_MIN unexpectedly generated NEGATE or other instructions");
    }
}

void testDiscardedResultsRetainInstructions()
{
    ExpressionHarness harness(
        "void f(int a, int b, float x) { 1 + 2; a / b; (int)x; }\n");
    detail::ExpressionLowerer lowerer(
        harness.context, harness.builder, harness.entryBlock);
    const FunctionDefinition &function = harness.definition();
    for (std::size_t i = 0; i < 3; ++i)
        check(lowerer.lower(expressionStatementAt(function, i)).succeeded,
              "discarded expression lowering failed");
    TacFunction result = finalizeWithSyntheticReturn(
        harness, lowerer.currentBlock());
    const auto &instructions = result.blocks[0].instructions;
    check(instructions.size() == 5 &&
              std::holds_alternative<BinaryInstruction>(instructions[0]) &&
              std::holds_alternative<AssignInstruction>(instructions[1]) &&
              std::holds_alternative<BinaryInstruction>(instructions[2]) &&
              std::holds_alternative<CastInstruction>(instructions[3]),
          "discarded results lost side-effect or trap-capable instructions");
}

void testExpressionErrorsAndPhaseGuards()
{
    {
        ExpressionHarness harness("void f() { 1; }\n");
        FunctionDefinition &definition = harness.definition();
        const SourceSpan newSpan = span(1000, 100, 1);
        auto literal = std::make_unique<IntegerLiteralExpression>(
            IntegerLiteralValue{7}, newSpan);
        definition.body->statements.push_back(
            std::make_unique<ExpressionStatement>(
                std::move(literal), newSpan));
        const Expression &unmapped =
            expressionStatementAt(definition, 1);
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        detail::LoweredExpression lowered = lowerer.lower(unmapped);
        const Diagnostic *diagnostic = findDiagnostic(
            harness.context.diagnostics(),
            "E_TAC_MISSING_EXPRESSION_INFO");
        check(!lowered.succeeded && !lowered.value && diagnostic &&
                  diagnostic->severity == DiagnosticSeverity::Error &&
                  diagnostic->span.start.byteOffset ==
                      newSpan.start.byteOffset,
              "missing ExpressionInfo was not diagnosed");
    }

    {
        ExpressionHarness harness("void f(int x) { x; }\n");
        const Expression &identifier =
            expressionStatementAt(harness.definition(), 0);
        ExpressionInfo info =
            harness.fixture.semantic.model->expressionInfo(identifier);
        info.referencedSymbol = 999999;
        harness.fixture.semantic.model->recordExpressionInfo(
            identifier, std::move(info));
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(identifier).succeeded &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_SYMBOL_NOT_FOUND"),
              "invalid symbol binding was not diagnosed");
    }

    {
        ExpressionHarness harness("void f() { 1; }\n");
        const Expression &literal =
            expressionStatementAt(harness.definition(), 0);
        ExpressionInfo info =
            harness.fixture.semantic.model->expressionInfo(literal);
        info.implicitConversion = ImplicitConversionKind::CHAR_TO_INT;
        info.convertedType = SemanticType::intType();
        harness.fixture.semantic.model->recordExpressionInfo(
            literal, std::move(info));
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(literal).succeeded &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_INVALID_EXPRESSION_INFO"),
              "invalid conversion metadata was not diagnosed");
    }

    {
        ExpressionHarness harness("void f(int x) { -x; }\n");
        auto *unary = dynamic_cast<UnaryExpression *>(
            &const_cast<Expression &>(
                expressionStatementAt(harness.definition(), 0)));
        check(unary != nullptr, "invalid AST fixture is not unary");
        unary->operand.reset();
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(*unary).succeeded &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_INVALID_AST"),
              "null expression child was not diagnosed");
    }

    {
        ExpressionHarness harness(
            "void f(int x) { x + 1; }\n", 0, 0,
            std::numeric_limits<TempId>::max());
        const Expression &binary =
            expressionStatementAt(harness.definition(), 0);
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        detail::LoweredExpression lowered = lowerer.lower(binary);
        const Diagnostic *diagnostic = findDiagnostic(
            harness.context.diagnostics(), "E_TAC_TEMP_ID_EXHAUSTED");
        check(!lowered.succeeded && !lowered.value && diagnostic &&
                  diagnostic->severity == DiagnosticSeverity::Error,
              "TempId exhaustion was not diagnosed");
    }
}

void testFailureStateLatch()
{
    ExpressionHarness harness(
        "void f(int x) { x + 1; x + 2; }\n");
    const Expression &firstExpression =
        expressionStatementAt(harness.definition(), 0);
    const Expression &secondExpression =
        expressionStatementAt(harness.definition(), 1);
    auto *binary = dynamic_cast<BinaryExpression *>(
        &const_cast<Expression &>(firstExpression));
    check(binary != nullptr, "failure fixture is not binary");
    binary->right = std::make_unique<IntegerLiteralExpression>(
        IntegerLiteralValue{7}, span(1500, 120, 1));

    detail::ExpressionLowerer lowerer(
        harness.context, harness.builder, harness.entryBlock);
    detail::LoweredExpression first = lowerer.lower(firstExpression);
    check(!first.succeeded && !first.value && lowerer.failed(),
          "first failed lowering did not latch failure");
    const std::size_t instructionsAfterFailure =
        harness.builder.instructionCount(harness.entryBlock);
    const TempCount tempsAfterFailure =
        harness.builder.allocatedTempCount();
    const std::size_t diagnosticsAfterFailure =
        harness.context.diagnostics().size();
    check(instructionsAfterFailure == 1 && tempsAfterFailure == 1 &&
              diagnosticsAfterFailure == 1 &&
              findDiagnostic(
                  harness.context.diagnostics(),
                  "E_TAC_MISSING_EXPRESSION_INFO") != nullptr,
          "failure did not leave the expected partial builder state");

    detail::LoweredExpression second = lowerer.lower(secondExpression);
    check(!second.succeeded && !second.value && lowerer.failed(),
          "lowering after failure unexpectedly succeeded");
    check(harness.builder.instructionCount(harness.entryBlock) ==
                  instructionsAfterFailure &&
              harness.builder.allocatedTempCount() ==
                  tempsAfterFailure &&
              harness.context.diagnostics().size() ==
                  diagnosticsAfterFailure,
          "lowering after failure changed builder or diagnostics");

    TacGenerationResult result = harness.context.finish();
    check(!result.succeeded() && result.program() == nullptr &&
              result.takeProgram() == nullptr &&
              findDiagnostic(
                  result.diagnostics(),
                  "E_TAC_MISSING_EXPRESSION_INFO") != nullptr,
          "failed lowerer allowed GenerationContext to publish a Program");
}

void testCallArgumentsAndConversions()
{
    ExpressionHarness harness(
        "int mix(int a, char c, float x) { return a; }\n"
        "void f(int i, char c, float x) { mix(7, c, i); }\n",
        1, 1);
    const auto &model = *harness.fixture.semantic.model;
    const SymbolId mixId = *model.declarationSymbol(
        functionAt(*harness.fixture.parsed.translationUnit, 0));
    const Expression &expression =
        expressionStatementAt(harness.definition(), 0);
    const auto &call =
        dynamic_cast<const CallExpression &>(expression);
    const SymbolId charId =
        *model.expressionInfo(*call.arguments[1]).referencedSymbol;
    const SymbolId intId =
        *model.expressionInfo(*call.arguments[2]).referencedSymbol;

    LoweredRun run = lowerAndFinalize(harness, expression);
    const auto &instructions = run.function.blocks[0].instructions;
    check(instructions.size() == 6,
          "mixed call instruction count mismatch");

    const AssignInstruction &constantSnapshot =
        requireAssign(instructions[0], "constant argument snapshot");
    const AssignInstruction &charSnapshot =
        requireAssign(instructions[1], "symbol argument snapshot");
    const CastInstruction &conversion =
        requireCast(instructions[2], "call argument conversion");
    const AssignInstruction &convertedSnapshot =
        requireAssign(instructions[3], "converted argument snapshot");
    const CallInstruction &callInstruction =
        requireCall(instructions[4], "mixed call");
    check(std::holds_alternative<TempRef>(
              constantSnapshot.target.storage) &&
              constantSnapshot.target.type == TacType::INT &&
              std::holds_alternative<TacConstant>(
                  constantSnapshot.source.storage),
          "constant argument was not snapshotted to an int Temp");
    check(std::holds_alternative<TempRef>(
              charSnapshot.target.storage) &&
              charSnapshot.target.type == TacType::CHAR &&
              std::holds_alternative<SymbolRef>(
                  charSnapshot.source.storage) &&
              std::get<SymbolRef>(charSnapshot.source.storage).id == charId,
          "symbol argument was not snapshotted correctly");
    check(conversion.kind == CastKind::INT_TO_FLOAT &&
              conversion.resultType == TacType::FLOAT &&
              std::holds_alternative<SymbolRef>(
                  conversion.operand.storage) &&
              std::get<SymbolRef>(conversion.operand.storage).id == intId &&
              std::holds_alternative<TempRef>(
                  convertedSnapshot.source.storage) &&
              std::get<TempRef>(
                  convertedSnapshot.source.storage).id ==
                  conversion.result,
          "argument conversion or converted snapshot mismatch");

    const TempId firstSnapshot =
        std::get<TempRef>(constantSnapshot.target.storage).id;
    const TempId secondSnapshot =
        std::get<TempRef>(charSnapshot.target.storage).id;
    const TempId thirdSnapshot =
        std::get<TempRef>(convertedSnapshot.target.storage).id;
    check(firstSnapshot != secondSnapshot &&
              secondSnapshot != thirdSnapshot &&
              firstSnapshot != thirdSnapshot &&
              callInstruction.targetFunction == mixId &&
              callInstruction.arguments.size() == 3 &&
              callInstruction.arguments[0].id == firstSnapshot &&
              callInstruction.arguments[1].id == secondSnapshot &&
              callInstruction.arguments[2].id == thirdSnapshot &&
              callInstruction.result &&
              *callInstruction.result != firstSnapshot &&
              *callInstruction.result != secondSnapshot &&
              *callInstruction.result != thirdSnapshot,
          "CALL arguments are not ordered independent TempRefs");
    requireTemp(
        run.lowered.value, TacType::INT,
        *callInstruction.result, "non-void call result");
}

void testZeroArgumentAndVoidCalls()
{
    {
        ExpressionHarness harness(
            "int zero() { return 42; }\n"
            "void f() { zero(); }\n",
            1, 1);
        LoweredRun run = lowerAndFinalize(
            harness, expressionStatementAt(harness.definition(), 0));
        const auto &instructions = run.function.blocks[0].instructions;
        check(instructions.size() == 2,
              "zero-argument call instruction count mismatch");
        const CallInstruction &call =
            requireCall(instructions[0], "zero call");
        check(call.arguments.empty() && call.result &&
                  call.resultType == TacType::INT,
              "zero-argument non-void CALL mismatch");
        requireTemp(run.lowered.value, TacType::INT, *call.result,
                    "zero call result");
    }

    {
        ExpressionHarness harness(
            "void sink(int x) {}\n"
            "void f(int a) { sink(a); }\n",
            1, 1);
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        const Expression &expression =
            expressionStatementAt(harness.definition(), 0);
        detail::LoweredExpression lowered = lowerer.lower(expression);
        check(lowered.succeeded && !lowered.value && !lowerer.failed() &&
                  harness.context.diagnostics().empty(),
              "void call must succeed without a value or failure latch");
        TacFunction function = finalizeWithSyntheticReturn(
            harness, lowerer.currentBlock());
        const auto &instructions = function.blocks[0].instructions;
        check(instructions.size() == 3,
              "void call instruction count mismatch");
        const AssignInstruction &snapshot =
            requireAssign(instructions[0], "void call argument snapshot");
        const CallInstruction &call =
            requireCall(instructions[1], "void call");
        check(!call.result &&
                  call.resultType == TacType::VOID &&
                  call.arguments.size() == 1 &&
                  call.arguments[0].id ==
                      std::get<TempRef>(snapshot.target.storage).id,
              "void CALL result or argument mismatch");
    }
}

void testCallLeftToRightEvaluation()
{
    ExpressionHarness harness(
        "int take(int a, int b) { return a; }\n"
        "void f(int x) { take(x, x = 5); }\n",
        1, 1);
    LoweredRun run = lowerAndFinalize(
        harness, expressionStatementAt(harness.definition(), 0));
    const auto &instructions = run.function.blocks[0].instructions;
    check(instructions.size() == 6,
          "f(x,x=5) instruction count mismatch");

    const AssignInstruction &firstArgument =
        requireAssign(instructions[0], "first argument old-x snapshot");
    const AssignInstruction &assignmentStore =
        requireAssign(instructions[1], "second argument assignment store");
    const AssignInstruction &assignmentResult =
        requireAssign(instructions[2], "second argument assignment result");
    const AssignInstruction &secondArgument =
        requireAssign(instructions[3], "second argument snapshot");
    const CallInstruction &call =
        requireCall(instructions[4], "left-to-right call");
    check(std::holds_alternative<TempRef>(firstArgument.target.storage) &&
              std::holds_alternative<SymbolRef>(firstArgument.source.storage) &&
              std::holds_alternative<SymbolRef>(assignmentStore.target.storage),
          "first argument was not snapshotted before second assignment");
    check(std::holds_alternative<TempRef>(assignmentResult.target.storage) &&
              std::holds_alternative<TempRef>(secondArgument.target.storage) &&
              call.arguments.size() == 2 &&
              call.arguments[0].id ==
                  std::get<TempRef>(firstArgument.target.storage).id &&
              call.arguments[1].id ==
                  std::get<TempRef>(secondArgument.target.storage).id,
          "CALL did not receive ordered snapshot TempRefs");
}

void testNestedCallOrdering()
{
    ExpressionHarness harness(
        "int wrap(int x) { return x; }\n"
        "int add2(int a, int b) { return a + b; }\n"
        "void f(int v) { add2(wrap(wrap(v)), wrap(1)); }\n",
        2, 2);
    const auto &model = *harness.fixture.semantic.model;
    const SymbolId wrapId = *model.declarationSymbol(
        functionAt(*harness.fixture.parsed.translationUnit, 0));
    const SymbolId add2Id = *model.declarationSymbol(
        functionAt(*harness.fixture.parsed.translationUnit, 1));

    LoweredRun run = lowerAndFinalize(
        harness, expressionStatementAt(harness.definition(), 0));
    const auto &instructions = run.function.blocks[0].instructions;
    check(instructions.size() == 10,
          "nested call instruction count mismatch");
    const AssignInstruction &innermostArg =
        requireAssign(instructions[0], "innermost v snapshot");
    const CallInstruction &innerCall =
        requireCall(instructions[1], "inner wrap(v)");
    const AssignInstruction &middleArg =
        requireAssign(instructions[2], "middle wrap argument snapshot");
    const CallInstruction &middleCall =
        requireCall(instructions[3], "middle wrap result");
    const AssignInstruction &outerFirst =
        requireAssign(instructions[4], "outer first snapshot");
    const AssignInstruction &rightInnerArg =
        requireAssign(instructions[5], "right inner constant snapshot");
    const CallInstruction &rightInnerCall =
        requireCall(instructions[6], "right inner wrap");
    const AssignInstruction &outerSecond =
        requireAssign(instructions[7], "outer second snapshot");
    const CallInstruction &outerCall =
        requireCall(instructions[8], "outer add2");

    check(innerCall.targetFunction == wrapId &&
              innerCall.arguments.size() == 1 &&
              innerCall.arguments[0].id ==
                  std::get<TempRef>(innermostArg.target.storage).id &&
              middleCall.targetFunction == wrapId &&
              middleCall.arguments[0].id ==
                  std::get<TempRef>(middleArg.target.storage).id &&
              rightInnerCall.targetFunction == wrapId &&
              rightInnerCall.arguments[0].id ==
                  std::get<TempRef>(rightInnerArg.target.storage).id,
          "nested inner CALL targets or snapshots mismatch");
    check(outerCall.targetFunction == add2Id &&
              outerCall.arguments.size() == 2 &&
              outerCall.arguments[0].id ==
                  std::get<TempRef>(outerFirst.target.storage).id &&
              outerCall.arguments[1].id ==
                  std::get<TempRef>(outerSecond.target.storage).id,
          "outer CALL did not use independently snapshotted nested results");
    check(innerCall.result &&
              std::get<TempRef>(middleArg.source.storage).id ==
                  *innerCall.result &&
              middleCall.result &&
              std::get<TempRef>(outerFirst.source.storage).id ==
                  *middleCall.result,
          "inner CALL results were not snapshotted in evaluation order");
}

void testCallAsBinaryOperandAndDiscarded()
{
    ExpressionHarness harness(
        "int value() { return 1; }\n"
        "void f() { value() + 2; }\n",
        1, 1);
    LoweredRun run = lowerAndFinalize(
        harness, expressionStatementAt(harness.definition(), 0));
    const auto &instructions = run.function.blocks[0].instructions;
    check(instructions.size() == 3,
          "CALL arithmetic operand instruction count mismatch");
    const CallInstruction &call =
        requireCall(instructions[0], "CALL left child");
    const auto *add =
        std::get_if<BinaryInstruction>(&instructions[1]);
    check(call.result && add && add->op == BinaryOp::ADD &&
              std::holds_alternative<TempRef>(add->left.storage) &&
              std::get<TempRef>(add->left.storage).id == *call.result &&
              std::holds_alternative<TacConstant>(add->right.storage),
          "CALL result was not used as stable arithmetic left operand");
}

void testCallErrorsAndExhaustion()
{
    {
        ExpressionHarness harness(
            "int one() { return 1; }\n"
            "void f() { one(); }\n",
            1, 1);
        CallExpression &call = dynamic_cast<CallExpression &>(
            const_cast<Expression &>(
                expressionStatementAt(harness.definition(), 0)));
        ExpressionInfo info =
            harness.fixture.semantic.model->expressionInfo(call);
        info.callTarget.reset();
        harness.fixture.semantic.model->recordExpressionInfo(
            call, std::move(info));
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(call).succeeded && lowerer.failed() &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_CALL_MAPPING_MISMATCH") &&
                  harness.builder.instructionCount(harness.entryBlock) == 0,
              "missing callTarget metadata was not rejected");
    }

    {
        ExpressionHarness harness(
            "int one(int x) { return x; }\n"
            "void f(int i) { one(i); }\n",
            1, 1);
        CallExpression &call = dynamic_cast<CallExpression &>(
            const_cast<Expression &>(
                expressionStatementAt(harness.definition(), 0)));
        call.arguments.push_back(
            std::make_unique<IntegerLiteralExpression>(
                IntegerLiteralValue{1}, span(1700, 130, 1)));
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(call).succeeded && lowerer.failed() &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_CALL_MAPPING_MISMATCH") &&
                  harness.builder.instructionCount(harness.entryBlock) == 0,
              "argument count mismatch was not rejected before lowering");
    }

    {
        ExpressionHarness harness(
            "int one(int x) { return x; }\n"
            "void f(int i) { one(i); }\n",
            1, 1);
        const SymbolId oneId = *harness.fixture.semantic.model
                                    ->declarationSymbol(
                                        functionAt(
                                            *harness.fixture.parsed
                                                 .translationUnit,
                                            0));
        harness.fixture.semantic.model->symbolTable()
            .symbol(oneId).parameterTypes[0] =
            SemanticType::floatType();
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(
                  expressionStatementAt(harness.definition(), 0))
                   .succeeded &&
                  lowerer.failed() &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_CALL_MAPPING_MISMATCH") &&
                  harness.builder.instructionCount(harness.entryBlock) == 0,
              "parameter type mismatch was not rejected");
    }

    {
        const SemanticType invalidTypes[]{
            SemanticType::voidType(),
            SemanticType::errorType()};
        for (const SemanticType invalidType : invalidTypes)
        {
            ExpressionHarness harness(
                "int take(int a, int b) { return a; }\n"
                "void f(int x) { take(x + 1, x); x + 2; }\n",
                1, 1);
            const SymbolId takeId =
                *harness.fixture.semantic.model->declarationSymbol(
                    functionAt(
                        *harness.fixture.parsed.translationUnit, 0));
            harness.fixture.semantic.model->symbolTable()
                .symbol(takeId).parameterTypes[1] = invalidType;

            const Expression &firstExpression =
                expressionStatementAt(harness.definition(), 0);
            const Expression &secondExpression =
                expressionStatementAt(harness.definition(), 1);
            detail::ExpressionLowerer lowerer(
                harness.context, harness.builder, harness.entryBlock);
            detail::LoweredExpression first =
                lowerer.lower(firstExpression);
            check(!first.succeeded && !first.value && lowerer.failed() &&
                      findDiagnostic(
                          harness.context.diagnostics(),
                          "E_TAC_INVALID_SYMBOL_TYPE") &&
                      harness.builder.instructionCount(harness.entryBlock) ==
                          0 &&
                      harness.builder.allocatedTempCount() == 0,
                  "illegal second parameter was not rejected before first argument");

            const std::size_t diagnostics =
                harness.context.diagnostics().size();
            detail::LoweredExpression second =
                lowerer.lower(secondExpression);
            check(!second.succeeded && !second.value && lowerer.failed() &&
                      harness.builder.instructionCount(harness.entryBlock) ==
                          0 &&
                      harness.builder.allocatedTempCount() == 0 &&
                      harness.context.diagnostics().size() == diagnostics,
                  "failed signature precheck allowed later lowering or changes");

            TacGenerationResult result = harness.context.finish();
            check(!result.succeeded() && result.program() == nullptr &&
                      result.takeProgram() == nullptr,
                  "illegal parameter signature published a Program");
        }
    }

    {
        ExpressionHarness harness(
            "int one() { return 1; }\n"
            "void f() { one(); }\n",
            1, 1);
        CallExpression &call = dynamic_cast<CallExpression &>(
            const_cast<Expression &>(
                expressionStatementAt(harness.definition(), 0)));
        ExpressionInfo callInfo =
            harness.fixture.semantic.model->expressionInfo(call);
        callInfo.callTarget = 999999;
        harness.fixture.semantic.model->recordExpressionInfo(
            call, std::move(callInfo));
        ExpressionInfo calleeInfo =
            harness.fixture.semantic.model->expressionInfo(*call.callee);
        calleeInfo.referencedSymbol = 999999;
        harness.fixture.semantic.model->recordExpressionInfo(
            *call.callee, std::move(calleeInfo));
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(call).succeeded &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_SYMBOL_NOT_FOUND") &&
                  harness.builder.instructionCount(harness.entryBlock) == 0,
              "missing call target symbol was not rejected");
    }

    {
        ExpressionHarness harness(
            "int global_value;\n"
            "int one() { return 1; }\n"
            "void f() { one(); }\n",
            2, 1);
        const auto &model = *harness.fixture.semantic.model;
        const SymbolId globalId = *model.declarationSymbol(
            *harness.fixture.parsed.translationUnit->declarations[0]);
        CallExpression &call = dynamic_cast<CallExpression &>(
            const_cast<Expression &>(
                expressionStatementAt(harness.definition(), 0)));
        ExpressionInfo callInfo = model.expressionInfo(call);
        callInfo.callTarget = globalId;
        harness.fixture.semantic.model->recordExpressionInfo(
            call, std::move(callInfo));
        ExpressionInfo calleeInfo =
            model.expressionInfo(*call.callee);
        calleeInfo.referencedSymbol = globalId;
        harness.fixture.semantic.model->recordExpressionInfo(
            *call.callee, std::move(calleeInfo));
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(call).succeeded &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_SYMBOL_KIND_MISMATCH") &&
                  harness.builder.instructionCount(harness.entryBlock) == 0,
              "non-function call target was not rejected");
    }

    {
        ExpressionHarness harness(
            "int one() { return 1; }\n"
            "void f() { one(); }\n",
            1, 1);
        const SymbolId oneId =
            *harness.fixture.semantic.model->declarationSymbol(
                functionAt(
                    *harness.fixture.parsed.translationUnit, 0));
        harness.fixture.semantic.model->symbolTable()
            .symbol(oneId).hasDefinition = false;
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(
                  expressionStatementAt(harness.definition(), 0))
                   .succeeded &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_CALL_MAPPING_MISMATCH") &&
                  harness.builder.instructionCount(harness.entryBlock) == 0,
              "undefined call target was not rejected");
    }

    {
        ExpressionHarness harness(
            "int one(int x) { return x; }\n"
            "void f(int i) { one(i); }\n",
            1, 1);
        const SymbolId oneId = *harness.fixture.semantic.model
                                    ->declarationSymbol(
                                        functionAt(
                                            *harness.fixture.parsed
                                                 .translationUnit,
                                            0));
        harness.fixture.semantic.model->symbolTable()
            .symbol(oneId).type = SemanticType::floatType();
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(
                  expressionStatementAt(harness.definition(), 0))
                   .succeeded &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_CALL_MAPPING_MISMATCH"),
              "return type mismatch was not rejected");
    }

    {
        ExpressionHarness harness(
            "int take(int a, int b) { return a; }\n"
            "void f(int x) { take(x, x = 5); }\n",
            1, 1);
        CallExpression &call = dynamic_cast<CallExpression &>(
            const_cast<Expression &>(
                expressionStatementAt(harness.definition(), 0)));
        call.arguments[0] =
            std::make_unique<IntegerLiteralExpression>(
                IntegerLiteralValue{9}, span(1800, 140, 1));
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(call).succeeded && lowerer.failed() &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_MISSING_EXPRESSION_INFO") &&
                  harness.builder.instructionCount(harness.entryBlock) == 0 &&
                  harness.builder.allocatedTempCount() == 0,
              "failed argument did not stop later arguments and CALL");
    }

    {
        ExpressionHarness harness(
            "int one(int x) { return x; }\n"
            "void f(int i) { one(i); }\n",
            1, 1, std::numeric_limits<TempId>::max());
        const Expression &call =
            expressionStatementAt(harness.definition(), 0);
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        check(!lowerer.lower(call).succeeded && lowerer.failed() &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_TEMP_ID_EXHAUSTED") &&
                  harness.builder.instructionCount(harness.entryBlock) == 1,
              "CALL result Temp exhaustion was not handled safely");
    }
}

void testLogicalAndOrBasic()
{
    struct LogicalCase
    {
        const char *expression;
        bool isAnd;
    };
    const LogicalCase cases[]{
        {"a && b", true},
        {"a || b", false}};

    for (const LogicalCase &testCase : cases)
    {
        std::string source =
            "void f(int a, int b) { " +
            std::string(testCase.expression) + "; }\n";
        ExpressionHarness harness(std::move(source));
        const Expression &expression =
            expressionStatementAt(harness.definition(), 0);
        const auto &binary =
            dynamic_cast<const BinaryExpression &>(expression);
        const auto &model = *harness.fixture.semantic.model;
        const SymbolId leftId =
            *model.expressionInfo(*binary.left).referencedSymbol;
        const SymbolId rightId =
            *model.expressionInfo(*binary.right).referencedSymbol;

        LoweredRun run = lowerAndFinalize(harness, expression);
        validateBasicBlocks(run.function);
        check(run.lowered.value &&
                  run.lowered.value->type == TacType::INT &&
                  std::holds_alternative<TempRef>(
                      run.lowered.value->storage),
              "logical result is not an int TempRef");
        const TempId resultId =
            std::get<TempRef>(run.lowered.value->storage).id;

        const TacBlock &entry =
            requireBlock(run.function, run.function.entryBlock, "entry");
        check(entry.instructions.size() == 2,
              "logical entry block instruction count mismatch");
        const AssignInstruction &defaultAssign =
            requireAssign(entry.instructions[0], "logical default");
        check(std::holds_alternative<TempRef>(
                  defaultAssign.target.storage) &&
                  std::get<TempRef>(defaultAssign.target.storage).id ==
                      resultId &&
                  std::holds_alternative<TacConstant>(
                      defaultAssign.source.storage) &&
                  std::get<IntConstant>(
                      std::get<TacConstant>(
                          defaultAssign.source.storage)).value ==
                      (testCase.isAnd ? 0 : 1),
              "logical default 0/1 was not defined before branch");

        const auto *entryBranch =
            std::get_if<BranchInstruction>(&entry.instructions[1]);
        check(entryBranch &&
                  entryBranch->condition.type == TacType::INT &&
                  std::holds_alternative<SymbolRef>(
                      entryBranch->condition.storage) &&
                  std::get<SymbolRef>(
                      entryBranch->condition.storage).id == leftId,
              "logical left operand branch mismatch");
        const BlockId rhsBlock =
            testCase.isAnd ? entryBranch->trueBlock
                           : entryBranch->falseBlock;
        const BlockId endBlock =
            testCase.isAnd ? entryBranch->falseBlock
                           : entryBranch->trueBlock;
        const TacBlock &rhs =
            requireBlock(run.function, rhsBlock, "logical rhs");
        const auto *rhsBranch = std::get_if<BranchInstruction>(
            &rhs.instructions.back());
        check(rhsBranch &&
                  rhsBranch->condition.type == TacType::INT &&
                  std::holds_alternative<SymbolRef>(
                      rhsBranch->condition.storage) &&
                  std::get<SymbolRef>(
                      rhsBranch->condition.storage).id == rightId,
              "logical RHS branch mismatch");
        const BlockId resultBlock =
            testCase.isAnd ? rhsBranch->trueBlock
                           : rhsBranch->falseBlock;
        check((testCase.isAnd ? rhsBranch->falseBlock
                              : rhsBranch->trueBlock) == endBlock,
              "logical RHS branch does not reach result join");

        const TacBlock &resultBlockValue =
            requireBlock(run.function, resultBlock, "logical result block");
        check(resultBlockValue.instructions.size() == 2,
              "logical result block structure mismatch");
        const AssignInstruction &finalAssign =
            requireAssign(resultBlockValue.instructions[0],
                          "logical final result");
        check(std::holds_alternative<TempRef>(
                  finalAssign.target.storage) &&
                  std::get<TempRef>(finalAssign.target.storage).id ==
                      resultId &&
                  std::get<IntConstant>(
                      std::get<TacConstant>(
                          finalAssign.source.storage)).value ==
                      (testCase.isAnd ? 1 : 0),
              "logical path did not write strict 0/1 result");
        const auto *join =
            std::get_if<JumpInstruction>(
                &resultBlockValue.instructions[1]);
        check(join && join->target == endBlock &&
                  requireBlock(run.function, endBlock, "logical end")
                          .instructions.size() == 1,
              "logical result path did not join at end block");

        for (const TacBlock &block : run.function.blocks)
        {
            for (const TacInstruction &instruction : block.instructions)
                check(!std::holds_alternative<BinaryInstruction>(
                          instruction),
                      "logical operator generated eager BINARY");
        }
    }

    {
        ExpressionHarness harness(
            "void f(float a, char b) { a && b; }\n");
        LoweredRun run = lowerAndFinalize(
            harness, expressionStatementAt(harness.definition(), 0));
        validateBasicBlocks(run.function);
        const TacBlock &entry =
            requireBlock(run.function, run.function.entryBlock,
                         "float/char logical entry");
        const auto &entryBranch =
            std::get<BranchInstruction>(entry.instructions.back());
        check(entryBranch.condition.type == TacType::FLOAT &&
                  std::holds_alternative<SymbolRef>(
                      entryBranch.condition.storage),
              "logical left branch did not accept Float SymbolRef");
        const TacBlock &rhs =
            requireBlock(run.function, entryBranch.trueBlock,
                         "float/char logical rhs");
        const auto &rhsBranch =
            std::get<BranchInstruction>(rhs.instructions.back());
        check(rhsBranch.condition.type == TacType::CHAR &&
                  std::holds_alternative<SymbolRef>(
                      rhsBranch.condition.storage),
              "logical right branch did not accept Char SymbolRef");
    }
}

void testLogicalNestedForms()
{
    struct NestedCase
    {
        const char *expression;
        bool outerAnd;
    };
    const NestedCase cases[]{
        {"a && b && c", true},
        {"a || b || c", false},
        {"a && (b || c)", true},
        {"a || (b && c)", false},
        {"(a && b) || c", false},
        {"(a || b) && c", true}};

    for (const NestedCase &testCase : cases)
    {
        std::string source =
            "void f(int a, int b, int c) { " +
            std::string(testCase.expression) + "; }\n";
        ExpressionHarness harness(std::move(source));
        const Expression &expression =
            expressionStatementAt(harness.definition(), 0);
        const auto &outer =
            dynamic_cast<const BinaryExpression &>(expression);
        check(outer.op == (testCase.outerAnd
                               ? BinaryOperator::LOGICAL_AND
                               : BinaryOperator::LOGICAL_OR),
              "nested logical AST outer operator mismatch");

        LoweredRun run = lowerAndFinalize(harness, expression);
        validateBasicBlocks(run.function);
        check(run.lowered.value &&
                  run.lowered.value->type == TacType::INT,
              "nested logical result type mismatch");
        const TempId resultId =
            std::get<TempRef>(run.lowered.value->storage).id;

        std::size_t defaultAssignments = 0;
        std::size_t finalAssignments = 0;
        for (const TacBlock &block : run.function.blocks)
        {
            for (const TacInstruction &instruction : block.instructions)
            {
                check(!std::holds_alternative<BinaryInstruction>(
                          instruction),
                      "nested logical generated eager BINARY");
                if (const auto *assign =
                        std::get_if<AssignInstruction>(&instruction))
                {
                    if (!std::holds_alternative<TempRef>(
                            assign->target.storage) ||
                        std::get<TempRef>(assign->target.storage).id !=
                            resultId)
                        continue;
                    const auto *constant = std::get_if<IntConstant>(
                        &std::get<TacConstant>(
                            assign->source.storage));
                    check(constant &&
                              (constant->value == 0 ||
                               constant->value == 1),
                          "logical Temp assigned a value other than 0/1");
                    if (constant->value ==
                        (testCase.outerAnd ? 0 : 1))
                        ++defaultAssignments;
                    else
                        ++finalAssignments;
                }
            }
        }
        check(defaultAssignments == 1 && finalAssignments == 1,
              "nested logical default/final assignment mismatch");
    }
}

void testLogicalRhsSideEffectsAndCalls()
{
    {
        ExpressionHarness harness(
            "void f(int a, int b) { a && (b = 1); }\n");
        LoweredRun run = lowerAndFinalize(
            harness, expressionStatementAt(harness.definition(), 0));
        validateBasicBlocks(run.function);
        const TacBlock &entry = run.function.blocks[run.function.entryBlock];
        const auto &entryBranch =
            std::get<BranchInstruction>(entry.instructions.back());
        const BlockId rhsBlock = entryBranch.trueBlock;
        const BlockId endBlock = entryBranch.falseBlock;
        const TacBlock &rhs =
            requireBlock(run.function, rhsBlock, "assignment rhs");
        check(rhs.instructions.size() == 3,
              "logical assignment RHS structure mismatch");
        const AssignInstruction &store =
            requireAssign(rhs.instructions[0], "logical RHS assignment store");
        const AssignInstruction &assignmentResult =
            requireAssign(rhs.instructions[1], "logical RHS assignment result");
        const auto *branch =
            std::get_if<BranchInstruction>(&rhs.instructions[2]);
        check(std::holds_alternative<SymbolRef>(store.target.storage) &&
                  std::holds_alternative<TempRef>(
                      assignmentResult.target.storage) && branch &&
                  std::holds_alternative<TempRef>(
                      branch->condition.storage) &&
                  std::get<TempRef>(branch->condition.storage).id ==
                      std::get<TempRef>(
                          assignmentResult.target.storage).id &&
                  branch->falseBlock == endBlock,
              "logical RHS assignment was not evaluated conditionally");
    }

    {
        ExpressionHarness harness(
            "int value() { return 1; }\n"
            "void f(int a) { a && value(); }\n",
            1, 1);
        LoweredRun run = lowerAndFinalize(
            harness, expressionStatementAt(harness.definition(), 0));
        validateBasicBlocks(run.function);
        const TacBlock &entry = run.function.blocks[run.function.entryBlock];
        const auto &entryBranch =
            std::get<BranchInstruction>(entry.instructions.back());
        const TacBlock &rhs =
            requireBlock(run.function, entryBranch.trueBlock,
                         "call rhs");
        check(rhs.instructions.size() == 2,
              "logical call RHS structure mismatch");
        const CallInstruction &call =
            requireCall(rhs.instructions[0], "logical RHS call");
        const auto *branch =
            std::get_if<BranchInstruction>(&rhs.instructions[1]);
        check(call.result && branch &&
                  std::holds_alternative<TempRef>(
                      branch->condition.storage) &&
                  std::get<TempRef>(branch->condition.storage).id ==
                      *call.result &&
                  branch->falseBlock == entryBranch.falseBlock,
              "logical RHS CALL was not conditional or not used as condition");
        for (const TacInstruction &instruction : entry.instructions)
            check(!std::holds_alternative<CallInstruction>(instruction),
                  "logical RHS CALL leaked into preheader");
    }
}

void testLogicalFailuresAndExhaustion()
{
    {
        ExpressionHarness harness(
            "void f(int a, int b) { a && (b + 1); b + 2; }\n");
        const Expression &firstExpression =
            expressionStatementAt(harness.definition(), 0);
        auto *logical = dynamic_cast<BinaryExpression *>(
            &const_cast<Expression &>(firstExpression));
        check(logical != nullptr, "logical failure fixture is not binary");
        logical->right = std::make_unique<IntegerLiteralExpression>(
            IntegerLiteralValue{7}, span(1900, 150, 1));

        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        detail::LoweredExpression first =
            lowerer.lower(firstExpression);
        check(!first.succeeded && !first.value && lowerer.failed() &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_MISSING_EXPRESSION_INFO") &&
                  harness.builder.instructionCount(harness.entryBlock) == 2 &&
                  harness.builder.allocatedTempCount() == 1,
              "logical RHS failure did not latch expected partial state");
        const std::size_t diagnostics =
            harness.context.diagnostics().size();
        detail::LoweredExpression second = lowerer.lower(
            expressionStatementAt(harness.definition(), 1));
        check(!second.succeeded && lowerer.failed() &&
                  harness.builder.instructionCount(harness.entryBlock) == 2 &&
                  harness.builder.allocatedTempCount() == 1 &&
                  harness.context.diagnostics().size() == diagnostics,
              "failed logical lowering continued generating");
        TacGenerationResult result = harness.context.finish();
        check(!result.succeeded() && result.program() == nullptr &&
                  result.takeProgram() == nullptr,
              "failed logical lowering published partial Program");
    }

    {
        constexpr std::uint64_t exhausted =
            static_cast<std::uint64_t>(
                std::numeric_limits<TempId>::max()) +
            1U;
        ExpressionHarness harness(
            "void f(int a, int b) { a && b; }\n",
            0, 0, exhausted, 0);
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        detail::LoweredExpression lowered = lowerer.lower(
            expressionStatementAt(harness.definition(), 0));
        check(!lowered.succeeded && lowerer.failed() &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_TEMP_ID_EXHAUSTED") &&
                  harness.builder.instructionCount(harness.entryBlock) == 0,
              "logical TempId exhaustion was not handled safely");
    }

    {
        ExpressionHarness harness(
            "void f(int a, int b) { a && b; }\n",
            0, 0, 0, std::numeric_limits<BlockId>::max());
        detail::ExpressionLowerer lowerer(
            harness.context, harness.builder, harness.entryBlock);
        detail::LoweredExpression lowered = lowerer.lower(
            expressionStatementAt(harness.definition(), 0));
        check(!lowered.succeeded && lowerer.failed() &&
                  findDiagnostic(
                      harness.context.diagnostics(),
                      "E_TAC_BLOCK_ID_EXHAUSTED") &&
                  harness.builder.instructionCount(harness.entryBlock) == 1 &&
                  harness.builder.allocatedTempCount() == 1,
              "logical BlockId exhaustion was not handled safely");
    }
}

}

int main()
{
    struct TestCase
    {
        const char *name;
        void (*function)();
    };

    const TestCase tests[]{
        {"constants and identifiers", testConstantsAndIdentifiers},
        {"implicit conversions", testImplicitConversions},
        {"explicit and identity casts", testExplicitAndIdentityCasts},
        {"unary expressions", testUnaryExpressions},
        {"arithmetic and comparison expressions",
         testArithmeticAndComparisonExpressions},
        {"left operand snapshot ordering",
         testLeftOperandSnapshotOrdering},
        {"constant and temp left operands",
         testConstantsAndTempsAreNotResnapshotted},
        {"assignment result stability", testAssignmentResultStability},
        {"assignment with implicit conversion",
         testAssignmentWithImplicitConversion},
        {"INT64_MIN forms", testInt64MinimumForms},
        {"discarded result retention",
         testDiscardedResultsRetainInstructions},
        {"expression errors and phase guards",
         testExpressionErrorsAndPhaseGuards},
        {"failure state latch", testFailureStateLatch},
        {"call arguments and conversions",
         testCallArgumentsAndConversions},
        {"zero-argument and void calls",
         testZeroArgumentAndVoidCalls},
        {"call left-to-right evaluation",
         testCallLeftToRightEvaluation},
        {"nested call ordering", testNestedCallOrdering},
        {"call as binary operand and discarded",
         testCallAsBinaryOperandAndDiscarded},
        {"call errors and exhaustion",
         testCallErrorsAndExhaustion},
        {"logical AND and OR basic",
         testLogicalAndOrBasic},
        {"logical nested forms", testLogicalNestedForms},
        {"logical RHS side effects and calls",
         testLogicalRhsSideEffectsAndCalls},
        {"logical failures and exhaustion",
         testLogicalFailuresAndExhaustion}
    };

    int passed = 0;
    int failed = 0;
    for (const TestCase &test : tests)
    {
        try
        {
            test.function();
            ++passed;
            std::cout << "PASS cfront TAC expression: " << test.name
                      << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront TAC expression: " << test.name
                      << ": " << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, " << passed
              << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
