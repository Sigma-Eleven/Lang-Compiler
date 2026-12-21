#include "cfront/tac_printer.hpp"

#include "cfront/parser.hpp"
#include "cfront/semantic_analyzer.hpp"
#include "cfront/tac_generator.hpp"

#include <cstdint>
#include <exception>
#include <iostream>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <utility>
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

std::unique_ptr<VerifiedTacProgram> verify(
    const TacProgram &program)
{
    IrVerifier verifier;
    IrVerificationResult result = verifier.verify(program);
    check(result.succeeded() && result.verifiedProgram() != nullptr,
          "printer fixture failed verification");
    return result.takeVerifiedProgram();
}

std::unique_ptr<VerifiedTacProgram> generateVerified(
    std::string source)
{
    Parser parser(std::move(source));
    ParseResult parsed = parser.parse();
    check(!parsed.hasErrors() && parsed.translationUnit != nullptr,
          "printer fixture failed to parse");

    SemanticAnalyzer analyzer;
    SemanticResult semantic =
        analyzer.analyze(*parsed.translationUnit);
    check(semantic.success && semantic.model != nullptr &&
              !semantic.hasErrors(),
          "printer fixture failed semantic analysis");

    TacGenerator generator;
    TacGenerationResult generated = generator.generate(
        *parsed.translationUnit, *semantic.model);
    check(generated.succeeded() && generated.program() != nullptr,
          "printer fixture failed TAC generation");
    return verify(*generated.program());
}

void requireGolden(
    const VerifiedTacProgram &program,
    const std::string &expected,
    const std::string &label)
{
    TacPrinter printer;
    const std::string first = printer.print(program);
    const std::string second = printer.print(program);
    check(first == second,
          label + ": repeated printing is not byte-identical");
    if (first != expected)
    {
        throw Failure(
            label + ": golden output mismatch\nEXPECTED:\n" +
            expected + "ACTUAL:\n" + first);
    }
}

template <typename Printer, typename Argument, typename = void>
struct CanPrint : std::false_type
{
};

template <typename Printer, typename Argument>
struct CanPrint<
    Printer, Argument,
    std::void_t<decltype(
        std::declval<const Printer &>().print(
            std::declval<Argument>()))>>
    : std::true_type
{
};

void testEmptyProgramGolden()
{
    static_assert(
        !CanPrint<TacPrinter, const TacProgram &>::value,
        "TacPrinter must not accept unverified TacProgram");
    static_assert(
        CanPrint<TacPrinter, const VerifiedTacProgram &>::value,
        "TacPrinter must accept const VerifiedTacProgram");

    TacProgram program;
    std::unique_ptr<VerifiedTacProgram> verified =
        verify(program);
    requireGolden(*verified, "", "empty program");
}

void testGeneratedGlobalGolden()
{
    std::unique_ptr<VerifiedTacProgram> verified =
        generateVerified(
            "int zero_i;\n"
            "float zero_f;\n"
            "char zero_c;\n"
            "int five = 5;\n"
            "float half = 1.5;\n"
            "char letter = 'A';\n");
    requireGolden(
        *verified,
        "GLOBAL s1 zero_i : int = i:0\n"
        "GLOBAL s2 zero_f : float = f64:0x0000000000000000\n"
        "GLOBAL s3 zero_c : char = c:0\n"
        "GLOBAL s4 five : int = i:5\n"
        "GLOBAL s5 half : float = f64:0x3ff8000000000000\n"
        "GLOBAL s6 letter : char = c:65\n",
        "generated globals");
}

