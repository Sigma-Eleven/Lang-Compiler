#include "cfront/tac_types.hpp"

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

std::uint64_t bitsOf(double value)
{
    return floatConstantFromDouble(value).binary64Bits;
}

void testTacTypes()
{
    check(std::string(tacTypeName(TacType::INT)) == "int" &&
              std::string(tacTypeName(TacType::FLOAT)) == "float" &&
              std::string(tacTypeName(TacType::CHAR)) == "char" &&
              std::string(tacTypeName(TacType::VOID)) == "void",
          "TacType names mismatch");
    const TacType types[]{
        TacType::INT, TacType::FLOAT, TacType::CHAR, TacType::VOID
    };
    for (std::size_t i = 0; i < 4; ++i)
    {
        for (std::size_t j = i + 1; j < 4; ++j)
            check(types[i] != types[j], "TacType values must be distinct");
    }
}

void testConstantsAndBinary64Bits()
{
    const TacConstant integer = IntConstant{-42};
    const TacConstant floating = FloatConstant{0x3ff8000000000000ULL};
    const TacConstant character = CharConstant{255};
    check(std::holds_alternative<IntConstant>(integer) &&
              std::get<IntConstant>(integer).value == -42,
          "integer constant mismatch");
    check(std::holds_alternative<FloatConstant>(floating) &&
              std::get<FloatConstant>(floating).binary64Bits ==
                  0x3ff8000000000000ULL,
          "float constant bits mismatch");
    check(std::holds_alternative<CharConstant>(character) &&
              std::get<CharConstant>(character).value == 255,
          "char constant mismatch");

    const std::uint64_t patterns[]{
        0x0000000000000000ULL, // +0
        0x8000000000000000ULL, // -0
        0x0000000000000001ULL, // smallest positive subnormal
        0x8000000000000001ULL, // smallest negative subnormal
        0x7fefffffffffffffULL, // max finite
        0x7ff0000000000000ULL, // +infinity
        0xfff0000000000000ULL, // -infinity
        0x7ff8000000001234ULL  // quiet NaN with payload
    };
    for (std::uint64_t bits : patterns)
    {
        const FloatConstant direct{bits};
        check(direct.binary64Bits == bits,
              "FloatConstant did not preserve input bits");
        const FloatConstant roundTrip =
            floatConstantFromDouble(floatConstantToDouble(direct));
        check(roundTrip.binary64Bits == bits,
              "FloatConstant memcpy round-trip changed bits");
    }
    check(bitsOf(-0.0) == 0x8000000000000000ULL &&
              bitsOf(std::numeric_limits<double>::denorm_min()) ==
                  0x0000000000000001ULL,
          "double-to-bits helper normalized special value");
}

void testOperandsAndTargets()
{
    static_assert(std::variant_size_v<OperandStorage> == 3);
    static_assert(std::variant_size_v<TargetStorage> == 2);
    static_assert(std::is_same_v<
                  std::variant_alternative_t<0, TargetStorage>, SymbolRef>);
    static_assert(std::is_same_v<
                  std::variant_alternative_t<1, TargetStorage>, TempRef>);

    const TacOperand constant{
        TacType::CHAR, TacConstant{CharConstant{65}}};
    const TacOperand symbol{
        TacType::INT, OperandStorage{SymbolRef{7}}};
    const TacOperand temporary{
        TacType::FLOAT, OperandStorage{TempRef{3}}};
    check(constant.type == TacType::CHAR &&
              std::holds_alternative<TacConstant>(constant.storage) &&
              std::get<TacConstant>(constant.storage).index() == 2,
          "constant operand mismatch");
    check(symbol.type == TacType::INT &&
              std::get<SymbolRef>(symbol.storage).id == 7,
          "symbol operand mismatch");
    check(temporary.type == TacType::FLOAT &&
              std::get<TempRef>(temporary.storage).id == 3,
          "temp operand mismatch");

    const TacTarget symbolTarget{
        TacType::FLOAT, TargetStorage{SymbolRef{11}}};
    const TacTarget tempTarget{
        TacType::INT, TargetStorage{TempRef{4}}};
    check(std::get<SymbolRef>(symbolTarget.storage).id == 11 &&
              symbolTarget.type == TacType::FLOAT &&
              std::get<TempRef>(tempTarget.storage).id == 4 &&
              tempTarget.type == TacType::INT,
          "TAC target mismatch");
}

