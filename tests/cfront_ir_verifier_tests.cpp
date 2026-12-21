#include "cfront/ir_verifier.hpp"

#include "cfront/parser.hpp"
#include "cfront/semantic_analyzer.hpp"
#include "cfront/tac_generator.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <memory>
#include <optional>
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

TacProgram generateProgram(std::string source)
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

    TacGenerator generator;
    TacGenerationResult generated = generator.generate(
        *parsed.translationUnit, *semantic.model);
    check(generated.succeeded() && generated.program() != nullptr,
          "fixture source failed TAC generation");
    return *generated.program();
}

IrVerificationResult verifyProgram(const TacProgram &program)
{
    IrVerifier verifier;
    return verifier.verify(program);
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

void requireValid(const TacProgram &program, const std::string &label)
{
    IrVerificationResult result = verifyProgram(program);
    if (result.succeeded())
    {
        check(result.diagnostics().empty(),
              label + ": successful result has diagnostics");
        check(result.verifiedProgram() != nullptr,
              label + ": successful result has no Verified program");
        return;
    }

    std::string details;
    for (const Diagnostic &diagnostic : result.diagnostics())
    {
        if (!details.empty())
            details += "; ";
        details += diagnostic.code + ": " + diagnostic.message;
    }
    throw Failure(label + ": valid program was rejected: " + details);
}

void requireInvalid(
    const TacProgram &program, const char *code,
    const std::string &label,
    const std::string &messageFragment = {})
{
    IrVerificationResult result = verifyProgram(program);
    check(!result.succeeded() && !static_cast<bool>(result) &&
              result.verifiedProgram() == nullptr,
          label + ": invalid program was accepted");
    const Diagnostic *diagnostic =
        findDiagnostic(result.diagnostics(), code);
    check(diagnostic != nullptr,
          label + ": missing expected diagnostic " + code);
    check(diagnostic->severity == DiagnosticSeverity::Error,
          label + ": diagnostic severity is not Error");
    if (!messageFragment.empty())
    {
        check(diagnostic->message.find(messageFragment) !=
                  std::string::npos,
              label + ": diagnostic lacks location/context '" +
                  messageFragment + "'");
    }
    check(result.takeVerifiedProgram() == nullptr,
          label + ": failed result exposed a Verified program");
}

void requireSingleInvalid(
    const TacProgram &program, const char *code,
    const std::string &label)
{
    IrVerificationResult result = verifyProgram(program);
    check(!result.succeeded() && !static_cast<bool>(result) &&
              result.verifiedProgram() == nullptr,
          label + ": invalid program was accepted");
    check(result.diagnostics().size() == 1,
          label + ": expected exactly one diagnostic");
    check(result.diagnostics()[0].code == code &&
              result.diagnostics()[0].severity ==
                  DiagnosticSeverity::Error,
          label + ": unexpected diagnostic code");
    check(result.takeVerifiedProgram() == nullptr,
          label + ": failed result exposed a Verified program");
}

std::size_t functionIndexNamed(
    const TacProgram &program, const std::string &name)
{
    for (std::size_t index = 0;
         index < program.functions.size(); ++index)
    {
        if (program.functions[index].sourceName == name)
            return index;
    }
    throw Failure("missing TAC function '" + name + "'");
}

TacFunction &functionNamed(
    TacProgram &program, const std::string &name)
{
    return program.functions[functionIndexNamed(program, name)];
}

const TacSymbolInfo &symbolNamed(
    const TacProgram &program, const std::string &name)
{
    for (const TacSymbolInfo &symbol : program.symbols)
    {
        if (symbol.sourceName == name)
            return symbol;
    }
    throw Failure("missing TAC symbol '" + name + "'");
}

TacSymbolInfo &symbolById(TacProgram &program, SymbolId id)
{
    for (TacSymbolInfo &symbol : program.symbols)
    {
        if (symbol.id == id)
            return symbol;
    }
    throw Failure("missing SymbolId " + std::to_string(id));
}

TacInstruction &instructionAt(
    TacFunction &function, std::size_t blockIndex,
    std::size_t instructionIndex)
{
    return function.blocks.at(blockIndex)
        .instructions.at(instructionIndex);
}

template <typename T>
std::size_t instructionIndexIn(
    const TacBlock &block, std::size_t start = 0)
{
    for (std::size_t index = start;
         index < block.instructions.size(); ++index)
    {
        if (std::holds_alternative<T>(block.instructions[index]))
            return index;
    }
    throw Failure("missing instruction alternative");
}

TacSymbolInfo &symbolNamedMutable(
    TacProgram &program, const std::string &name)
{
    return symbolById(program, symbolNamed(program, name).id);
}

TacProgram makeDiamondProgram(
    bool defineThen, bool defineElse,
    TacType thenType = TacType::INT,
    TacType elseType = TacType::INT)
{
    TacProgram program;
    program.symbols.push_back(
        TacSymbolInfo{
            1, "f", SymbolKind::FUNCTION,
            TacType::INT, std::nullopt,
            {TacType::INT}, true});
    program.symbols.push_back(
        TacSymbolInfo{
            2, "x", SymbolKind::PARAMETER,
            TacType::INT, SymbolId{1}, {}, false});

    TacFunction function;
    function.symbol = 1;
    function.sourceName = "f";
    function.returnType = TacType::INT;
    function.parameters.push_back(
        TacParameter{2, TacType::INT, "x"});
    function.entryBlock = 0;
    function.tempCount = 1;

    TacBlock entry;
    entry.id = 0;
    entry.instructions.push_back(
        BranchInstruction{
            TacOperand{TacType::INT, SymbolRef{2}},
            1, 2, {}});
    function.blocks.push_back(std::move(entry));

    TacBlock thenBlock;
    thenBlock.id = 1;
    if (defineThen)
    {
        thenBlock.instructions.push_back(
            AssignInstruction{
                TacTarget{thenType, TempRef{0}},
                TacOperand{
                    thenType,
                    thenType == TacType::FLOAT
                        ? TacConstant{FloatConstant{0}}
                        : TacConstant{IntConstant{1}}},
                {}});
    }
    thenBlock.instructions.push_back(
        JumpInstruction{3, {}});
    function.blocks.push_back(std::move(thenBlock));

    TacBlock elseBlock;
    elseBlock.id = 2;
    if (defineElse)
    {
        elseBlock.instructions.push_back(
            AssignInstruction{
                TacTarget{elseType, TempRef{0}},
                TacOperand{
                    elseType,
                    elseType == TacType::FLOAT
                        ? TacConstant{FloatConstant{0}}
                        : TacConstant{IntConstant{2}}},
                {}});
    }
    elseBlock.instructions.push_back(
        JumpInstruction{3, {}});
    function.blocks.push_back(std::move(elseBlock));

    TacBlock exitBlock;
    exitBlock.id = 3;
    exitBlock.instructions.push_back(
        ReturnInstruction{
            TacOperand{TacType::INT, TempRef{0}}, {}});
    function.blocks.push_back(std::move(exitBlock));
    program.functions.push_back(std::move(function));
    return program;
}

TacProgram makeStraightLineProgram()
{
    TacProgram program;
    program.symbols.push_back(
        TacSymbolInfo{
            1, "f", SymbolKind::FUNCTION,
            TacType::INT, std::nullopt, {}, true});

    TacFunction function;
    function.symbol = 1;
    function.sourceName = "f";
    function.returnType = TacType::INT;
    function.entryBlock = 0;
    function.tempCount = 1;

    TacBlock entry;
    entry.id = 0;
    entry.instructions.push_back(
        AssignInstruction{
            TacTarget{TacType::INT, TempRef{0}},
            TacOperand{TacType::INT, TacConstant{IntConstant{7}}},
            {}});
    entry.instructions.push_back(
        ReturnInstruction{
            TacOperand{TacType::INT, TempRef{0}}, {}});
    function.blocks.push_back(std::move(entry));
    program.functions.push_back(std::move(function));
    return program;
}

void testGeneratedProgramsAreValid()
{
    const std::vector<std::string> sources{
        "int main() { int a = 1; float b = 2.5; char c = 'A';"
        " a = (int)b; b = a + c; return -a + (c > 'B'); }",
        "int bump(int x) { return x + 1; }\n"
        "int combine(int a, int b) { return a + b; }\n"
        "int main() { return combine(bump(1), bump(2)); }",
        "int id(int x) { return x; }\n"
        "void sink(int x) {}\n"
        "int main(int a, int b, int c) {\n"
        "  sink(id(a));\n"
        "  if (a && (b || c)) return 1;\n"
        "  while (a && b) { a = 0; }\n"
        "  return 0;\n"
        "}",
        "int loop(int n) {\n"
        "  int s = 0;\n"
        "  for (int i = 0; i < n; i = i + 1) {\n"
        "    if (i == 1) continue;\n"
        "    if (i == 2) break;\n"
        "    s = s + i;\n"
        "  }\n"
        "  while (s > 0) { s = s - 1; if (s == 1) break; }\n"
        "  do { n = n - 1; if (n < 0) continue; } while (n > 0);\n"
        "  return s;\n"
        "}",
        "int gi = 5; float gf = 1.5; char gc = 'A';\n"
        "int read_global() { return gi + (int)gf + (int)gc; }",
        "void flow(int x) {\n"
        "  while (x) { if (x) break; else continue; }\n"
        "  do { x = x - 1; } while (x);\n"
        "  for (; x && 1; x = x - 1) { if (x) continue; }\n"
        "}",
        "int nested(int outer, int inner) {\n"
        "  while (outer) {\n"
        "    for (; inner; inner = inner - 1) {\n"
        "      if (outer) break; else continue;\n"
        "    }\n"
        "    outer = outer - 1;\n"
        "  }\n"
        "  return 0;\n"
        "}",
        "void forever() { for (;;) { break; } }\n",
        "void no_break() { for (;;) {} }\n"
    };

    for (std::size_t index = 0; index < sources.size(); ++index)
    {
        TacProgram program = generateProgram(sources[index]);
        requireValid(
            program,
            "generated program " + std::to_string(index));
    }
}

void testResultOwnershipAndApi()
{
    static_assert(
        !std::is_default_constructible<VerifiedTacProgram>::value,
        "VerifiedTacProgram must not be default constructible");
    static_assert(
        !std::is_constructible<
            VerifiedTacProgram, TacProgram>::value,
        "VerifiedTacProgram must not be publicly forgeable");
    static_assert(
        std::is_same<
            decltype(std::declval<CallInstruction>().arguments),
            std::vector<TempRef>>::value,
        "CALL arguments must remain TempRef-only");

    TacProgram original = generateProgram(
        "int f(int x) { return x + 1; }\n");
    TacProgram snapshot = original;

    IrVerificationResult result = verifyProgram(original);
    check(result.succeeded() && result.verifiedProgram() != nullptr,
          "ownership fixture verification failed");
    check(original.symbols.size() == snapshot.symbols.size() &&
              original.functions.size() == snapshot.functions.size() &&
              original.functions[0].blocks.size() ==
                  snapshot.functions[0].blocks.size(),
          "verification modified input TacProgram");

    std::unique_ptr<VerifiedTacProgram> verified =
        result.takeVerifiedProgram();
    check(verified != nullptr &&
              verified->program().functions.size() == 1,
          "takeVerifiedProgram did not return ownership");

    IrVerificationResult originalCopyResult = verifyProgram(original);
    check(originalCopyResult.succeeded() &&
              originalCopyResult.verifiedProgram() != nullptr,
          "owned verifier copy modified input");
}

void testSymbolAndProgramNegatives()
{
    {
        TacProgram program = generateProgram(
            "int g; int f() { return g; }\n");
        program.symbols[1].id = program.symbols[0].id;
        requireInvalid(
            program, "E_IR_DUPLICATE_SYMBOL_ID",
            "duplicate SymbolId");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { return x; }\n");
        TacFunction &function = functionNamed(program, "f");
        auto *returned = std::get_if<ReturnInstruction>(
            &function.blocks[0].instructions.back());
        check(returned && returned->value &&
                  std::holds_alternative<SymbolRef>(
                      returned->value->storage),
              "unknown symbol fixture is not return x");
        std::get<SymbolRef>(returned->value->storage).id = 9999;
        requireInvalid(
            program, "E_IR_UNKNOWN_SYMBOL",
            "unknown SymbolRef");
    }
    {
        TacProgram program = generateProgram(
            "int a(int x) { return x; }\n"
            "int b() { return a(1); }\n");
        const SymbolId parameter =
            symbolNamed(program, "x").id;
        TacFunction &b = functionNamed(program, "b");
        bool replaced = false;
        for (TacInstruction &instruction :
             b.blocks[0].instructions)
        {
            if (auto *assign =
                    std::get_if<AssignInstruction>(&instruction))
            {
                if (std::holds_alternative<TempRef>(
                        assign->target.storage))
                {
                    assign->source = TacOperand{
                        TacType::INT, SymbolRef{parameter}};
                    replaced = true;
                    break;
                }
            }
        }
        check(replaced,
              "cross-function fixture has no snapshot assignment");
        requireInvalid(
            program, "E_IR_CROSS_FUNCTION_SYMBOL",
            "cross-function SymbolRef", "function 'b'");
    }
    {
        TacProgram program = generateProgram(
            "int g;\n");
        std::get<IntConstant>(
            std::get<TacConstant>(
                program.globals[0].initializer)).value = 1;
        program.globals[0].initializer =
            TacConstant{FloatConstant{0}};
        requireInvalid(
            program, "E_IR_GLOBAL_INITIALIZER_TYPE",
            "global initializer type");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { return x; }\n");
        program.functions[0].parameters[0].type = TacType::FLOAT;
        requireInvalid(
            program, "E_IR_PARAMETER_MISMATCH",
            "parameter metadata mismatch", "function 'f'");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { return x; }\n");
        program.functions[0].entryBlock = 99;
        requireInvalid(
            program, "E_IR_INVALID_ENTRY_BLOCK",
            "invalid entry block");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { return x; }\n");
        program.functions[0].sourceName = "renamed";
        requireInvalid(
            program, "E_IR_FUNCTION_SYMBOL_MISMATCH",
            "function sourceName mismatch");
    }
    {
        TacProgram program = generateProgram(
            "void f() {}\n");
        program.functions.push_back(program.functions[0]);
        requireInvalid(
            program, "E_IR_DUPLICATE_FUNCTION_DEFINITION",
            "duplicate TacFunction definition");
    }
}

void testInstructionTypeNegatives()
{
    {
        TacProgram program = generateProgram(
            "int f(int x) { x = x; return x; }\n");
        TacFunction &function = functionNamed(program, "f");
        auto *assign = std::get_if<AssignInstruction>(
            &function.blocks[0].instructions[0]);
        check(assign != nullptr, "assign fixture missing");
        assign->source.type = TacType::FLOAT;
        requireInvalid(
            program, "E_IR_SYMBOL_TYPE_MISMATCH",
            "assign source symbol type mismatch",
            "block index 0");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { return -x; }\n");
        TacFunction &function = functionNamed(program, "f");
        auto *unary = std::get_if<UnaryInstruction>(
            &function.blocks[0].instructions[0]);
        check(unary != nullptr, "unary fixture missing");
        unary->operand.type = TacType::CHAR;
        unary->operand.storage = SymbolRef{
            function.parameters[0].symbol};
        requireInvalid(
            program, "E_IR_INVALID_UNARY",
            "invalid unary operand type");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { return x + 1; }\n");
        TacFunction &function = functionNamed(program, "f");
        auto *binary = std::get_if<BinaryInstruction>(
            &function.blocks[0].instructions[1]);
        check(binary != nullptr, "binary fixture missing");
        binary->op = BinaryOp::MODULO;
        binary->resultType = TacType::FLOAT;
        binary->left.type = TacType::FLOAT;
        binary->right.type = TacType::FLOAT;
        requireInvalid(
            program, "E_IR_INVALID_BINARY",
            "floating modulo");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { return x < 2; }\n");
        TacFunction &function = functionNamed(program, "f");
        auto *compare = std::get_if<CompareInstruction>(
            &function.blocks[0].instructions[1]);
        check(compare != nullptr, "compare fixture missing");
        compare->operandType = TacType::CHAR;
        requireInvalid(
            program, "E_IR_INVALID_COMPARE",
            "invalid compare common type");
    }
    {
        TacProgram program = generateProgram(
            "int f(float x) { return (int)x; }\n");
        TacFunction &function = functionNamed(program, "f");
        auto *cast = std::get_if<CastInstruction>(
            &function.blocks[0].instructions[0]);
        check(cast != nullptr, "cast fixture missing");
        cast->kind = CastKind::CHAR_TO_INT;
        requireInvalid(
            program, "E_IR_INVALID_CAST",
            "illegal CastKind/type pair");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { if (x) return 1; return 0; }\n");
        TacFunction &function = functionNamed(program, "f");
        auto *branch = std::get_if<BranchInstruction>(
            &function.blocks[0].instructions.back());
        check(branch != nullptr, "branch fixture missing");
        branch->condition.type = TacType::VOID;
        requireInvalid(
            program, "E_IR_INVALID_BRANCH",
            "void branch condition");
    }
    {
        TacProgram program = generateProgram(
            "void f() { return; }\n");
        TacFunction &function = functionNamed(program, "f");
        auto &returned =
            std::get<ReturnInstruction>(
                function.blocks[0].instructions.back());
        returned.value =
            TacOperand{TacType::INT, TacConstant{IntConstant{0}}};
        requireInvalid(
            program, "E_IR_INVALID_RETURN",
            "void RETURN with value");
    }
    {
        TacProgram program = generateProgram(
            "int f() { return 0; }\n");
        TacFunction &function = functionNamed(program, "f");
        auto &returned =
            std::get<ReturnInstruction>(
                function.blocks[0].instructions.back());
        returned.value.reset();
        requireInvalid(
            program, "E_IR_INVALID_RETURN",
            "non-void RETURN without value");
    }
}

void testCfgAndBlockNegatives()
{
    {
        TacProgram program = makeStraightLineProgram();
        program.functions[0].blocks[0].instructions.back() =
            JumpInstruction{99, {}};
        requireInvalid(
            program, "E_IR_INVALID_BLOCK_TARGET",
            "missing JUMP target", "block index 0");
    }
    {
        TacProgram program = generateProgram(
            "void f(int x) { if (x) x = 1; }\n");
        TacFunction &function = functionNamed(program, "f");
        auto *branch = std::get_if<BranchInstruction>(
            &function.blocks[0].instructions.back());
        check(branch != nullptr, "branch target fixture missing");
        branch->trueBlock = 77;
        requireInvalid(
            program, "E_IR_INVALID_BLOCK_TARGET",
            "missing BRANCH target");
    }
    {
        TacProgram program = generateProgram(
            "void f(int x) { x = 1; }\n");
        TacFunction &function = functionNamed(program, "f");
        function.blocks[0].instructions.back() =
            AssignInstruction{
                TacTarget{TacType::INT, SymbolRef{
                    function.parameters[0].symbol}},
                TacOperand{
                    TacType::INT,
                    TacConstant{IntConstant{1}}},
                {}};
        requireInvalid(
            program, "E_IR_MISSING_TERMINATOR",
            "missing terminator");
    }
    {
        TacProgram program = generateProgram(
            "int f() { return 0; }\n");
        TacFunction &function = functionNamed(program, "f");
        function.blocks[0].instructions.push_back(
            JumpInstruction{0, {}});
        requireInvalid(
            program, "E_IR_MULTIPLE_TERMINATORS",
            "multiple terminators");
    }
    {
        TacProgram program = generateProgram(
            "int f() { return 0; }\n");
        TacFunction &function = functionNamed(program, "f");
        function.blocks[0].instructions.push_back(
            AssignInstruction{
                TacTarget{TacType::INT, TempRef{0}},
                TacOperand{
                    TacType::INT,
                    TacConstant{IntConstant{1}}},
                {}});
        requireInvalid(
            program, "E_IR_TERMINATOR_NOT_LAST",
            "terminator not last");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { if (x) return 1; return 0; }\n");
        TacFunction &function = functionNamed(program, "f");
        function.blocks[1].id = function.blocks[0].id;
        requireInvalid(
            program, "E_IR_DUPLICATE_BLOCK_ID",
            "duplicate BlockId");
    }
    {
        TacProgram program = generateProgram(
            "int f() { return 0; }\n");
        functionNamed(program, "f").blocks[0].instructions.clear();
        requireInvalid(
            program, "E_IR_EMPTY_BLOCK",
            "empty block");
    }
    {
        TacProgram program = generateProgram(
            "int f() { return 0; }\n");
        functionNamed(program, "f").blocks.clear();
        requireInvalid(
            program, "E_IR_EMPTY_FUNCTION",
            "function without blocks");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { if (x) return 1; return 0; }\n");
        functionNamed(program, "f").blocks[1].id = 7;
        requireInvalid(
            program, "E_IR_INVALID_BLOCK_ID",
            "non-dense BlockId");
    }
    {
        TacProgram program = generateProgram(
            "int f(int x) { if (x) return 1; return 0; }\n");
        TacFunction &function = functionNamed(program, "f");
        function.blocks[1].instructions.back() =
            JumpInstruction{0, {}};
        requireInvalid(
            program, "E_IR_ENTRY_HAS_PREDECESSOR",
            "entry block predecessor");
    }
}

void testTempMustAssignment()
{
    requireValid(
        makeStraightLineProgram(),
        "simple straight-line must-assignment");
    requireValid(
        makeDiamondProgram(true, true),
        "diamond both predecessors define temp");
    requireInvalid(
        makeDiamondProgram(true, false),
        "E_IR_TEMP_USED_BEFORE_DEFINITION",
        "diamond missing predecessor definition");
    requireInvalid(
        makeDiamondProgram(true, true,
                           TacType::INT, TacType::FLOAT),
        "E_IR_TEMP_TYPE_MISMATCH",
        "conflicting temp definition types");

    {
        TacProgram program = makeStraightLineProgram();
        program.functions[0].blocks[0].instructions[1] =
            ReturnInstruction{
                TacOperand{TacType::INT, TempRef{0}}, {}};
        program.functions[0].blocks[0].instructions[0] =
            JumpInstruction{0, {}};
        TacBlock second;
        second.id = 1;
        second.instructions.push_back(
            ReturnInstruction{
                TacOperand{TacType::INT, TempRef{0}}, {}});
        program.functions[0].blocks[0].instructions[0] =
            JumpInstruction{1, {}};
        program.functions[0].blocks.push_back(std::move(second));
        program.functions[0].tempCount = 1;
        requireInvalid(
            program, "E_IR_TEMP_TYPE_MISMATCH",
            "temp used without any definition");
    }

    {
        TacProgram program = makeStraightLineProgram();
        program.functions[0].blocks[0].instructions[1] =
            ReturnInstruction{
                TacOperand{TacType::INT, TempRef{1}}, {}};
        requireInvalid(
            program, "E_IR_TEMP_OUT_OF_RANGE",
            "TempId out of range");
    }
    {
        TacProgram program = makeStraightLineProgram();
        program.functions[0].tempCount = 2;
        requireInvalid(
            program, "E_IR_TEMP_DEFINITION_MISSING",
            "dense tempCount coverage");
    }
}

void testLoopFixedPoint()
{
    TacProgram valid;
    valid.symbols.push_back(
        TacSymbolInfo{
            1, "loop", SymbolKind::FUNCTION,
            TacType::INT, std::nullopt,
            {TacType::INT}, true});
    valid.symbols.push_back(
        TacSymbolInfo{
            2, "x", SymbolKind::PARAMETER,
            TacType::INT, SymbolId{1}, {}, false});
    TacFunction function;
    function.symbol = 1;
    function.sourceName = "loop";
    function.returnType = TacType::INT;
    function.parameters.push_back(
        TacParameter{2, TacType::INT, "x"});
    function.entryBlock = 0;
    function.tempCount = 1;

    TacBlock entry;
    entry.id = 0;
    entry.instructions.push_back(
        AssignInstruction{
            TacTarget{TacType::INT, TempRef{0}},
            TacOperand{TacType::INT, TacConstant{IntConstant{0}}},
            {}});
    entry.instructions.push_back(JumpInstruction{1, {}});
    function.blocks.push_back(std::move(entry));

    TacBlock condition;
    condition.id = 1;
    condition.instructions.push_back(
        BranchInstruction{
            TacOperand{TacType::INT, SymbolRef{2}},
            2, 3, {}});
    function.blocks.push_back(std::move(condition));

    TacBlock body;
    body.id = 2;
    body.instructions.push_back(
        AssignInstruction{
            TacTarget{TacType::INT, TempRef{0}},
            TacOperand{TacType::INT, TacConstant{IntConstant{1}}},
            {}});
    body.instructions.push_back(JumpInstruction{1, {}});
    function.blocks.push_back(std::move(body));

    TacBlock exit;
    exit.id = 3;
    exit.instructions.push_back(
        ReturnInstruction{
            TacOperand{TacType::INT, TempRef{0}}, {}});
    function.blocks.push_back(std::move(exit));
    valid.functions.push_back(function);
    requireValid(valid, "loop must-assignment fixed point");

    TacProgram invalid = valid;
    invalid.functions[0].blocks[0].instructions.erase(
        invalid.functions[0].blocks[0].instructions.begin());
    invalid.functions[0].blocks[0].instructions[0] =
        JumpInstruction{1, {}};
    requireInvalid(
        invalid, "E_IR_TEMP_USED_BEFORE_DEFINITION",
        "loop exit path without temp definition");
}

void testUnreachableBlocks()
{
    {
        TacProgram program = makeStraightLineProgram();
        TacBlock unreachable;
        unreachable.id = 1;
        unreachable.instructions.push_back(
            ReturnInstruction{
                TacOperand{TacType::INT, TacConstant{IntConstant{0}}},
                {}});
        program.functions[0].blocks.push_back(
            std::move(unreachable));
        requireValid(
            program,
            "valid unreachable block is accepted");
    }
    {
        TacProgram program = makeDiamondProgram(true, true);
        TacBlock unreachable;
        unreachable.id = 4;
        unreachable.instructions.push_back(
            AssignInstruction{
                TacTarget{TacType::INT, TempRef{0}},
                TacOperand{TacType::INT, TacConstant{IntConstant{3}}},
                {}});
        unreachable.instructions.push_back(JumpInstruction{3, {}});
        program.functions[0].blocks.push_back(
            std::move(unreachable));
        requireValid(
            program,
            "unreachable predecessor must not pollute intersection");
    }
    {
        TacProgram program = makeDiamondProgram(false, true);
        TacBlock unreachable;
        unreachable.id = 4;
        unreachable.instructions.push_back(
            AssignInstruction{
                TacTarget{TacType::INT, TempRef{0}},
                TacOperand{TacType::INT, TacConstant{IntConstant{3}}},
                {}});
        unreachable.instructions.push_back(JumpInstruction{3, {}});
        program.functions[0].blocks.push_back(
            std::move(unreachable));
        requireInvalid(
            program, "E_IR_TEMP_USED_BEFORE_DEFINITION",
            "unreachable definition must not satisfy reachable path");
    }
    {
        TacProgram program = makeStraightLineProgram();
        TacBlock unreachable;
        unreachable.id = 1;
        unreachable.instructions.push_back(
            ReturnInstruction{
                TacOperand{TacType::INT, TempRef{0}}, {}});
        program.functions[0].blocks.push_back(
            std::move(unreachable));
        requireValid(
            program,
            "unreachable block temp use is exempt from must-analysis");
    }
    {
        TacProgram program = makeStraightLineProgram();
        TacBlock unreachable;
        unreachable.id = 1;
        unreachable.instructions.push_back(
            ReturnInstruction{
                TacOperand{TacType::FLOAT, TempRef{0}}, {}});
        program.functions[0].blocks.push_back(
            std::move(unreachable));
        requireInvalid(
            program, "E_IR_INVALID_RETURN",
            "unreachable block still checks schema/type");
    }
    {
        TacProgram program = makeStraightLineProgram();
        program.functions[0].blocks[0].instructions[
            program.functions[0].blocks[0].instructions.size() - 1] =
            ReturnInstruction{
                TacOperand{
                    TacType::INT,
                    TacConstant{IntConstant{7}}},
                {}};
        TacBlock unusedUse;
        unusedUse.id = 1;
        unusedUse.instructions.push_back(
            ReturnInstruction{
                TacOperand{TacType::INT, TempRef{0}}, {}});
        program.functions[0].blocks.push_back(std::move(unusedUse));
        TacBlock unusedDefinition;
        unusedDefinition.id = 2;
        unusedDefinition.instructions.push_back(
            AssignInstruction{
                TacTarget{TacType::INT, TempRef{0}},
                TacOperand{TacType::INT, TacConstant{IntConstant{1}}},
                {}});
        unusedDefinition.instructions.push_back(
            JumpInstruction{1, {}});
        program.functions[0].blocks.push_back(
            std::move(unusedDefinition));
        requireValid(
            program,
            "unreachable block use is exempt even without reachable definition");
    }
}

void testCallAndSnapshotNegatives()
{
    {
        TacProgram program = generateProgram(
            "int g(int x) { return x; }\n"
            "int f() { return g(1); }\n");
        TacFunction &function = functionNamed(program, "f");
        for (TacInstruction &instruction :
             function.blocks[0].instructions)
        {
            if (auto *call =
                    std::get_if<CallInstruction>(&instruction))
                call->targetFunction = 9999;
        }
        requireInvalid(
            program, "E_IR_INVALID_CALL_TARGET",
            "invalid CALL target");
    }
    {
        TacProgram program = generateProgram(
            "int g(int x, int y) { return x + y; }\n"
            "int f() { return g(1, 2); }\n");
        TacFunction &function = functionNamed(program, "f");
        for (TacInstruction &instruction :
             function.blocks[0].instructions)
        {
            if (auto *call =
                    std::get_if<CallInstruction>(&instruction))
                call->arguments.pop_back();
        }
        requireInvalid(
            program, "E_IR_CALL_ARGUMENT_COUNT",
            "CALL argument count");
    }
    {
        TacProgram program = generateProgram(
            "int g(int x, float y) { return x; }\n"
            "int f() { return g(1, 2.0); }\n");
        TacFunction &function = functionNamed(program, "f");
        for (TacInstruction &instruction :
             function.blocks[0].instructions)
        {
            if (auto *call =
                    std::get_if<CallInstruction>(&instruction))
                std::swap(call->arguments[0], call->arguments[1]);
        }
        requireInvalid(
            program, "E_IR_CALL_ARGUMENT_TYPE",
            "CALL argument type/order");
    }
    {
        TacProgram program = generateProgram(
            "void g() {}\n"
            "void f() { g(); }\n");
        TacFunction &function = functionNamed(program, "f");
        for (TacInstruction &instruction :
             function.blocks[0].instructions)
        {
            if (auto *call =
                    std::get_if<CallInstruction>(&instruction))
                call->result = 0;
        }
        requireInvalid(
            program, "E_IR_CALL_RESULT_UNEXPECTED",
            "void CALL with result");
    }
    {
        TacProgram program = generateProgram(
            "int g() { return 1; }\n"
            "int f() { return g(); }\n");
        TacFunction &function = functionNamed(program, "f");
        for (TacInstruction &instruction :
             function.blocks[0].instructions)
        {
            if (auto *call =
                    std::get_if<CallInstruction>(&instruction))
                call->result.reset();
        }
        requireInvalid(
            program, "E_IR_CALL_RESULT_MISSING",
            "non-void CALL without result");
    }
    {
        TacProgram program = generateProgram(
            "int g(int x, int y) { return x + y; }\n"
            "int f() { return g(1, 2); }\n");
        TacFunction &function = functionNamed(program, "f");
        for (TacInstruction &instruction :
             function.blocks[0].instructions)
        {
            if (auto *call =
                    std::get_if<CallInstruction>(&instruction))
                call->arguments[1] = call->arguments[0];
        }
        requireInvalid(
            program, "E_IR_CALL_ARGUMENT_REUSED",
            "snapshot reused by two arguments");
        requireInvalid(
            program, "E_IR_CALL_SNAPSHOT_REUSED",
            "snapshot consumed more than once");
    }
    {
        TacProgram program = generateProgram(
            "int g(int x) { return x; }\n"
            "int f() { return g(1); }\n");
        TacFunction &function = functionNamed(program, "f");
        const CallInstruction *call = nullptr;
        AssignInstruction snapshot{};
        std::size_t callIndex = 0;
        for (std::size_t index = 0;
             index < function.blocks[0].instructions.size(); ++index)
        {
            const TacInstruction &instruction =
                function.blocks[0].instructions[index];
            if (const auto *found =
                    std::get_if<CallInstruction>(&instruction))
            {
                call = found;
                callIndex = index;
            }
            if (const auto *found =
                    std::get_if<AssignInstruction>(&instruction))
                snapshot = *found;
        }
        check(call != nullptr && callIndex > 0 &&
                  std::holds_alternative<TempRef>(
                      snapshot.target.storage),
              "snapshot uniqueness fixture is malformed");
        function.blocks[0].instructions.insert(
            function.blocks[0].instructions.begin() +
                static_cast<std::ptrdiff_t>(callIndex),
            snapshot);
        requireInvalid(
            program,
            "E_IR_CALL_SNAPSHOT_MULTIPLE_DEFINITIONS",
            "snapshot with multiple definitions");
    }
    {
        TacProgram program = generateProgram(
            "int g(int x) { return x; }\n"
            "int f() { return g(1); }\n");
        TacFunction &function = functionNamed(program, "f");
        std::size_t callIndex = 0;
        for (std::size_t index = 0;
             index < function.blocks[0].instructions.size(); ++index)
        {
            if (std::holds_alternative<CallInstruction>(
                    function.blocks[0].instructions[index]))
            {
                callIndex = index;
                break;
            }
        }
        check(callIndex > 0,
              "snapshot ordering fixture lacks snapshot");
        std::swap(
            function.blocks[0].instructions[callIndex - 1],
            function.blocks[0].instructions[callIndex]);
        requireInvalid(
            program, "E_IR_CALL_SNAPSHOT_NOT_DEFINED_BEFORE",
            "snapshot defined after CALL");
    }
    {
        TacProgram program = generateProgram(
            "int g(int x) { return x; }\n"
            "int f() { return g(1); }\n");
        TacFunction &function = functionNamed(program, "f");
        std::size_t snapshotIndex = 0;
        for (std::size_t index = 0;
             index < function.blocks[0].instructions.size(); ++index)
        {
            if (std::holds_alternative<AssignInstruction>(
                    function.blocks[0].instructions[index]))
            {
                snapshotIndex = index;
                break;
            }
        }
        AssignInstruction &snapshot =
            std::get<AssignInstruction>(
                function.blocks[0].instructions[snapshotIndex]);
        const TempId id =
            std::get<TempRef>(snapshot.target.storage).id;
        function.blocks[0].instructions[snapshotIndex] =
            UnaryInstruction{
                id, TacType::INT, UnaryOp::NEGATE,
                TacOperand{
                    TacType::INT,
                    TacConstant{IntConstant{1}}},
                {}};
        requireInvalid(
            program, "E_IR_CALL_SNAPSHOT_NOT_ASSIGN",
            "CALL argument defined by non-ASSIGN");
    }
    {
        TacProgram program = generateProgram(
            "int g(int x) { return x; }\n"
            "int f(int x) { if (x) { x = 1; } return g(1); }\n");
        TacFunction &function = functionNamed(program, "f");
        std::size_t joinBlock = 0;
        std::size_t callIndex = 0;
        TempId argumentTemp = 0;
        for (std::size_t blockIndex = 0;
             blockIndex < function.blocks.size(); ++blockIndex)
        {
            const TacBlock &block = function.blocks[blockIndex];
            for (std::size_t instructionIndex = 0;
                 instructionIndex < block.instructions.size();
                 ++instructionIndex)
            {
                if (const auto *call =
                        std::get_if<CallInstruction>(
                            &block.instructions[instructionIndex]))
                {
                    joinBlock = blockIndex;
                    callIndex = instructionIndex;
                    argumentTemp = call->arguments[0].id;
                }
            }
        }
        check(joinBlock != 0 && callIndex > 0,
              "conditional snapshot fixture has no call in join");
        std::size_t snapshotBlock = 0;
        std::size_t snapshotIndex = 0;
        bool foundSnapshot = false;
        for (std::size_t blockIndex = 0;
             blockIndex < function.blocks.size(); ++blockIndex)
        {
            for (std::size_t instructionIndex = 0;
                 instructionIndex <
                     function.blocks[blockIndex].instructions.size();
                 ++instructionIndex)
            {
                const auto *assign =
                    std::get_if<AssignInstruction>(
                        &function.blocks[blockIndex]
                             .instructions[instructionIndex]);
                if (assign == nullptr)
                    continue;
                const auto *target =
                    std::get_if<TempRef>(&assign->target.storage);
                if (target != nullptr &&
                    target->id == argumentTemp)
                {
                    snapshotBlock = blockIndex;
                    snapshotIndex = instructionIndex;
                    foundSnapshot = true;
                }
            }
        }
        check(foundSnapshot && snapshotBlock == joinBlock,
              "conditional snapshot fixture missing join snapshot");
        AssignInstruction snapshot =
            std::get<AssignInstruction>(
                function.blocks[snapshotBlock]
                    .instructions[snapshotIndex]);
        function.blocks[snapshotBlock].instructions.erase(
            function.blocks[snapshotBlock].instructions.begin() +
            static_cast<std::ptrdiff_t>(snapshotIndex));
        TacBlock &thenBlock = function.blocks[1];
        thenBlock.instructions.insert(
            thenBlock.instructions.end() - 1, snapshot);
        requireInvalid(
            program, "E_IR_CALL_SNAPSHOT_NOT_DEFINED_BEFORE",
            "conditional snapshot does not dominate CALL");
    }
}

void testUnreachableCallSnapshotOrdering()
{
    {
        TacProgram program = generateProgram(
            "void target(int x) {}\n"
            "void f() {}\n");
        const SymbolId target = symbolNamed(program, "target").id;
        TacFunction &function = functionNamed(program, "f");
        function.tempCount = 1;

        TacBlock unreachable;
        unreachable.id = 1;
        unreachable.instructions.push_back(
            CallInstruction{
                std::nullopt, TacType::VOID, target,
                {TempRef{0}}, {}});
        unreachable.instructions.push_back(
            AssignInstruction{
                TacTarget{TacType::INT, TempRef{0}},
                TacOperand{
                    TacType::INT,
                    TacConstant{IntConstant{1}}},
                {}});
        unreachable.instructions.push_back(
            ReturnInstruction{std::nullopt, {}});
        function.blocks.push_back(std::move(unreachable));

        requireSingleInvalid(
            program, "E_IR_CALL_SNAPSHOT_NOT_DEFINED_BEFORE",
            "unreachable CALL snapshot assignment follows CALL");
    }

    {
        TacProgram program = generateProgram(
            "void target(int x) {}\n"
            "void f() {}\n");
        const SymbolId target = symbolNamed(program, "target").id;
        TacFunction &function = functionNamed(program, "f");
        function.tempCount = 1;

        TacBlock callBlock;
        callBlock.id = 1;
        callBlock.instructions.push_back(
            CallInstruction{
                std::nullopt, TacType::VOID, target,
                {TempRef{0}}, {}});
        callBlock.instructions.push_back(
            ReturnInstruction{std::nullopt, {}});
        function.blocks.push_back(std::move(callBlock));

        TacBlock snapshotBlock;
        snapshotBlock.id = 2;
        snapshotBlock.instructions.push_back(
            AssignInstruction{
                TacTarget{TacType::INT, TempRef{0}},
                TacOperand{
                    TacType::INT,
                    TacConstant{IntConstant{1}}},
                {}});
        snapshotBlock.instructions.push_back(
            ReturnInstruction{std::nullopt, {}});
        function.blocks.push_back(std::move(snapshotBlock));

        requireSingleInvalid(
            program, "E_IR_CALL_SNAPSHOT_NOT_DEFINED_BEFORE",
            "unreachable CALL snapshot in unrelated unreachable block");
    }
}

void testCrossFunctionTempRange()
{
    TacProgram program = generateProgram(
        "int a(int x) { return x + 1; }\n"
        "int b() { return 0; }\n");
    TacFunction &a = functionNamed(program, "a");
    check(a.tempCount >= 2, "cross-function temp fixture mismatch");
    TacFunction &b = functionNamed(program, "b");
    b.blocks[0].instructions.back() =
        ReturnInstruction{
            TacOperand{TacType::INT, TempRef{0}}, {}};
    requireInvalid(
        program, "E_IR_TEMP_OUT_OF_RANGE",
        "TempRef from another function is out of range");
}

TacProgram makeBranchArrayProgram(
    bool zeroEntry, bool zeroThen, bool zeroElse,
    bool zeroOtherThen = false, bool zeroOtherElse = false)
{
    TacProgram program;
    program.symbols.push_back(TacSymbolInfo{
        1, "f", SymbolKind::FUNCTION, TacType::VOID,
        std::nullopt, {TacType::INT}, true});
    program.symbols.push_back(TacSymbolInfo{
        2, "condition", SymbolKind::PARAMETER, TacType::INT,
        SymbolId{1}, {}, false});
    TacSymbolInfo arrayA{
        3, "a", SymbolKind::LOCAL_VARIABLE, TacType::INT,
        SymbolId{1}, {}, false, 2U};
    TacSymbolInfo arrayB{
        4, "b", SymbolKind::LOCAL_VARIABLE, TacType::FLOAT,
        SymbolId{1}, {}, false, 3U};
    program.symbols.push_back(arrayA);
    program.symbols.push_back(arrayB);

    TacFunction function;
    function.symbol = 1;
    function.sourceName = "f";
    function.returnType = TacType::VOID;
    function.parameters.push_back(TacParameter{2, TacType::INT, "condition"});
    function.locals.push_back(TacLocal{3, TacType::INT, "a"});
    function.locals.push_back(TacLocal{4, TacType::FLOAT, "b"});
    function.entryBlock = 0;
    function.tempCount = 1;

    TacBlock entry;
    entry.id = 0;
    if (zeroEntry)
        entry.instructions.push_back(ArrayZeroInstruction{4, {}});
    entry.instructions.push_back(BranchInstruction{
        TacOperand{TacType::INT, SymbolRef{2}}, 1, 2, {}});
    function.blocks.push_back(std::move(entry));

    TacBlock thenBlock;
    thenBlock.id = 1;
    if (zeroThen)
        thenBlock.instructions.push_back(ArrayZeroInstruction{4, {}});
    if (zeroOtherThen)
        thenBlock.instructions.push_back(ArrayZeroInstruction{3, {}});
    thenBlock.instructions.push_back(JumpInstruction{3, {}});
    function.blocks.push_back(std::move(thenBlock));

    TacBlock elseBlock;
    elseBlock.id = 2;
    if (zeroElse)
        elseBlock.instructions.push_back(ArrayZeroInstruction{4, {}});
    if (zeroOtherElse)
        elseBlock.instructions.push_back(ArrayZeroInstruction{3, {}});
    elseBlock.instructions.push_back(JumpInstruction{3, {}});
    function.blocks.push_back(std::move(elseBlock));

    TacBlock join;
    join.id = 3;
    join.instructions.push_back(ArrayLoadInstruction{
        0, TacType::FLOAT, 4,
        TacOperand{TacType::INT, TacConstant{IntConstant{0}}}, {}});
    join.instructions.push_back(ReturnInstruction{std::nullopt, {}});
    function.blocks.push_back(std::move(join));
    program.functions.push_back(std::move(function));
    return program;
}

TacProgram makeLoopArrayProgram(
    bool zeroEntry, bool zeroBody, bool loadBeforeZero,
    bool loadHeader)
{
    TacProgram program;
    program.symbols.push_back(TacSymbolInfo{
        1, "f", SymbolKind::FUNCTION, TacType::VOID,
        std::nullopt, {TacType::INT}, true});
    program.symbols.push_back(TacSymbolInfo{
        2, "n", SymbolKind::PARAMETER, TacType::INT,
        SymbolId{1}, {}, false});
    program.symbols.push_back(TacSymbolInfo{
        3, "a", SymbolKind::LOCAL_VARIABLE, TacType::INT,
        SymbolId{1}, {}, false, 2U});

    TacFunction function;
    function.symbol = 1;
    function.sourceName = "f";
    function.returnType = TacType::VOID;
    function.parameters.push_back(TacParameter{2, TacType::INT, "n"});
    function.locals.push_back(TacLocal{3, TacType::INT, "a"});
    function.entryBlock = 0;
    function.tempCount = 1;
    const TacOperand index{
        TacType::INT, TacConstant{IntConstant{0}}};

    TacBlock entry;
    entry.id = 0;
    if (zeroEntry)
        entry.instructions.push_back(ArrayZeroInstruction{3, {}});
    entry.instructions.push_back(JumpInstruction{1, {}});
    function.blocks.push_back(std::move(entry));

    TacBlock header;
    header.id = 1;
    if (loadHeader)
        header.instructions.push_back(ArrayLoadInstruction{
            0, TacType::INT, 3, index, {}});
    header.instructions.push_back(BranchInstruction{
        TacOperand{TacType::INT, SymbolRef{2}}, 2, 3, {}});
    function.blocks.push_back(std::move(header));

    TacBlock body;
    body.id = 2;
    if (loadBeforeZero)
        body.instructions.push_back(ArrayLoadInstruction{
            0, TacType::INT, 3, index, {}});
    if (zeroBody)
        body.instructions.push_back(ArrayZeroInstruction{3, {}});
    if (!loadBeforeZero && !loadHeader)
        body.instructions.push_back(ArrayLoadInstruction{
            0, TacType::INT, 3, index, {}});
    body.instructions.push_back(JumpInstruction{1, {}});
    function.blocks.push_back(std::move(body));

    TacBlock exit;
    exit.id = 3;
    exit.instructions.push_back(ReturnInstruction{std::nullopt, {}});
    function.blocks.push_back(std::move(exit));
    program.functions.push_back(std::move(function));
    return program;
}

TacProgram makeLocalBudgetProgram(
    bool overflow, bool independentFunctions = false)
{
    TacProgram program;
    auto addFunction = [&](SymbolId functionId, SymbolId firstLocal,
                           SymbolId secondLocal, const char *first,
                           const char *second)
    {
        program.symbols.push_back(TacSymbolInfo{
            functionId, first, SymbolKind::FUNCTION, TacType::VOID,
            std::nullopt, {}, true});
        program.symbols.push_back(TacSymbolInfo{
            firstLocal, first, SymbolKind::LOCAL_VARIABLE,
            TacType::INT, SymbolId{functionId}, {}, false, 65536U});
        program.symbols.push_back(TacSymbolInfo{
            secondLocal, second, SymbolKind::LOCAL_VARIABLE,
            TacType::FLOAT, SymbolId{functionId}, {}, false, 65536U});
        TacFunction function;
        function.symbol = functionId;
        function.sourceName = first;
        function.returnType = TacType::VOID;
        function.locals.push_back(TacLocal{
            firstLocal, TacType::INT, first});
        function.locals.push_back(TacLocal{
            secondLocal, TacType::FLOAT, second});
        if (overflow)
        {
            const SymbolId extraId = secondLocal + 100U;
            program.symbols.push_back(TacSymbolInfo{
                extraId, "overflow", SymbolKind::LOCAL_VARIABLE,
                TacType::CHAR, SymbolId{functionId}, {}, false, 1U});
            function.locals.push_back(TacLocal{
                extraId, TacType::CHAR, "overflow"});
        }
        function.entryBlock = 0;
        function.tempCount = 0;
        function.blocks.push_back(TacBlock{
            0, {ReturnInstruction{std::nullopt, {}}}});
        program.functions.push_back(std::move(function));
    };

    addFunction(1, 2, 3, "f", "second");
    if (independentFunctions)
        addFunction(10, 11, 12, "g", "secondG");
    return program;
}

void testGeneratedArrayProgramsAreValid()
{
    const std::vector<std::string> sources{
        "int g[2];\n"
        "int f(int i) {\n"
        "  int a[3]; float b[2]; char c[4];\n"
        "  a[i] = g[1]; b[i] = a[0]; c[i] = 'x';\n"
        "  return a[i];\n"
        "}\n",
        "int f(int n) {\n"
        "  int before[1];\n"
        "  for (int loopArray[2]; n > 0; n = n - 1) {\n"
        "    int bodyArray[1]; bodyArray[0] = before[0];\n"
        "  }\n"
        "  return before[0];\n"
        "}\n"
    };
    for (const std::string &source : sources)
        requireValid(generateProgram(source), "generated array TAC");
}

void testArraySymbolAndDeclarationNegatives()
{
    TacProgram base = generateProgram(
        "int g[2];\n"
        "int scalar;\n"
        "int f(int p) {\n"
        "  int a[3];\n"
        "  int x = 1;\n"
        "  x = 2;\n"
        "  return a[0] + scalar;\n"
        "}\n");
    requireValid(base, "array symbol negative fixture");

    {
        TacProgram program = base;
        symbolNamedMutable(program, "g").arrayLength = 0U;
        requireInvalid(program, "E_IR_INVALID_ARRAY_LENGTH",
                       "zero array length");
    }
    {
        TacProgram program = base;
        symbolNamedMutable(program, "g").arrayLength = 65537U;
        requireInvalid(program, "E_IR_INVALID_ARRAY_LENGTH",
                       "oversized array length");
    }
    {
        TacProgram program = base;
        symbolNamedMutable(program, "g").type = TacType::VOID;
        requireInvalid(program, "E_IR_ARRAY_ELEMENT_TYPE",
                       "void array element");
    }
    {
        TacProgram program = base;
        symbolNamedMutable(program, "g").arrayLength = 0xFFFFFFFFU;
        requireInvalid(program, "E_IR_INVALID_ARRAY_LENGTH",
                       "UINT32_MAX array length");
    }
    {
        TacProgram program = base;
        symbolNamedMutable(program, "p").arrayLength = 2U;
        requireInvalid(program, "E_IR_ARRAY_METADATA",
                       "array parameter metadata");
    }
    {
        TacProgram program = base;
        symbolNamedMutable(program, "f").arrayLength = 2U;
        requireInvalid(program, "E_IR_ARRAY_METADATA",
                       "array function metadata");
    }
    {
        TacProgram program = base;
        const SymbolId gId = symbolNamed(program, "g").id;
        program.globals.erase(program.globals.begin());
        requireInvalid(program, "E_IR_GLOBAL_MAPPING",
                       "missing global array declaration",
                       std::to_string(gId));
    }
    {
        TacProgram program = base;
        const SymbolId gId = symbolNamed(program, "g").id;
        program.globals.push_back(TacGlobal{gId, ArrayZeroInitializer{}});
        requireInvalid(program, "E_IR_GLOBAL_MAPPING",
                       "duplicate global array declaration");
    }
    {
        TacProgram program = base;
        TacGlobal &global = program.globals[0];
        global.initializer = TacConstant{IntConstant{0}};
        requireInvalid(program, "E_IR_GLOBAL_INITIALIZER_TYPE",
                       "array with scalar initializer");
    }
    {
        TacProgram program = base;
        TacGlobal &scalarGlobal = program.globals[1];
        scalarGlobal.initializer = ArrayZeroInitializer{};
        requireInvalid(program, "E_IR_GLOBAL_INITIALIZER_TYPE",
                       "scalar with array initializer");
    }
    {
        TacProgram program = base;
        TacFunction &f = functionNamed(program, "f");
        f.locals.erase(f.locals.begin());
        requireInvalid(program, "E_IR_LOCAL_MISMATCH",
                       "missing local array declaration");
    }
    {
        TacProgram program = base;
        TacFunction &f = functionNamed(program, "f");
        f.locals.push_back(f.locals[0]);
        requireInvalid(program, "E_IR_LOCAL_MISMATCH",
                       "duplicate local array declaration");
    }
    {
        TacProgram program = base;
        TacFunction &f = functionNamed(program, "f");
        const SymbolId aId = symbolNamed(program, "a").id;
        for (TacInstruction &instruction :
             f.blocks[0].instructions)
        {
            if (auto *binary =
                    std::get_if<BinaryInstruction>(&instruction))
            {
                if (binary->right.type == TacType::INT)
                    binary->right.storage = SymbolRef{aId};
            }
        }
        requireInvalid(program, "E_IR_ARRAY_AS_SCALAR",
                       "array used as ordinary operand");
    }
    {
        TacProgram program = base;
        TacFunction &f = functionNamed(program, "f");
        const SymbolId aId = symbolNamed(program, "a").id;
        for (TacInstruction &instruction :
             f.blocks[0].instructions)
        {
            if (auto *assign =
                    std::get_if<AssignInstruction>(&instruction))
            {
                if (std::holds_alternative<SymbolRef>(
                        assign->target.storage))
                {
                    assign->target.storage = SymbolRef{aId};
                    break;
                }
            }
        }
        requireInvalid(program, "E_IR_ARRAY_AS_SCALAR",
                       "array used as ordinary target");
    }
}

void testArrayInstructionNegatives()
{
    TacProgram base = generateProgram(
        "void f(int i) {\n"
        "  int a[2];\n"
        "  a[i] = 1;\n"
        "  int x = a[i];\n"
        "}\n");
    requireValid(base, "array instruction negative fixture");
    TacFunction &baseFunction = functionNamed(base, "f");
    const TacBlock &baseBlock = baseFunction.blocks[0];
    const std::size_t zeroIndex =
        instructionIndexIn<ArrayZeroInstruction>(baseBlock);
    const std::size_t loadIndex =
        instructionIndexIn<ArrayLoadInstruction>(baseBlock);
    const std::size_t storeIndex =
        instructionIndexIn<ArrayStoreInstruction>(baseBlock);
    const SymbolId aId = symbolNamed(base, "a").id;
    const SymbolId xId = symbolNamed(base, "x").id;

    {
        TacProgram program = base;
        std::get<ArrayZeroInstruction>(
            instructionAt(functionNamed(program, "f"), 0, zeroIndex))
            .array = 9999U;
        requireInvalid(program, "E_IR_UNKNOWN_SYMBOL",
                       "ARRAY_ZERO unknown symbol");
    }
    {
        TacProgram program = base;
        std::get<ArrayZeroInstruction>(
            instructionAt(functionNamed(program, "f"), 0, zeroIndex))
            .array = xId;
        requireInvalid(program, "E_IR_INVALID_ARRAY_ZERO",
                       "ARRAY_ZERO scalar local");
    }
    {
        TacProgram program = generateProgram(
            "void f() { int a[1]; }\n"
            "void g() { int b[1]; }\n");
        const SymbolId bId = symbolNamed(program, "b").id;
        TacFunction &f = functionNamed(program, "f");
        const std::size_t zero =
            instructionIndexIn<ArrayZeroInstruction>(f.blocks[0]);
        std::get<ArrayZeroInstruction>(
            instructionAt(f, 0, zero)).array = bId;
        requireInvalid(program, "E_IR_INVALID_ARRAY_ZERO",
                       "ARRAY_ZERO other function local");
    }
    {
        TacProgram program = generateProgram(
            "int g[2];\nvoid f() { int a[2]; }\n");
        const SymbolId gId = symbolNamed(program, "g").id;
        TacFunction &f = functionNamed(program, "f");
        const std::size_t zero =
            instructionIndexIn<ArrayZeroInstruction>(f.blocks[0]);
        std::get<ArrayZeroInstruction>(
            instructionAt(f, 0, zero)).array = gId;
        requireInvalid(program, "E_IR_INVALID_ARRAY_ZERO",
                       "ARRAY_ZERO global array");
    }
    {
        TacProgram program = base;
        std::get<ArrayLoadInstruction>(
            instructionAt(functionNamed(program, "f"), 0, loadIndex))
            .array = 9999U;
        requireInvalid(program, "E_IR_ARRAY_SYMBOL_KIND",
                       "ARRAY_LOAD unknown array");
    }
    {
        TacProgram program = base;
        std::get<ArrayLoadInstruction>(
            instructionAt(functionNamed(program, "f"), 0, loadIndex))
            .index = TacOperand{
                TacType::FLOAT, TacConstant{FloatConstant{0}}};
        requireInvalid(program, "E_IR_ARRAY_INDEX_TYPE",
                       "ARRAY_LOAD float index");
    }
    {
        TacProgram program = base;
        std::get<ArrayLoadInstruction>(
            instructionAt(functionNamed(program, "f"), 0, loadIndex))
            .resultType = TacType::FLOAT;
        requireInvalid(program, "E_IR_INVALID_ARRAY_LOAD",
                       "ARRAY_LOAD wrong result type");
    }
    {
        TacProgram program = base;
        TacFunction &f = functionNamed(program, "f");
        const auto &load = std::get<ArrayLoadInstruction>(
            f.blocks[0].instructions[loadIndex]);
        f.blocks[0].instructions.insert(
            f.blocks[0].instructions.begin() +
                static_cast<std::ptrdiff_t>(loadIndex + 1),
            AssignInstruction{
                TacTarget{TacType::INT, TempRef{load.result}},
                TacOperand{TacType::INT, TacConstant{IntConstant{0}}},
                {}});
        requireInvalid(program, "E_IR_ARRAY_LOAD_RESULT_DUPLICATE",
                       "ARRAY_LOAD duplicate result definition");
    }
    {
        TacProgram program = base;
        std::get<ArrayLoadInstruction>(
            instructionAt(functionNamed(program, "f"), 0, loadIndex))
            .result = 99U;
        requireInvalid(program, "E_IR_TEMP_OUT_OF_RANGE",
                       "ARRAY_LOAD result out of range");
    }
    {
        TacProgram program = base;
        std::get<ArrayStoreInstruction>(
            instructionAt(functionNamed(program, "f"), 0, storeIndex))
            .index = TacOperand{
                TacType::CHAR, TacConstant{CharConstant{1}}};
        requireInvalid(program, "E_IR_INVALID_ARRAY_STORE",
                       "ARRAY_STORE char index");
    }
    {
        TacProgram program = base;
        std::get<ArrayStoreInstruction>(
            instructionAt(functionNamed(program, "f"), 0, storeIndex))
            .value = TacOperand{
                TacType::FLOAT, TacConstant{FloatConstant{0}}};
        requireInvalid(program, "E_IR_ARRAY_ELEMENT_TYPE",
                       "ARRAY_STORE wrong value type");
    }
    {
        TacProgram program = base;
        std::get<ArrayStoreInstruction>(
            instructionAt(functionNamed(program, "f"), 0, storeIndex))
            .value = TacOperand{TacType::INT, SymbolRef{aId}};
        requireInvalid(program, "E_IR_ARRAY_AS_SCALAR",
                       "ARRAY_STORE array as value");
    }
    {
        TacProgram program = base;
        const TempId laterResult = std::get<ArrayLoadInstruction>(
            functionNamed(program, "f").blocks[0].instructions[loadIndex])
                                      .result;
        std::get<ArrayStoreInstruction>(
            instructionAt(functionNamed(program, "f"), 0, storeIndex))
            .index = TacOperand{TacType::INT, TempRef{laterResult}};
        requireInvalid(
            program, "E_IR_TEMP_USED_BEFORE_DEFINITION",
            "ARRAY_STORE index Temp used before definition");
    }
}

void testArrayMemoryBudgets()
{
    TacProgram globalExact;
    for (std::uint32_t i = 0; i < 16U; ++i)
    {
        const SymbolId id = static_cast<SymbolId>(i + 1U);
        globalExact.symbols.push_back(TacSymbolInfo{
            id, "g" + std::to_string(i),
            SymbolKind::GLOBAL_VARIABLE, TacType::INT,
            std::nullopt, {}, false, 65536U});
        globalExact.globals.push_back(
            TacGlobal{id, ArrayZeroInitializer{}});
    }
    requireValid(globalExact, "exact 8 MiB global arrays");

    TacProgram globalOver = globalExact;
    globalOver.symbols.push_back(TacSymbolInfo{
        17, "overflow", SymbolKind::GLOBAL_VARIABLE,
        TacType::CHAR, std::nullopt, {}, false, 1U});
    globalOver.globals.push_back(
        TacGlobal{17, ArrayZeroInitializer{}});
    requireInvalid(globalOver, "E_IR_ARRAY_MEMORY_LIMIT",
                   "global array budget overflow");

    requireValid(makeLocalBudgetProgram(false),
                 "exact 1 MiB local arrays");
    requireInvalid(makeLocalBudgetProgram(true),
                   "E_IR_ARRAY_MEMORY_LIMIT",
                   "local array budget overflow");
    requireValid(makeLocalBudgetProgram(false, true),
                 "independent function array budgets");

    TacProgram charExact;
    TacFunction function;
    charExact.symbols.push_back(TacSymbolInfo{
        1, "f", SymbolKind::FUNCTION, TacType::VOID,
        std::nullopt, {}, true});
    for (std::uint32_t i = 0; i < 16U; ++i)
    {
        const SymbolId id = static_cast<SymbolId>(i + 2U);
        charExact.symbols.push_back(TacSymbolInfo{
            id, "c" + std::to_string(i),
            SymbolKind::LOCAL_VARIABLE, TacType::CHAR,
            SymbolId{1}, {}, false, 65536U});
        function.locals.push_back(TacLocal{
            id, TacType::CHAR, "c" + std::to_string(i)});
    }
    function.symbol = 1;
    function.sourceName = "f";
    function.returnType = TacType::VOID;
    function.entryBlock = 0;
    function.tempCount = 0;
    function.blocks.push_back(TacBlock{
        0, {ReturnInstruction{std::nullopt, {}}}});
    charExact.functions.push_back(std::move(function));
    requireValid(charExact, "exact 1 MiB char local arrays");
}

void testArrayInitializationBranches()
{
    requireInvalid(
        makeBranchArrayProgram(false, true, false),
        "E_IR_ARRAY_NOT_INITIALIZED",
        "one branch initializes array");
    requireValid(
        makeBranchArrayProgram(false, true, true),
        "both branches initialize array");
    requireValid(
        makeBranchArrayProgram(true, false, false),
        "entry initializes array before branch");
    requireInvalid(
        makeBranchArrayProgram(false, false, false, true, true),
        "E_IR_ARRAY_NOT_INITIALIZED",
        "initializing different array must not satisfy use");

    TacProgram storeBeforeZero =
        makeBranchArrayProgram(false, false, false);
    TacFunction &function =
        functionNamed(storeBeforeZero, "f");
    function.tempCount = 0;
    function.blocks[3].instructions[0] =
        ArrayStoreInstruction{
            4,
            TacOperand{
                TacType::INT,
                TacConstant{IntConstant{0}}},
            TacOperand{
                TacType::FLOAT,
                TacConstant{FloatConstant{0}}},
            {}};
    requireInvalid(
        storeBeforeZero, "E_IR_ARRAY_NOT_INITIALIZED",
        "store before ARRAY_ZERO");
}

void testArrayInitializationLoops()
{
    requireValid(
        makeLoopArrayProgram(false, true, false, false),
        "loop body zero before use");
    requireInvalid(
        makeLoopArrayProgram(false, true, true, false),
        "E_IR_ARRAY_NOT_INITIALIZED",
        "loop body load before zero");
    requireInvalid(
        makeLoopArrayProgram(false, true, false, true),
        "E_IR_ARRAY_NOT_INITIALIZED",
        "loop header use before first body zero");
    requireValid(
        makeLoopArrayProgram(true, false, false, true),
        "preheader zero initializes loop header use");
}

void testArrayUnreachableInitialization()
{
    TacProgram valid = generateProgram(
        "void f() { int a[1]; }\n");
    TacFunction &function = functionNamed(valid, "f");
    const SymbolId aId = symbolNamed(valid, "a").id;
    bool removedZero = false;
    for (auto it = function.blocks[0].instructions.begin();
         it != function.blocks[0].instructions.end(); ++it)
    {
        if (std::holds_alternative<ArrayZeroInstruction>(*it))
        {
            function.blocks[0].instructions.erase(it);
            removedZero = true;
            break;
        }
    }
    check(removedZero &&
              function.blocks[0].instructions.size() == 1 &&
              std::holds_alternative<ReturnInstruction>(
                  function.blocks[0].instructions[0]),
          "unreachable fixture must have an unzeroed reachable entry");
    function.tempCount = 1;
    TacBlock unreachable;
    unreachable.id = 1;
    unreachable.instructions.push_back(ArrayLoadInstruction{
        0, TacType::INT, aId,
        TacOperand{TacType::INT, TacConstant{IntConstant{0}}}, {}});
    unreachable.instructions.push_back(ReturnInstruction{std::nullopt, {}});
    function.blocks.push_back(std::move(unreachable));
    requireValid(valid, "unreachable array load exempt from must-analysis");

    TacProgram invalidUnreachable = valid;
    TacFunction &invalidFunction =
        functionNamed(invalidUnreachable, "f");
    std::get<ArrayLoadInstruction>(
        invalidFunction.blocks[1].instructions[0])
        .index = TacOperand{
            TacType::FLOAT, TacConstant{FloatConstant{0}}};
    requireInvalid(
        invalidUnreachable, "E_IR_ARRAY_INDEX_TYPE",
        "unreachable array instruction still checks schema");

    TacProgram unreachableOnlyZero;
    unreachableOnlyZero.symbols.push_back(TacSymbolInfo{
        1, "f", SymbolKind::FUNCTION, TacType::VOID,
        std::nullopt, {}, true});
    unreachableOnlyZero.symbols.push_back(TacSymbolInfo{
        2, "a", SymbolKind::LOCAL_VARIABLE, TacType::INT,
        SymbolId{1}, {}, false, 2U});
    TacFunction loop;
    loop.symbol = 1;
    loop.sourceName = "f";
    loop.returnType = TacType::VOID;
    loop.locals.push_back(TacLocal{2, TacType::INT, "a"});
    loop.entryBlock = 0;
    loop.tempCount = 1;
    loop.blocks.push_back(TacBlock{
        0, {JumpInstruction{2, {}}}});
    loop.blocks.push_back(TacBlock{
        1, {ArrayZeroInstruction{2, {}}, JumpInstruction{2, {}}}});
    loop.blocks.push_back(TacBlock{
        2,
        {ArrayLoadInstruction{
             0, TacType::INT, 2,
             TacOperand{TacType::INT, TacConstant{IntConstant{0}}}, {}},
         ReturnInstruction{std::nullopt, {}}}});
    unreachableOnlyZero.functions.push_back(std::move(loop));
    requireInvalid(unreachableOnlyZero, "E_IR_ARRAY_NOT_INITIALIZED",
                   "unreachable zero must not satisfy reachable path");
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
        {"generated programs are valid",
         testGeneratedProgramsAreValid},
        {"result ownership and API",
         testResultOwnershipAndApi},
        {"symbol and program negatives",
         testSymbolAndProgramNegatives},
        {"instruction type negatives",
         testInstructionTypeNegatives},
        {"CFG and block negatives",
         testCfgAndBlockNegatives},
        {"temp must-assignment",
         testTempMustAssignment},
        {"loop fixed point",
         testLoopFixedPoint},
        {"unreachable blocks",
         testUnreachableBlocks},
        {"CALL and snapshot negatives",
         testCallAndSnapshotNegatives},
        {"unreachable CALL snapshot ordering",
         testUnreachableCallSnapshotOrdering},
        {"cross-function Temp range",
         testCrossFunctionTempRange},
        {"generated array programs are valid",
         testGeneratedArrayProgramsAreValid},
        {"array symbol and declaration negatives",
         testArraySymbolAndDeclarationNegatives},
        {"array instruction negatives",
         testArrayInstructionNegatives},
        {"array memory budgets", testArrayMemoryBudgets},
        {"array initialization branches",
         testArrayInitializationBranches},
        {"array initialization loops",
         testArrayInitializationLoops},
        {"array unreachable initialization",
         testArrayUnreachableInitialization}
    };

    int passed = 0;
    int failed = 0;
    for (const TestCase &test : tests)
    {
        try
        {
            test.function();
            ++passed;
            std::cout << "PASS cfront IR verifier: "
                      << test.name << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront IR verifier: "
                      << test.name << ": "
                      << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, "
              << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