void testBoundaryConstantsGolden()
{
    TacProgram program;
    auto addGlobal =
        [&](const std::string &name, TacType type,
            TacConstant initializer)
        {
            const SymbolId id =
                static_cast<SymbolId>(
                    program.symbols.size() + 1U);
            program.symbols.push_back(
                TacSymbolInfo{
                    id, name, SymbolKind::GLOBAL_VARIABLE,
                    type, std::nullopt, {}, false});
            program.globals.push_back(
                TacGlobal{id, std::move(initializer)});
        };

    addGlobal("g_pos_zero", TacType::FLOAT,
              FloatConstant{0x0000000000000000ULL});
    addGlobal("g_neg_zero", TacType::FLOAT,
              FloatConstant{0x8000000000000000ULL});
    addGlobal("g_subnormal", TacType::FLOAT,
              FloatConstant{0x0000000000000001ULL});
    addGlobal("g_neg_subnormal", TacType::FLOAT,
              FloatConstant{0x8000000000000001ULL});
    addGlobal("g_inf", TacType::FLOAT,
              FloatConstant{0x7ff0000000000000ULL});
    addGlobal("g_neg_inf", TacType::FLOAT,
              FloatConstant{0xfff0000000000000ULL});
    addGlobal("g_nan_payload", TacType::FLOAT,
              FloatConstant{0x7ff8000000001234ULL});
    addGlobal("g_min", TacType::INT,
              IntConstant{
                  std::numeric_limits<std::int64_t>::min()});
    addGlobal("g_max", TacType::INT,
              IntConstant{
                  std::numeric_limits<std::int64_t>::max()});
    addGlobal("g_char_max", TacType::CHAR,
              CharConstant{255});
    addGlobal("g_neg_finite", TacType::FLOAT,
              FloatConstant{0xbff8000000000000ULL});

    std::unique_ptr<VerifiedTacProgram> verified =
        verify(program);
    requireGolden(
        *verified,
        "GLOBAL s1 g_pos_zero : float = f64:0x0000000000000000\n"
        "GLOBAL s2 g_neg_zero : float = f64:0x8000000000000000\n"
        "GLOBAL s3 g_subnormal : float = f64:0x0000000000000001\n"
        "GLOBAL s4 g_neg_subnormal : float = f64:0x8000000000000001\n"
        "GLOBAL s5 g_inf : float = f64:0x7ff0000000000000\n"
        "GLOBAL s6 g_neg_inf : float = f64:0xfff0000000000000\n"
        "GLOBAL s7 g_nan_payload : float = f64:0x7ff8000000001234\n"
        "GLOBAL s8 g_min : int = i:-9223372036854775808\n"
        "GLOBAL s9 g_max : int = i:9223372036854775807\n"
        "GLOBAL s10 g_char_max : char = c:255\n"
        "GLOBAL s11 g_neg_finite : float = f64:0xbff8000000000000\n",
        "boundary constants");
}

void testGeneratedArithmeticGolden()
{
    std::unique_ptr<VerifiedTacProgram> verified =
        generateVerified(
            "int main() { int a = 10; int b = 20; "
            "return a + b * 2; }\n");
    requireGolden(
        *verified,
        "FUNCTION_BEGIN s1 main() -> int\n"
        "  LOCAL s2 a : int\n"
        "  LOCAL s3 b : int\n"
        "  BLOCK bb0:\n"
        "    ASSIGN s2, i:0\n"
        "    ASSIGN s2, i:10\n"
        "    ASSIGN s3, i:0\n"
        "    ASSIGN s3, i:20\n"
        "    %t0 : int = ASSIGN s2\n"
        "    %t1 : int = ASSIGN s3\n"
        "    %t2 : int = BINARY MUL %t1, i:2\n"
        "    %t3 : int = BINARY ADD %t0, %t2\n"
        "    RETURN %t3\n"
        "FUNCTION_END s1\n",
        "generated arithmetic");
}

void testGeneratedCallsAndTypesGolden()
{
    std::unique_ptr<VerifiedTacProgram> verified =
        generateVerified(
            "float scale(int a, float b) { return a * b; }\n"
            "int id(int x) { return x; }\n"
            "float demo(int v) {\n"
            "  char c = 'A';\n"
            "  return scale(c, id(v));\n"
            "}\n");
    requireGolden(
        *verified,
        "FUNCTION_BEGIN s1 scale(int, float) -> float\n"
        "  PARAM s2 a : int\n"
        "  PARAM s3 b : float\n"
        "  BLOCK bb0:\n"
        "    %t0 : float = CAST INT_TO_FLOAT s2\n"
        "    %t1 : float = BINARY MUL %t0, s3\n"
        "    RETURN %t1\n"
        "FUNCTION_END s1\n"
        "FUNCTION_BEGIN s4 id(int) -> int\n"
        "  PARAM s5 x : int\n"
        "  BLOCK bb0:\n"
        "    RETURN s5\n"
        "FUNCTION_END s4\n"
        "FUNCTION_BEGIN s6 demo(int) -> float\n"
        "  PARAM s7 v : int\n"
        "  LOCAL s8 c : char\n"
        "  BLOCK bb0:\n"
        "    ASSIGN s8, c:0\n"
        "    ASSIGN s8, c:65\n"
        "    %t0 : int = CAST CHAR_TO_INT s8\n"
        "    %t1 : int = ASSIGN %t0\n"
        "    %t2 : int = ASSIGN s7\n"
        "    %t3 : int = CALL s4(%t2)\n"
        "    %t4 : float = CAST INT_TO_FLOAT %t3\n"
        "    %t5 : float = ASSIGN %t4\n"
        "    %t6 : float = CALL s1(%t1, %t5)\n"
        "    RETURN %t6\n"
        "FUNCTION_END s6\n",
        "generated calls and types");
}