void testAllInstructionAlternatives()
{
    static_assert(std::variant_size_v<TacInstruction> == 12);
    static_assert(std::is_same_v<
                  decltype(CallInstruction{}.arguments),
                  std::vector<TempRef>>);

    const TacOperand intA{TacType::INT, TacConstant{IntConstant{1}}};
    const TacOperand intB{TacType::INT, OperandStorage{TempRef{9}}};
    const TacOperand cond{TacType::FLOAT, TacConstant{FloatConstant{
        0x7ff8000000000000ULL}}};
    const SourceSpan location = span(12, 2, 3);

    const AssignInstruction assign{
        TacTarget{TacType::INT, TargetStorage{SymbolRef{2}}},
        intA, location};
    const UnaryInstruction unary{
        0, TacType::INT, UnaryOp::NEGATE, intB, location};
    const BinaryInstruction binary{
        1, TacType::INT, BinaryOp::MULTIPLY, intA, intB, location};
    const CompareInstruction compare{
        2, CompareOp::LESS, TacType::INT, intA, intB, location};
    const CastInstruction cast{
        3, TacType::FLOAT, CastKind::INT_TO_FLOAT, intB, location};
    const CallInstruction call{
        4, TacType::INT, 20, {TempRef{3}, TempRef{1}, TempRef{7}}, location};
    const JumpInstruction jump{5, location};
    const BranchInstruction branch{cond, 6, 8, location};
    const ReturnInstruction returned{
        TacOperand{TacType::INT, intB.storage}, location};
    const ArrayZeroInstruction arrayZero{14, location};
    const ArrayLoadInstruction arrayLoad{
        5, TacType::INT, 14, intB, location};
    const ArrayStoreInstruction arrayStore{
        14, intB, intA, location};

    const std::vector<TacInstruction> instructions{
        assign, unary, binary, compare, cast, call, jump, branch, returned,
        arrayZero, arrayLoad, arrayStore
    };
    check(instructions.size() == 12, "instruction vector size mismatch");
    for (std::size_t i = 0; i < 12; ++i)
        check(instructions[i].index() == i,
              "instruction variant alternative mismatch");

    check(std::get<AssignInstruction>(instructions[0]).target.type ==
              TacType::INT &&
              std::get<AssignInstruction>(instructions[0]).source.type ==
                  TacType::INT &&
              std::get<AssignInstruction>(instructions[0]).span.start.byteOffset ==
                  12,
          "ASSIGN fields mismatch");
    check(std::get<UnaryInstruction>(instructions[1]).op ==
              UnaryOp::NEGATE &&
              std::get<UnaryInstruction>(instructions[1]).result == 0,
          "UNARY fields mismatch");
    check(std::get<BinaryInstruction>(instructions[2]).op ==
              BinaryOp::MULTIPLY &&
              std::get<BinaryInstruction>(instructions[2]).result == 1,
          "BINARY fields mismatch");
    check(std::get<CompareInstruction>(instructions[3]).op ==
              CompareOp::LESS &&
              std::get<CompareInstruction>(instructions[3]).result == 2,
          "COMPARE fields mismatch");
    check(std::get<CastInstruction>(instructions[4]).kind ==
              CastKind::INT_TO_FLOAT &&
              castSourceType(CastKind::INT_TO_FLOAT) == TacType::INT &&
              castTargetType(CastKind::INT_TO_FLOAT) == TacType::FLOAT,
          "CAST fields mismatch");

    const CallInstruction &builtCall =
        std::get<CallInstruction>(instructions[5]);
    check(builtCall.result == TempId{4} &&
              builtCall.resultType == TacType::INT &&
              builtCall.targetFunction == 20 &&
              builtCall.arguments.size() == 3 &&
              builtCall.arguments[0].id == 3 &&
              builtCall.arguments[1].id == 1 &&
              builtCall.arguments[2].id == 7,
          "CALL target/result/argument order mismatch");

    check(std::get<JumpInstruction>(instructions[6]).target == 5 &&
              std::get<BranchInstruction>(instructions[7]).trueBlock == 6 &&
              std::get<BranchInstruction>(instructions[7]).falseBlock == 8 &&
              std::get<ReturnInstruction>(instructions[8]).value.has_value(),
          "terminator fields mismatch");

    const ArrayZeroInstruction &builtZero =
        std::get<ArrayZeroInstruction>(instructions[9]);
    const ArrayLoadInstruction &builtLoad =
        std::get<ArrayLoadInstruction>(instructions[10]);
    const ArrayStoreInstruction &builtStore =
        std::get<ArrayStoreInstruction>(instructions[11]);
    check(builtZero.array == 14 &&
              builtLoad.result == 5 &&
              builtLoad.resultType == TacType::INT &&
              builtLoad.array == 14 &&
              builtLoad.index.type == TacType::INT &&
              builtStore.array == 14 &&
              builtStore.index.type == TacType::INT &&
              builtStore.value.type == TacType::INT,
          "array instruction fields mismatch");

    check(!isTerminator(instructions[0]) &&
              !isTerminator(instructions[1]) &&
              !isTerminator(instructions[2]) &&
              !isTerminator(instructions[3]) &&
              !isTerminator(instructions[4]) &&
              !isTerminator(instructions[5]) &&
              isTerminator(instructions[6]) &&
              isTerminator(instructions[7]) &&
              isTerminator(instructions[8]) &&
              !isTerminator(instructions[9]) &&
              !isTerminator(instructions[10]) &&
              !isTerminator(instructions[11]),
          "terminator classification mismatch");
}