void testGeneratedLoopGolden()
{
    std::unique_ptr<VerifiedTacProgram> verified =
        generateVerified(
            "int sum_to(int n) {\n"
            "  int s = 0;\n"
            "  for (int i = 0; i < n; i = i + 1) {\n"
            "    s = s + i;\n"
            "  }\n"
            "  return s;\n"
            "}\n");
    requireGolden(
        *verified,
        "FUNCTION_BEGIN s1 sum_to(int) -> int\n"
        "  PARAM s2 n : int\n"
        "  LOCAL s3 s : int\n"
        "  LOCAL s4 i : int\n"
        "  BLOCK bb0:\n"
        "    ASSIGN s3, i:0\n"
        "    ASSIGN s3, i:0\n"
        "    ASSIGN s4, i:0\n"
        "    ASSIGN s4, i:0\n"
        "    JUMP bb1\n"
        "  BLOCK bb1:\n"
        "    %t0 : int = ASSIGN s4\n"
        "    %t1 : int = COMPARE LT %t0, s2\n"
        "    BRANCH %t1, bb2, bb3\n"
        "  BLOCK bb2:\n"
        "    %t2 : int = ASSIGN s3\n"
        "    %t3 : int = BINARY ADD %t2, s4\n"
        "    ASSIGN s3, %t3\n"
        "    %t4 : int = ASSIGN %t3\n"
        "    JUMP bb4\n"
        "  BLOCK bb3:\n"
        "    RETURN s3\n"
        "  BLOCK bb4:\n"
        "    %t5 : int = ASSIGN s4\n"
        "    %t6 : int = BINARY ADD %t5, i:1\n"
        "    ASSIGN s4, %t6\n"
        "    %t7 : int = ASSIGN %t6\n"
        "    JUMP bb1\n"
        "FUNCTION_END s1\n",
        "generated loop");
}

void testGeneratedArrayDeclarationsGolden()
{
    std::unique_ptr<VerifiedTacProgram> verified =
        generateVerified(
            "int gi[3];\n"
            "float gf[2];\n"
            "char gc[4];\n"
            "int scalar = 7;\n"
            "int f(int i) {\n"
            "  int li[2];\n"
            "  float lf[3];\n"
            "  char lc[4];\n"
            "  int x = 1;\n"
            "  return x;\n"
            "}\n");
    requireGolden(
        *verified,
        "GLOBAL s1 gi : int[3] = ZERO\n"
        "GLOBAL s2 gf : float[2] = ZERO\n"
        "GLOBAL s3 gc : char[4] = ZERO\n"
        "GLOBAL s4 scalar : int = i:7\n"
        "FUNCTION_BEGIN s5 f(int) -> int\n"
        "  PARAM s6 i : int\n"
        "  LOCAL s7 li : int[2]\n"
        "  LOCAL s8 lf : float[3]\n"
        "  LOCAL s9 lc : char[4]\n"
        "  LOCAL s10 x : int\n"
        "  BLOCK bb0:\n"
        "    ARRAY_ZERO s7\n"
        "    ARRAY_ZERO s8\n"
        "    ARRAY_ZERO s9\n"
        "    ASSIGN s10, i:0\n"
        "    ASSIGN s10, i:1\n"
        "    RETURN s10\n"
        "FUNCTION_END s5\n",
        "generated array declarations");
}

void testGeneratedArrayAccessGolden()
{
    std::unique_ptr<VerifiedTacProgram> verified =
        generateVerified(
            "int g[3];\n"
            "int bump() { return 9; }\n"
            "int f(int i, char ci) {\n"
            "  int local[2];\n"
            "  g[ci] = 7;\n"
            "  local[i] = bump();\n"
            "  return local[0] + g[1];\n"
            "}\n");
    requireGolden(
        *verified,
        "GLOBAL s1 g : int[3] = ZERO\n"
        "FUNCTION_BEGIN s2 bump() -> int\n"
        "  BLOCK bb0:\n"
        "    RETURN i:9\n"
        "FUNCTION_END s2\n"
        "FUNCTION_BEGIN s3 f(int, char) -> int\n"
        "  PARAM s4 i : int\n"
        "  PARAM s5 ci : char\n"
        "  LOCAL s6 local : int[2]\n"
        "  BLOCK bb0:\n"
        "    ARRAY_ZERO s6\n"
        "    %t0 : int = CAST CHAR_TO_INT s5\n"
        "    ARRAY_STORE s1[%t0], i:7\n"
        "    %t1 : int = ASSIGN i:7\n"
        "    %t2 : int = ASSIGN s4\n"
        "    %t3 : int = CALL s2()\n"
        "    ARRAY_STORE s6[%t2], %t3\n"
        "    %t4 : int = ASSIGN %t3\n"
        "    %t5 : int = ARRAY_LOAD s6[i:0]\n"
        "    %t6 : int = ARRAY_LOAD s1[i:1]\n"
        "    %t7 : int = BINARY ADD %t5, %t6\n"
        "    RETURN %t7\n"
        "FUNCTION_END s3\n",
        "generated array access and assignment order");
}