void testProgramStructures()
{
    TacSymbolInfo globalSymbol;
    globalSymbol.id = 1;
    globalSymbol.sourceName = "seed";
    globalSymbol.kind = SymbolKind::GLOBAL_VARIABLE;
    globalSymbol.type = TacType::INT;
    globalSymbol.hasDefinition = true;

    TacSymbolInfo functionSymbol;
    functionSymbol.id = 2;
    functionSymbol.sourceName = "main";
    functionSymbol.kind = SymbolKind::FUNCTION;
    functionSymbol.type = TacType::INT;
    functionSymbol.hasDefinition = true;

    TacGlobal global{1, TacConstant{IntConstant{5}}};
    TacSymbolInfo arraySymbol;
    arraySymbol.id = 3;
    arraySymbol.sourceName = "values";
    arraySymbol.kind = SymbolKind::GLOBAL_VARIABLE;
    arraySymbol.type = TacType::INT;
    arraySymbol.arrayLength = 4;
    TacGlobal arrayGlobal{3, ArrayZeroInitializer{}};
    TacFunction function;
    function.symbol = 2;
    function.sourceName = "main";
    function.returnType = TacType::INT;
    function.entryBlock = 0;
    function.tempCount = 1;
    function.blocks.push_back(TacBlock{
        0, {ReturnInstruction{TacOperand{
               TacType::INT, TacConstant{IntConstant{0}}}, span(10, 1, 11)}}});

    TacProgram program;
    program.symbols = {globalSymbol, functionSymbol, arraySymbol};
    program.globals = {global, arrayGlobal};
    program.functions = {function};
    check(program.symbols.size() == 3 &&
              program.globals.size() == 2 &&
              program.functions.size() == 1 &&
              !globalSymbol.arrayLength &&
              arraySymbol.arrayLength == 4U &&
              std::holds_alternative<TacConstant>(
                  global.initializer) &&
              std::holds_alternative<ArrayZeroInitializer>(
                  arrayGlobal.initializer) &&
              program.functions[0].entryBlock == 0 &&
              program.functions[0].tempCount == 1 &&
              program.functions[0].blocks[0].instructions.size() == 1 &&
              isTerminator(program.functions[0].blocks[0].instructions[0]),
          "TacProgram block/function structure mismatch");
}

void testGenerationResultStates()
{
    TacProgram program;
    program.symbols.push_back(TacSymbolInfo{
        1, "main", SymbolKind::FUNCTION, TacType::VOID,
        std::nullopt, {}, true});

    TacGenerationResult success = TacGenerationResult::success(program);
    check(success.succeeded() && static_cast<bool>(success) &&
              success.diagnostics().empty() &&
              success.program() != nullptr &&
              success.program()->symbols.size() == 1,
          "successful TacGenerationResult mismatch");
    std::unique_ptr<TacProgram> taken = success.takeProgram();
    check(taken != nullptr && taken->symbols.size() == 1 &&
              success.program() == nullptr,
          "takeProgram did not transfer ownership");

    DiagnosticList diagnostics{
        Diagnostic{"E_TAC_ID_EXHAUSTED", "ID space exhausted",
                   span(0, 1, 1), DiagnosticSeverity::Error}
    };
    TacGenerationResult failure =
        TacGenerationResult::failure(std::move(diagnostics));
    check(!failure.succeeded() && !static_cast<bool>(failure) &&
              failure.program() == nullptr &&
              failure.takeProgram() == nullptr &&
              failure.diagnostics().size() == 1 &&
              failure.diagnostics()[0].code == "E_TAC_ID_EXHAUSTED" &&
              failure.diagnostics()[0].severity == DiagnosticSeverity::Error,
          "failed TacGenerationResult state mismatch");
}

TacProgram makeResultProgram(
    std::size_t symbolCount, SymbolId firstId,
    const std::string &firstName)
{
    TacProgram program;
    for (std::size_t i = 0; i < symbolCount; ++i)
    {
        TacSymbolInfo symbol;
        symbol.id = firstId + static_cast<SymbolId>(i);
        symbol.sourceName =
            i == 0 ? firstName : firstName + std::to_string(i);
        symbol.kind = SymbolKind::FUNCTION;
        symbol.type = TacType::VOID;
        symbol.hasDefinition = true;
        program.symbols.push_back(std::move(symbol));
    }
    return program;
}

DiagnosticList makeResultDiagnostics(
    const std::string &code, const std::string &message,
    std::size_t offset = 0)
{
    return {
        Diagnostic{code, message, span(offset, 1, offset + 1),
                   DiagnosticSeverity::Error}
    };
}

void requireConsumed(const TacGenerationResult &result,
                     const std::string &label)
{
    check(!result.succeeded() && !static_cast<bool>(result) &&
              result.program() == nullptr,
          label + ": consumed result still reports success/program");
}

void testGenerationResultMoveConstruction()
{
    static_assert(std::is_nothrow_move_constructible_v<TacGenerationResult>);
    static_assert(std::is_nothrow_move_assignable_v<TacGenerationResult>);

    TacGenerationResult successSource = TacGenerationResult::success(
        makeResultProgram(2, 10, "movedSuccess"));
    TacGenerationResult successTarget(std::move(successSource));
    check(successTarget.succeeded() &&
              successTarget.program() != nullptr &&
              successTarget.program()->symbols.size() == 2 &&
              successTarget.program()->symbols[0].id == 10 &&
              successTarget.program()->symbols[0].sourceName ==
                  "movedSuccess",
          "move construction did not transfer success Program");
    requireConsumed(successSource, "move-constructed success source");
    check(successSource.takeProgram() == nullptr,
          "move-constructed source returned a program");

    TacGenerationResult failureSource =
        TacGenerationResult::failure(makeResultDiagnostics(
            "E_TAC_MOVE_FAILURE", "move construction failure", 4));
    TacGenerationResult failureTarget(std::move(failureSource));
    check(!failureTarget.succeeded() &&
              failureTarget.program() == nullptr &&
              failureTarget.diagnostics().size() == 1 &&
              failureTarget.diagnostics()[0].code ==
                  "E_TAC_MOVE_FAILURE" &&
              failureTarget.diagnostics()[0].span.start.byteOffset == 4,
          "move construction did not preserve failure diagnostics");
    requireConsumed(failureSource,
                    "move-constructed failure source");
    check(failureSource.takeProgram() == nullptr,
          "moved failure source returned a program");
}