void testStructuredArrayInstructionsGolden()
{
    TacProgram program;
    program.symbols.push_back(TacSymbolInfo{
        1, "gi", SymbolKind::GLOBAL_VARIABLE, TacType::INT,
        std::nullopt, {}, false, 4U});
    program.symbols.push_back(TacSymbolInfo{
        2, "gf", SymbolKind::GLOBAL_VARIABLE, TacType::FLOAT,
        std::nullopt, {}, false, 2U});
    program.symbols.push_back(TacSymbolInfo{
        3, "gc", SymbolKind::GLOBAL_VARIABLE, TacType::CHAR,
        std::nullopt, {}, false, 3U});
    program.symbols.push_back(TacSymbolInfo{
        4, "f", SymbolKind::FUNCTION, TacType::VOID,
        std::nullopt, {TacType::INT, TacType::CHAR}, true});
    program.symbols.push_back(TacSymbolInfo{
        5, "idx", SymbolKind::PARAMETER, TacType::INT,
        SymbolId{4}, {}, false});
    program.symbols.push_back(TacSymbolInfo{
        6, "ci", SymbolKind::PARAMETER, TacType::CHAR,
        SymbolId{4}, {}, false});
    program.symbols.push_back(TacSymbolInfo{
        7, "li", SymbolKind::LOCAL_VARIABLE, TacType::INT,
        SymbolId{4}, {}, false, 2U});
    program.symbols.push_back(TacSymbolInfo{
        8, "lf", SymbolKind::LOCAL_VARIABLE, TacType::FLOAT,
        SymbolId{4}, {}, false, 2U});
    program.symbols.push_back(TacSymbolInfo{
        9, "lc", SymbolKind::LOCAL_VARIABLE, TacType::CHAR,
        SymbolId{4}, {}, false, 2U});
    program.globals.push_back(TacGlobal{1, ArrayZeroInitializer{}});
    program.globals.push_back(TacGlobal{2, ArrayZeroInitializer{}});
    program.globals.push_back(TacGlobal{3, ArrayZeroInitializer{}});

    TacFunction function;
    function.symbol = 4;
    function.sourceName = "f";
    function.returnType = TacType::VOID;
    function.parameters.push_back(TacParameter{5, TacType::INT, "idx"});
    function.parameters.push_back(TacParameter{6, TacType::CHAR, "ci"});
    function.locals.push_back(TacLocal{7, TacType::INT, "li"});
    function.locals.push_back(TacLocal{8, TacType::FLOAT, "lf"});
    function.locals.push_back(TacLocal{9, TacType::CHAR, "lc"});
    function.entryBlock = 0;
    function.tempCount = 5;

    TacBlock entry;
    entry.id = 0;
    entry.instructions.push_back(ArrayZeroInstruction{7, {}});
    entry.instructions.push_back(ArrayZeroInstruction{8, {}});
    entry.instructions.push_back(ArrayZeroInstruction{9, {}});
    entry.instructions.push_back(CastInstruction{
        0, TacType::INT, CastKind::CHAR_TO_INT,
        TacOperand{TacType::CHAR, SymbolRef{6}}, {}});
    entry.instructions.push_back(ArrayLoadInstruction{
        1, TacType::INT, 1,
        TacOperand{TacType::INT, SymbolRef{5}}, {}});
    entry.instructions.push_back(ArrayLoadInstruction{
        2, TacType::FLOAT, 8,
        TacOperand{TacType::INT, TempRef{0}}, {}});
    entry.instructions.push_back(ArrayLoadInstruction{
        3, TacType::CHAR, 9,
        TacOperand{TacType::INT, IntConstant{1}}, {}});
    entry.instructions.push_back(ArrayStoreInstruction{
        7,
        TacOperand{TacType::INT, TempRef{0}},
        TacOperand{TacType::INT, TempRef{1}}, {}});
    entry.instructions.push_back(ArrayStoreInstruction{
        2,
        TacOperand{TacType::INT, TempRef{0}},
        TacOperand{
            TacType::FLOAT,
            FloatConstant{0x3ff8000000000000ULL}},
        {}});
    entry.instructions.push_back(ArrayStoreInstruction{
        9,
        TacOperand{TacType::INT, IntConstant{0}},
        TacOperand{TacType::CHAR, TempRef{3}}, {}});
    entry.instructions.push_back(AssignInstruction{
        TacTarget{TacType::INT, TempRef{4}},
        TacOperand{TacType::INT, TempRef{1}}, {}});
    entry.instructions.push_back(ReturnInstruction{std::nullopt, {}});
    function.blocks.push_back(std::move(entry));
    program.functions.push_back(std::move(function));

    std::unique_ptr<VerifiedTacProgram> verified =
        verify(program);
    requireGolden(
        *verified,
        "GLOBAL s1 gi : int[4] = ZERO\n"
        "GLOBAL s2 gf : float[2] = ZERO\n"
        "GLOBAL s3 gc : char[3] = ZERO\n"
        "FUNCTION_BEGIN s4 f(int, char) -> void\n"
        "  PARAM s5 idx : int\n"
        "  PARAM s6 ci : char\n"
        "  LOCAL s7 li : int[2]\n"
        "  LOCAL s8 lf : float[2]\n"
        "  LOCAL s9 lc : char[2]\n"
        "  BLOCK bb0:\n"
        "    ARRAY_ZERO s7\n"
        "    ARRAY_ZERO s8\n"
        "    ARRAY_ZERO s9\n"
        "    %t0 : int = CAST CHAR_TO_INT s6\n"
        "    %t1 : int = ARRAY_LOAD s1[s5]\n"
        "    %t2 : float = ARRAY_LOAD s8[%t0]\n"
        "    %t3 : char = ARRAY_LOAD s9[i:1]\n"
        "    ARRAY_STORE s7[%t0], %t1\n"
        "    ARRAY_STORE s2[%t0], f64:0x3ff8000000000000\n"
        "    ARRAY_STORE s9[i:0], %t3\n"
        "    %t4 : int = ASSIGN %t1\n"
        "    RETURN\n"
        "FUNCTION_END s4\n",
        "structured array instructions");
}

void testGeneratedLoopArraysGolden()
{
    std::unique_ptr<VerifiedTacProgram> verified =
        generateVerified(
            "int f(int n) {\n"
            "  int before[1];\n"
            "  for (int initArray[2]; n > 0; n = n - 1) {\n"
            "    int bodyArray[1];\n"
            "    bodyArray[0] = before[0];\n"
            "  }\n"
            "  return before[0];\n"
            "}\n"
            "int main() { return f(0); }\n");
    requireGolden(
        *verified,
        "FUNCTION_BEGIN s1 f(int) -> int\n"
        "  PARAM s2 n : int\n"
        "  LOCAL s3 before : int[1]\n"
        "  LOCAL s4 initArray : int[2]\n"
        "  LOCAL s5 bodyArray : int[1]\n"
        "  BLOCK bb0:\n"
        "    ARRAY_ZERO s3\n"
        "    ARRAY_ZERO s4\n"
        "    JUMP bb1\n"
        "  BLOCK bb1:\n"
        "    %t0 : int = ASSIGN s2\n"
        "    %t1 : int = COMPARE GT %t0, i:0\n"
        "    BRANCH %t1, bb2, bb3\n"
        "  BLOCK bb2:\n"
        "    ARRAY_ZERO s5\n"
        "    %t2 : int = ARRAY_LOAD s3[i:0]\n"
        "    ARRAY_STORE s5[i:0], %t2\n"
        "    %t3 : int = ASSIGN %t2\n"
        "    JUMP bb4\n"
        "  BLOCK bb3:\n"
        "    %t7 : int = ARRAY_LOAD s3[i:0]\n"
        "    RETURN %t7\n"
        "  BLOCK bb4:\n"
        "    %t4 : int = ASSIGN s2\n"
        "    %t5 : int = BINARY SUB %t4, i:1\n"
        "    ASSIGN s2, %t5\n"
        "    %t6 : int = ASSIGN %t5\n"
        "    JUMP bb1\n"
        "FUNCTION_END s1\n"
        "FUNCTION_BEGIN s6 main() -> int\n"
        "  BLOCK bb0:\n"
        "    %t0 : int = ASSIGN i:0\n"
        "    %t1 : int = CALL s1(%t0)\n"
        "    RETURN %t1\n"
        "FUNCTION_END s6\n",
        "generated loop array initialization");
}