void testGenerationResultMoveAssignmentAndSelfMove()
{
    TacGenerationResult successTarget = TacGenerationResult::success(
        makeResultProgram(1, 1, "oldTarget"));
    TacGenerationResult successSource = TacGenerationResult::success(
        makeResultProgram(2, 20, "newTarget"));
    successTarget = std::move(successSource);
    check(successTarget.succeeded() &&
              successTarget.program() != nullptr &&
              successTarget.program()->symbols.size() == 2 &&
              successTarget.program()->symbols[0].id == 20 &&
              successTarget.program()->symbols[0].sourceName ==
                  "newTarget",
          "success move assignment did not replace target Program");
    requireConsumed(successSource, "success move-assignment source");
    check(successSource.takeProgram() == nullptr,
          "success move-assignment source returned a program");

    TacGenerationResult assignedFailureTarget =
        TacGenerationResult::success(makeResultProgram(1, 30, "success"));
    TacGenerationResult failureSource =
        TacGenerationResult::failure(makeResultDiagnostics(
            "E_TAC_ASSIGN_FAILURE", "move assignment failure", 9));
    assignedFailureTarget = std::move(failureSource);
    check(!assignedFailureTarget.succeeded() &&
              assignedFailureTarget.program() == nullptr &&
              assignedFailureTarget.diagnostics().size() == 1 &&
              assignedFailureTarget.diagnostics()[0].code ==
                  "E_TAC_ASSIGN_FAILURE",
          "failure move assignment did not replace target state");
    requireConsumed(failureSource, "failure move-assignment source");

    TacGenerationResult self = TacGenerationResult::success(
        makeResultProgram(1, 40, "selfMove"));
    const TacProgram *before = self.program();
    TacGenerationResult &selfReference = self;
    self = std::move(selfReference);
    check(self.succeeded() && self.program() == before &&
              self.program() != nullptr &&
              self.program()->symbols[0].id == 40,
          "self move assignment corrupted valid result");
}

void testGenerationResultTakeAndReassignment()
{
    TacGenerationResult success = TacGenerationResult::success(
        makeResultProgram(2, 50, "taken"));
    std::unique_ptr<TacProgram> first = success.takeProgram();
    check(first != nullptr && first->symbols.size() == 2 &&
              first->symbols[0].id == 50,
          "takeProgram did not return complete Program ownership");
    requireConsumed(success, "successful takeProgram source");
    check(success.takeProgram() == nullptr,
          "second takeProgram returned duplicate ownership");

    TacGenerationResult failure =
        TacGenerationResult::failure(makeResultDiagnostics(
            "E_TAC_STILL_FAILED", "diagnostic retained", 12));
    check(failure.takeProgram() == nullptr &&
              !failure.succeeded() &&
              failure.program() == nullptr &&
              failure.diagnostics().size() == 1 &&
              failure.diagnostics()[0].code == "E_TAC_STILL_FAILED",
          "failure takeProgram lost failure diagnostics");

    TacGenerationResult reusable = TacGenerationResult::success(
        makeResultProgram(1, 60, "consumed"));
    std::unique_ptr<TacProgram> consumedProgram =
        reusable.takeProgram();
    check(consumedProgram != nullptr, "reusable initial take failed");
    requireConsumed(reusable, "reusable consumed state");

    reusable = TacGenerationResult::failure(makeResultDiagnostics(
        "E_TAC_REASSIGNED_FAILURE", "reassigned failure", 15));
    check(!reusable.succeeded() && reusable.program() == nullptr &&
              reusable.diagnostics().size() == 1 &&
              reusable.diagnostics()[0].code ==
                  "E_TAC_REASSIGNED_FAILURE",
          "consumed result could not be reassigned to failure");

    reusable = TacGenerationResult::success(
        makeResultProgram(1, 70, "reassignedSuccess"));
    check(reusable.succeeded() && reusable.program() != nullptr &&
              reusable.program()->symbols[0].id == 70 &&
              reusable.program()->symbols[0].sourceName ==
                  "reassignedSuccess",
          "consumed result could not be reassigned to success");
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
        {"TacType distinctions", testTacTypes},
        {"constants and binary64 bit preservation",
         testConstantsAndBinary64Bits},
        {"Operand and Target distinctions", testOperandsAndTargets},
        {"all instruction variant alternatives",
         testAllInstructionAlternatives},
        {"block, function and program structures", testProgramStructures},
        {"generation result success/failure states",
         testGenerationResultStates},
        {"generation result move construction",
         testGenerationResultMoveConstruction},
        {"generation result move assignment and self move",
         testGenerationResultMoveAssignmentAndSelfMove},
        {"generation result take ownership and reassignment",
         testGenerationResultTakeAndReassignment}
    };

    int passed = 0;
    int failed = 0;
    for (const TestCase &test : tests)
    {
        try
        {
            test.function();
            ++passed;
            std::cout << "PASS cfront TAC types: " << test.name << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront TAC types: " << test.name
                      << ": " << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, " << passed
              << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