void testAllInstructionsAndCastsGolden()
{
    TacProgram program;
    program.symbols.push_back(
        TacSymbolInfo{
            1, "all_ops", SymbolKind::FUNCTION,
            TacType::VOID, std::nullopt,
            {TacType::INT}, true});
    program.symbols.push_back(
        TacSymbolInfo{
            2, "p", SymbolKind::PARAMETER,
            TacType::INT, SymbolId{1}, {}, false});
    program.symbols.push_back(
        TacSymbolInfo{
            3, "target", SymbolKind::FUNCTION,
            TacType::INT, std::nullopt,
            {TacType::INT}, true});
    program.symbols.push_back(
        TacSymbolInfo{
            4, "q", SymbolKind::PARAMETER,
            TacType::INT, SymbolId{3}, {}, false});
    program.symbols.push_back(
        TacSymbolInfo{
            5, "sink", SymbolKind::FUNCTION,
            TacType::VOID, std::nullopt,
            {TacType::INT}, true});
    program.symbols.push_back(
        TacSymbolInfo{
            6, "r", SymbolKind::PARAMETER,
            TacType::INT, SymbolId{5}, {}, false});
    program.symbols.push_back(
        TacSymbolInfo{
            7, "ch", SymbolKind::LOCAL_VARIABLE,
            TacType::CHAR, SymbolId{1}, {}, false});

    TacFunction allOps;
    allOps.symbol = 1;
    allOps.sourceName = "all_ops";
    allOps.returnType = TacType::VOID;
    allOps.parameters.push_back(
        TacParameter{2, TacType::INT, "p"});
    allOps.locals.push_back(
        TacLocal{7, TacType::CHAR, "ch"});
    allOps.entryBlock = 0;
    allOps.tempCount = 23;

    const auto intTemp =
        [](TempId id)
        {
            return TacOperand{TacType::INT, TempRef{id}};
        };
    const auto floatTemp =
        [](TempId id)
        {
            return TacOperand{TacType::FLOAT, TempRef{id}};
        };
    const auto charTemp =
        [](TempId id)
        {
            return TacOperand{TacType::CHAR, TempRef{id}};
        };

    TacBlock entry;
    entry.id = 0;
    entry.instructions.push_back(
        AssignInstruction{
            TacTarget{TacType::INT, SymbolRef{2}},
            TacOperand{
                TacType::INT,
                IntConstant{
                    std::numeric_limits<std::int64_t>::min()}},
            {}});
    entry.instructions.push_back(
        AssignInstruction{
            TacTarget{TacType::CHAR, SymbolRef{7}},
            TacOperand{TacType::CHAR, CharConstant{255}},
            {}});
    entry.instructions.push_back(
        AssignInstruction{
            TacTarget{TacType::INT, TempRef{0}},
            TacOperand{TacType::INT, IntConstant{7}},
            {}});
    entry.instructions.push_back(
        CastInstruction{
            1, TacType::CHAR, CastKind::INT_TO_CHAR,
            intTemp(0), {}});
    entry.instructions.push_back(
        CastInstruction{
            2, TacType::INT, CastKind::CHAR_TO_INT,
            charTemp(1), {}});
    entry.instructions.push_back(
        CastInstruction{
            3, TacType::FLOAT, CastKind::CHAR_TO_FLOAT,
            charTemp(1), {}});
    entry.instructions.push_back(
        CastInstruction{
            4, TacType::FLOAT, CastKind::INT_TO_FLOAT,
            intTemp(0), {}});
    entry.instructions.push_back(
        CastInstruction{
            5, TacType::INT, CastKind::FLOAT_TO_INT,
            floatTemp(4), {}});
    entry.instructions.push_back(
        CastInstruction{
            6, TacType::CHAR, CastKind::FLOAT_TO_CHAR,
            floatTemp(3), {}});
    entry.instructions.push_back(
        UnaryInstruction{
            7, TacType::INT, UnaryOp::NEGATE,
            intTemp(0), {}});
    entry.instructions.push_back(
        UnaryInstruction{
            8, TacType::INT, UnaryOp::LOGICAL_NOT,
            charTemp(1), {}});
    entry.instructions.push_back(
        BinaryInstruction{
            9, TacType::INT, BinaryOp::ADD,
            intTemp(0), intTemp(2), {}});
    entry.instructions.push_back(
        BinaryInstruction{
            10, TacType::INT, BinaryOp::SUBTRACT,
            intTemp(0), intTemp(2), {}});
    entry.instructions.push_back(
        BinaryInstruction{
            11, TacType::FLOAT, BinaryOp::MULTIPLY,
            floatTemp(4), floatTemp(3), {}});
    entry.instructions.push_back(
        BinaryInstruction{
            12, TacType::FLOAT, BinaryOp::DIVIDE,
            floatTemp(4), floatTemp(3), {}});
    entry.instructions.push_back(
        BinaryInstruction{
            13, TacType::INT, BinaryOp::MODULO,
            intTemp(0), intTemp(2), {}});
    entry.instructions.push_back(
        CompareInstruction{
            14, CompareOp::EQUAL, TacType::INT,
            intTemp(0), intTemp(2), {}});
    entry.instructions.push_back(
        CompareInstruction{
            15, CompareOp::NOT_EQUAL, TacType::INT,
            intTemp(0), intTemp(2), {}});
    entry.instructions.push_back(
        CompareInstruction{
            16, CompareOp::LESS, TacType::FLOAT,
            floatTemp(4), floatTemp(3), {}});
    entry.instructions.push_back(
        CompareInstruction{
            17, CompareOp::LESS_EQUAL, TacType::FLOAT,
            floatTemp(4), floatTemp(3), {}});
    entry.instructions.push_back(
        CompareInstruction{
            18, CompareOp::GREATER, TacType::INT,
            intTemp(0), intTemp(2), {}});
    entry.instructions.push_back(
        CompareInstruction{
            19, CompareOp::GREATER_EQUAL, TacType::INT,
            intTemp(0), intTemp(2), {}});
    entry.instructions.push_back(
        AssignInstruction{
            TacTarget{TacType::INT, TempRef{20}},
            intTemp(0), {}});
    entry.instructions.push_back(
        CallInstruction{
            21, TacType::INT, 3, {TempRef{20}}, {}});
    entry.instructions.push_back(
        AssignInstruction{
            TacTarget{TacType::INT, TempRef{22}},
            intTemp(0), {}});
    entry.instructions.push_back(
        CallInstruction{
            std::nullopt, TacType::VOID, 5,
            {TempRef{22}}, {}});
    entry.instructions.push_back(
        BranchInstruction{intTemp(14), 1, 2, {}});
    allOps.blocks.push_back(std::move(entry));

    TacBlock jumpBlock;
    jumpBlock.id = 1;
    jumpBlock.instructions.push_back(JumpInstruction{2, {}});
    allOps.blocks.push_back(std::move(jumpBlock));

    TacBlock returnBlock;
    returnBlock.id = 2;
    returnBlock.instructions.push_back(
        ReturnInstruction{std::nullopt, {}});
    allOps.blocks.push_back(std::move(returnBlock));

    TacFunction target;
    target.symbol = 3;
    target.sourceName = "target";
    target.returnType = TacType::INT;
    target.parameters.push_back(
        TacParameter{4, TacType::INT, "q"});
    target.entryBlock = 0;
    target.tempCount = 0;
    target.blocks.push_back(TacBlock{
        0,
        {ReturnInstruction{
            TacOperand{TacType::INT, SymbolRef{4}}, {}}}});

    TacFunction sink;
    sink.symbol = 5;
    sink.sourceName = "sink";
    sink.returnType = TacType::VOID;
    sink.parameters.push_back(
        TacParameter{6, TacType::INT, "r"});
    sink.entryBlock = 0;
    sink.tempCount = 0;
    sink.blocks.push_back(TacBlock{
        0, {ReturnInstruction{std::nullopt, {}}}});

    program.functions.push_back(std::move(allOps));
    program.functions.push_back(std::move(target));
    program.functions.push_back(std::move(sink));

    std::unique_ptr<VerifiedTacProgram> verified =
        verify(program);
    requireGolden(
        *verified,
        "FUNCTION_BEGIN s1 all_ops(int) -> void\n"
        "  PARAM s2 p : int\n"
        "  LOCAL s7 ch : char\n"
        "  BLOCK bb0:\n"
        "    ASSIGN s2, i:-9223372036854775808\n"
        "    ASSIGN s7, c:255\n"
        "    %t0 : int = ASSIGN i:7\n"
        "    %t1 : char = CAST INT_TO_CHAR %t0\n"
        "    %t2 : int = CAST CHAR_TO_INT %t1\n"
        "    %t3 : float = CAST CHAR_TO_FLOAT %t1\n"
        "    %t4 : float = CAST INT_TO_FLOAT %t0\n"
        "    %t5 : int = CAST FLOAT_TO_INT %t4\n"
        "    %t6 : char = CAST FLOAT_TO_CHAR %t3\n"
        "    %t7 : int = UNARY NEG %t0\n"
        "    %t8 : int = UNARY NOT %t1\n"
        "    %t9 : int = BINARY ADD %t0, %t2\n"
        "    %t10 : int = BINARY SUB %t0, %t2\n"
        "    %t11 : float = BINARY MUL %t4, %t3\n"
        "    %t12 : float = BINARY DIV %t4, %t3\n"
        "    %t13 : int = BINARY MOD %t0, %t2\n"
        "    %t14 : int = COMPARE EQ %t0, %t2\n"
        "    %t15 : int = COMPARE NE %t0, %t2\n"
        "    %t16 : int = COMPARE LT %t4, %t3\n"
        "    %t17 : int = COMPARE LE %t4, %t3\n"
        "    %t18 : int = COMPARE GT %t0, %t2\n"
        "    %t19 : int = COMPARE GE %t0, %t2\n"
        "    %t20 : int = ASSIGN %t0\n"
        "    %t21 : int = CALL s3(%t20)\n"
        "    %t22 : int = ASSIGN %t0\n"
        "    CALL s5(%t22)\n"
        "    BRANCH %t14, bb1, bb2\n"
        "  BLOCK bb1:\n"
        "    JUMP bb2\n"
        "  BLOCK bb2:\n"
        "    RETURN\n"
        "FUNCTION_END s1\n"
        "FUNCTION_BEGIN s3 target(int) -> int\n"
        "  PARAM s4 q : int\n"
        "  BLOCK bb0:\n"
        "    RETURN s4\n"
        "FUNCTION_END s3\n"
        "FUNCTION_BEGIN s5 sink(int) -> void\n"
        "  PARAM s6 r : int\n"
        "  BLOCK bb0:\n"
        "    RETURN\n"
        "FUNCTION_END s5\n",
        "all instructions and casts");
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
        {"empty program golden", testEmptyProgramGolden},
        {"generated global golden",
         testGeneratedGlobalGolden},
        {"boundary constants golden",
         testBoundaryConstantsGolden},
        {"generated arithmetic golden",
         testGeneratedArithmeticGolden},
        {"generated calls and types golden",
         testGeneratedCallsAndTypesGolden},
        {"generated loop golden",
         testGeneratedLoopGolden},
        {"generated array declarations golden",
         testGeneratedArrayDeclarationsGolden},
        {"generated array access golden",
         testGeneratedArrayAccessGolden},
        {"structured array instructions golden",
         testStructuredArrayInstructionsGolden},
        {"generated loop arrays golden",
         testGeneratedLoopArraysGolden},
        {"all instructions and casts golden",
         testAllInstructionsAndCastsGolden}
    };

    int passed = 0;
    int failed = 0;
    for (const TestCase &test : tests)
    {
        try
        {
            test.function();
            ++passed;
            std::cout << "PASS cfront TAC printer: "
                      << test.name << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront TAC printer: "
                      << test.name << ": "
                      << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, "
              << passed << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
