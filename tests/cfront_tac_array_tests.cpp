#include "cfront/parser.hpp"
#include "cfront/semantic_analyzer.hpp"
#include "cfront/tac_generator.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <iostream>
#include <memory>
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

struct Fixture
{
    ParseResult parsed;
    SemanticResult semantic;
    std::unique_ptr<TacProgram> program;
    DiagnosticList generationDiagnostics;
};

Fixture compileSource(const std::string &source, bool generate = true)
{
    ParseResult parsed = Parser(source).parse();
    if (parsed.hasErrors())
        throw Failure("parse failed: " + parsed.diagnostics.front().code);

    SemanticAnalyzer analyzer;
    SemanticResult semantic = analyzer.analyze(*parsed.translationUnit);

    Fixture fixture{
        std::move(parsed), std::move(semantic), nullptr, {}};
    if (!generate || !fixture.semantic.success)
        return fixture;

    TacGenerator generator;
    TacGenerationResult result = generator.generate(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
    fixture.generationDiagnostics = result.diagnostics();
    if (result.succeeded())
        fixture.program = result.takeProgram();
    return fixture;
}

void requireGenerated(const Fixture &fixture, const std::string &label)
{
    if (!fixture.semantic.success || !fixture.semantic.diagnostics.empty())
        throw Failure(label + ": semantic analysis failed");
    if (!fixture.program)
    {
        std::string codes;
        for (const Diagnostic &diagnostic : fixture.generationDiagnostics)
            codes += diagnostic.code + " ";
        throw Failure(label + ": generation failed: " + codes);
    }
}

void requireDiagnostic(
    const DiagnosticList &diagnostics, const std::string &code,
    const std::string &label)
{
    for (const Diagnostic &diagnostic : diagnostics)
    {
        if (diagnostic.code == code)
            return;
    }
    throw Failure(label + ": missing diagnostic " + code);
}

template <typename T>
const T &asNode(const AstNode *node, const std::string &label)
{
    const T *typed = dynamic_cast<const T *>(node);
    if (typed == nullptr)
        throw Failure(label + ": unexpected AST node");
    return *typed;
}

const TacFunction &functionNamed(
    const TacProgram &program, const std::string &name)
{
    for (const TacFunction &function : program.functions)
    {
        if (function.sourceName == name)
            return function;
    }
    throw Failure("missing function " + name);
}

const TacSymbolInfo &symbolNamed(
    const TacProgram &program, const std::string &name)
{
    for (const TacSymbolInfo &symbol : program.symbols)
    {
        if (symbol.sourceName == name)
            return symbol;
    }
    throw Failure("missing symbol " + name);
}

bool sameSpan(const SourceSpan &left, const SourceSpan &right)
{
    return left.start.byteOffset == right.start.byteOffset &&
           left.end.byteOffset == right.end.byteOffset;
}

std::vector<std::pair<BlockId, std::size_t>> zeroLocations(
    const TacFunction &function, SymbolId array)
{
    std::vector<std::pair<BlockId, std::size_t>> locations;
    for (const TacBlock &block : function.blocks)
    {
        for (std::size_t index = 0;
             index < block.instructions.size(); ++index)
        {
            const auto *zero = std::get_if<ArrayZeroInstruction>(
                &block.instructions[index]);
            if (zero != nullptr && zero->array == array)
                locations.emplace_back(block.id, index);
        }
    }
    return locations;
}

std::vector<std::size_t> instructionIndicesMatching(
    const TacBlock &block,
    const std::function<bool(const TacInstruction &)> &predicate)
{
    std::vector<std::size_t> result;
    for (std::size_t index = 0; index < block.instructions.size(); ++index)
    {
        if (predicate(block.instructions[index]))
            result.push_back(index);
    }
    return result;
}

void testArrayMetadataAndZeroInitialization()
{
    Fixture fixture = compileSource(
        "int gi[3];\n"
        "float gf[2];\n"
        "char gc[4];\n"
        "int f(int i) {\n"
        "  int li[2];\n"
        "  float lf[3];\n"
        "  char lc[4];\n"
        "  { int nested[1]; }\n"
        "  li[i] = i;\n"
        "  return li[i];\n"
        "}\n"
        "int h() {\n"
        "  return 0;\n"
        "  int dead[1];\n"
        "}\n");
    requireGenerated(fixture, "array metadata and zero");
    const TacProgram &program = *fixture.program;

    const TacSymbolInfo &gi = symbolNamed(program, "gi");
    const TacSymbolInfo &gf = symbolNamed(program, "gf");
    const TacSymbolInfo &gc = symbolNamed(program, "gc");
    check(gi.type == TacType::INT && gi.arrayLength == 3U &&
              gf.type == TacType::FLOAT && gf.arrayLength == 2U &&
              gc.type == TacType::CHAR && gc.arrayLength == 4U,
          "global array Symbol metadata mismatch");
    check(program.globals.size() == 3 &&
              std::holds_alternative<ArrayZeroInitializer>(
                  program.globals[0].initializer) &&
              std::holds_alternative<ArrayZeroInitializer>(
                  program.globals[1].initializer) &&
              std::holds_alternative<ArrayZeroInitializer>(
                  program.globals[2].initializer),
          "global arrays must carry ArrayZeroInitializer in order");

    const FunctionDefinition &fAst = asNode<FunctionDefinition>(
        fixture.parsed.translationUnit->declarations[3].get(), "array f");
    const TacFunction &f = functionNamed(program, "f");
    check(f.locals.size() == 4,
          "function local array metadata count mismatch");
    const SymbolId liId = symbolNamed(program, "li").id;
    const SymbolId lfId = symbolNamed(program, "lf").id;
    const SymbolId lcId = symbolNamed(program, "lc").id;
    const SymbolId nestedId = symbolNamed(program, "nested").id;
    check(symbolNamed(program, "li").arrayLength == 2U &&
              symbolNamed(program, "lf").arrayLength == 3U &&
              symbolNamed(program, "lc").arrayLength == 4U &&
              symbolNamed(program, "nested").arrayLength == 1U,
          "local array lengths must use authoritative Symbol metadata");

    const TacBlock &entry = f.blocks[0];
    check(entry.instructions.size() >= 4 &&
              std::get<ArrayZeroInstruction>(entry.instructions[0]).array ==
                  liId &&
              std::get<ArrayZeroInstruction>(entry.instructions[1]).array ==
                  lfId &&
              std::get<ArrayZeroInstruction>(entry.instructions[2]).array ==
                  lcId &&
              std::get<ArrayZeroInstruction>(entry.instructions[3]).array ==
                  nestedId,
          "local arrays must zero at declaration execution order");
    const VariableDeclarationStatement &liDeclaration =
        asNode<VariableDeclarationStatement>(
            fAst.body->statements[0].get(), "li declaration");
    check(sameSpan(
              std::get<ArrayZeroInstruction>(entry.instructions[0]).span,
              liDeclaration.span),
          "ARRAY_ZERO must retain the declaration SourceSpan");

    const TacFunction &h = functionNamed(program, "h");
    const TacSymbolInfo &dead = symbolNamed(program, "dead");
    check(dead.arrayLength == 1U &&
              zeroLocations(h, dead.id).empty() &&
              h.blocks[0].instructions.size() == 1 &&
              std::holds_alternative<ReturnInstruction>(
                  h.blocks[0].instructions[0]),
          "unreachable local array declaration must not emit ARRAY_ZERO");
}

void testArrayLoadStoreTypesAndIndices()
{
    Fixture fixture = compileSource(
        "int ii[2];\n"
        "float ff[2];\n"
        "char cc[2];\n"
        "void f(char ci, int i) {\n"
        "  ii[ci] = 7;\n"
        "  ff[i] = 2;\n"
        "  cc[i + 1] = 'x';\n"
        "  int a = ii[ci];\n"
        "  float b = ff[i];\n"
        "  char c = cc[i + 1];\n"
        "}\n");
    requireGenerated(fixture, "array load/store types");
    const TacProgram &program = *fixture.program;
    const TacFunction &f = functionNamed(program, "f");
    const TacBlock &entry = f.blocks[0];
    const SymbolId iiId = symbolNamed(program, "ii").id;
    const SymbolId ffId = symbolNamed(program, "ff").id;
    const SymbolId ccId = symbolNamed(program, "cc").id;

    const auto stores = instructionIndicesMatching(
        entry, [](const TacInstruction &instruction) {
            return std::holds_alternative<ArrayStoreInstruction>(instruction);
        });
    const auto loads = instructionIndicesMatching(
        entry, [](const TacInstruction &instruction) {
            return std::holds_alternative<ArrayLoadInstruction>(instruction);
        });
    check(stores.size() == 3 && loads.size() == 3,
          "expected three array stores and three array loads");

    const ArrayStoreInstruction &intStore =
        std::get<ArrayStoreInstruction>(entry.instructions[stores[0]]);
    const ArrayStoreInstruction &floatStore =
        std::get<ArrayStoreInstruction>(entry.instructions[stores[1]]);
    const ArrayStoreInstruction &charStore =
        std::get<ArrayStoreInstruction>(entry.instructions[stores[2]]);
    check(intStore.array == iiId && intStore.value.type == TacType::INT &&
              floatStore.array == ffId &&
              floatStore.value.type == TacType::FLOAT &&
              charStore.array == ccId &&
              charStore.value.type == TacType::CHAR,
          "array store element types mismatch");
    check(intStore.index.type == TacType::INT &&
              floatStore.index.type == TacType::INT &&
              charStore.index.type == TacType::INT,
          "all stored indices must be converted to INT");

    const TempId charIndexTemp =
        std::get<TempRef>(intStore.index.storage).id;
    bool charCastFound = false;
    for (std::size_t i = 0; i < stores[0]; ++i)
    {
        if (const auto *cast =
                std::get_if<CastInstruction>(&entry.instructions[i]))
        {
            if (cast->result == charIndexTemp &&
                cast->kind == CastKind::CHAR_TO_INT)
                charCastFound = true;
        }
    }
    check(charCastFound,
          "char array index must be lowered through CHAR_TO_INT Temp");

    const TempId snapshotIndex =
        std::get<TempRef>(floatStore.index.storage).id;
    bool snapshotFound = false;
    for (std::size_t i = 0; i < stores[1]; ++i)
    {
        if (const auto *assign =
                std::get_if<AssignInstruction>(&entry.instructions[i]))
        {
            if (std::holds_alternative<TempRef>(assign->target.storage) &&
                std::get<TempRef>(assign->target.storage).id ==
                    snapshotIndex &&
                std::holds_alternative<SymbolRef>(assign->source.storage))
                snapshotFound = true;
        }
    }
    check(snapshotFound,
          "mutable Symbol index must be snapshotted before RHS lowering");

    for (std::size_t i = 0; i < stores.size(); ++i)
    {
        const ArrayStoreInstruction &store =
            std::get<ArrayStoreInstruction>(entry.instructions[stores[i]]);
        check(stores[i] + 1 < entry.instructions.size(),
              "missing array assignment result instruction");
        const AssignInstruction &snapshot =
            std::get<AssignInstruction>(
                entry.instructions[stores[i] + 1]);
        check(std::holds_alternative<TempRef>(snapshot.target.storage) &&
                  snapshot.target.type == store.value.type &&
                  snapshot.source.type == store.value.type &&
                  sameSpan(snapshot.span, store.span),
              "array assignment result Temp must follow ARRAY_STORE");
    }

    const std::vector<TacType> expectedLoadTypes{
        TacType::INT, TacType::FLOAT, TacType::CHAR};
    const std::vector<SymbolId> expectedLoadArrays{iiId, ffId, ccId};
    for (std::size_t i = 0; i < loads.size(); ++i)
    {
        const ArrayLoadInstruction &load =
            std::get<ArrayLoadInstruction>(entry.instructions[loads[i]]);
        check(load.array == expectedLoadArrays[i] &&
                  load.resultType == expectedLoadTypes[i] &&
                  load.index.type == TacType::INT,
              "ARRAY_LOAD metadata mismatch");
    }
}

void testArrayEvaluationOrderAndSourceSpans()
{
    Fixture fixture = compileSource(
        "int counter;\n"
        "int nextIndex() { return 1; }\n"
        "int bump() { counter = counter + 1; return 9; }\n"
        "int arr[4];\n"
        "int f(int idx) {\n"
        "  arr[nextIndex()] = bump();\n"
        "  arr[idx] = bump();\n"
        "  return arr[idx];\n"
        "}\n");
    requireGenerated(fixture, "array evaluation order");
    const TacProgram &program = *fixture.program;
    const TacFunction &f = functionNamed(program, "f");
    const TacBlock &entry = f.blocks[0];
    const SymbolId nextIndexId = symbolNamed(program, "nextIndex").id;
    const SymbolId bumpId = symbolNamed(program, "bump").id;
    const SymbolId arrId = symbolNamed(program, "arr").id;

    const auto calls = instructionIndicesMatching(
        entry, [](const TacInstruction &instruction) {
            return std::holds_alternative<CallInstruction>(instruction);
        });
    const auto stores = instructionIndicesMatching(
        entry, [](const TacInstruction &instruction) {
            return std::holds_alternative<ArrayStoreInstruction>(instruction);
        });
    check(calls.size() == 3 && stores.size() == 2,
          "unexpected call/store counts in array assignment");

    const CallInstruction &indexCall =
        std::get<CallInstruction>(entry.instructions[calls[0]]);
    const CallInstruction &firstRhsCall =
        std::get<CallInstruction>(entry.instructions[calls[1]]);
    const CallInstruction &secondRhsCall =
        std::get<CallInstruction>(entry.instructions[calls[2]]);
    check(indexCall.targetFunction == nextIndexId &&
              firstRhsCall.targetFunction == bumpId &&
              secondRhsCall.targetFunction == bumpId &&
              calls[0] < calls[1] && calls[1] < stores[0],
          "index must evaluate before RHS and ARRAY_STORE");

    const ArrayStoreInstruction &firstStore =
        std::get<ArrayStoreInstruction>(entry.instructions[stores[0]]);
    check(firstStore.array == arrId &&
              std::get<TempRef>(firstStore.index.storage).id ==
                  *indexCall.result &&
              std::get<TempRef>(firstStore.value.storage).id ==
                  *firstRhsCall.result,
          "store must consume evaluated index and RHS Temp results");

    bool snapshotBeforeSecondRhs = false;
    for (std::size_t i = calls[1] + 1; i < calls[2]; ++i)
    {
        if (std::holds_alternative<AssignInstruction>(
                entry.instructions[i]))
            snapshotBeforeSecondRhs = true;
    }
    const ArrayStoreInstruction &secondStore =
        std::get<ArrayStoreInstruction>(entry.instructions[stores[1]]);
    check(snapshotBeforeSecondRhs && calls[2] < stores[1] &&
              std::get<TempRef>(secondStore.value.storage).id ==
                  *secondRhsCall.result,
          "second assignment must snapshot Symbol index before RHS call");
    check(stores[0] + 1 < entry.instructions.size() &&
              stores[1] + 1 < entry.instructions.size() &&
              std::holds_alternative<AssignInstruction>(
                  entry.instructions[stores[0] + 1]) &&
              std::holds_alternative<AssignInstruction>(
                  entry.instructions[stores[1] + 1]),
          "assignment result Temp must be emitted after each store");

    const FunctionDefinition &fAst = asNode<FunctionDefinition>(
        fixture.parsed.translationUnit->declarations[4].get(), "order f");
    const ExpressionStatement &firstStatement =
        asNode<ExpressionStatement>(
            fAst.body->statements[0].get(), "first array assignment");
    const AssignmentExpression &firstAssignment =
        asNode<AssignmentExpression>(
            firstStatement.expression.get(), "first array assignment");
    check(sameSpan(firstStore.span, firstAssignment.span),
          "ARRAY_STORE must preserve assignment SourceSpan");

    const ReturnStatement &returned = asNode<ReturnStatement>(
        fAst.body->statements[2].get(), "array load return");
    const SubscriptExpression &returnSubscript =
        asNode<SubscriptExpression>(
            returned.value.get(), "array load return");
    bool loadSpanFound = false;
    for (const TacInstruction &instruction : entry.instructions)
    {
        if (const auto *load = std::get_if<ArrayLoadInstruction>(&instruction))
        {
            if (sameSpan(load->span, returnSubscript.span))
                loadSpanFound = true;
        }
    }
    check(loadSpanFound, "ARRAY_LOAD must preserve subscript SourceSpan");
}

void testArrayInitializationInLoopsAndCalls()
{
    Fixture fixture = compileSource(
        "int f(int n) {\n"
        "  int before[1];\n"
        "  for (int initArray[2]; n > 0; n = n - 1) {\n"
        "    int bodyArray[2];\n"
        "    while (n > 0) {\n"
        "      int innerArray[1];\n"
        "      break;\n"
        "    }\n"
        "  }\n"
        "  return before[0];\n"
        "}\n"
        "int main() {\n"
        "  f(0);\n"
        "  f(1);\n"
        "  return 0;\n"
        "}\n");
    requireGenerated(fixture, "loop array initialization");
    const TacProgram &program = *fixture.program;
    const TacFunction &f = functionNamed(program, "f");

    const SymbolId initId = symbolNamed(program, "initArray").id;
    const SymbolId bodyId = symbolNamed(program, "bodyArray").id;
    const SymbolId innerId = symbolNamed(program, "innerArray").id;
    const auto initZero = zeroLocations(f, initId);
    const auto bodyZero = zeroLocations(f, bodyId);
    const auto innerZero = zeroLocations(f, innerId);
    check(initZero.size() == 1 && bodyZero.size() == 1 &&
              innerZero.size() == 1,
          "each array declaration must emit one static ARRAY_ZERO");
    check(initZero[0].first == f.entryBlock &&
              bodyZero[0].first != initZero[0].first &&
              innerZero[0].first != bodyZero[0].first,
          "for init, loop body and nested loop declarations must be in "
          "different execution blocks");

    const TacBlock &preheader = f.blocks[initZero[0].first];
    check(std::holds_alternative<JumpInstruction>(
              preheader.instructions.back()),
          "for initializer block must terminate into condition");
    const JumpInstruction &jump =
        std::get<JumpInstruction>(preheader.instructions.back());
    check(jump.target != initZero[0].first,
          "loop back edge must not return through for preheader");

    const TacFunction &mainFunction = functionNamed(program, "main");
    const SymbolId fId = symbolNamed(program, "f").id;
    const TacBlock &mainEntry = mainFunction.blocks[0];
    const auto calls = instructionIndicesMatching(
        mainEntry, [&](const TacInstruction &instruction) {
            const auto *call = std::get_if<CallInstruction>(&instruction);
            return call != nullptr && call->targetFunction == fId;
        });
    check(calls.size() == 2,
          "main must contain both calls to the array function");
    check(initZero.size() == 1 && bodyZero.size() == 1 &&
              innerZero.size() == 1,
          "local array zeroing remains in callee and executes per call");
}

void testNoArrayOutputCompatibility()
{
    Fixture fixture = compileSource(
        "int g = 2;\n"
        "float h;\n"
        "int add(int a, int b) { int c = a + b; return c; }\n"
        "int main() { return add(g, 1); }\n");
    requireGenerated(fixture, "no-array compatibility");
    const TacProgram &program = *fixture.program;
    for (const TacSymbolInfo &symbol : program.symbols)
        check(!symbol.arrayLength.has_value(),
              "v1.0 symbols must not gain array metadata");
    for (const TacGlobal &global : program.globals)
        check(std::holds_alternative<TacConstant>(global.initializer),
              "v1.0 global must retain scalar initializer");
    for (const TacFunction &function : program.functions)
    {
        for (const TacBlock &block : function.blocks)
        {
            for (const TacInstruction &instruction : block.instructions)
                check(instruction.index() < 9,
                      "v1.0 program must not contain array instructions");
        }
    }
}

void testSemanticFailureAndGeneratorAtomicity()
{
    Fixture semanticFailure = compileSource(
        "int bad[0];\nint main() { return bad[0]; }\n");
    check(!semanticFailure.semantic.success &&
              semanticFailure.semantic.model == nullptr &&
              semanticFailure.program == nullptr,
          "invalid array semantics must not publish a TacProgram");
    requireDiagnostic(
        semanticFailure.semantic.diagnostics,
        "E_SEM_ARRAY_LENGTH_RANGE", "invalid array length");

    Fixture fixture = compileSource(
        "int values[2];\n"
        "int main() { return values[0]; }\n",
        false);
    check(fixture.semantic.success && fixture.semantic.model != nullptr,
          "valid array source for generator failure fixture");
    const auto declaration = fixture.parsed.translationUnit->declarations[0].get();
    const VariableDeclaration &arrayDeclaration =
        asNode<VariableDeclaration>(declaration, "tampered array");
    const SymbolId arrayId =
        *fixture.semantic.model->declarationSymbol(arrayDeclaration);
    fixture.semantic.model->symbolTable().symbol(arrayId)
        .type.arrayLength = 0;

    TacGenerator generator;
    TacGenerationResult result = generator.generate(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
    check(!result.succeeded() && result.program() == nullptr &&
              result.takeProgram() == nullptr,
          "generator failure must not expose a partial TacProgram");
    requireDiagnostic(
        result.diagnostics(), "E_TAC_INVALID_SYMBOL_METADATA",
        "tampered array metadata");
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
        {"array metadata and zero initialization",
         testArrayMetadataAndZeroInitialization},
        {"array load/store types and indices",
         testArrayLoadStoreTypesAndIndices},
        {"array evaluation order and spans",
         testArrayEvaluationOrderAndSourceSpans},
        {"array initialization in loops and calls",
         testArrayInitializationInLoopsAndCalls},
        {"no-array output compatibility",
         testNoArrayOutputCompatibility},
        {"semantic failure and generator atomicity",
         testSemanticFailureAndGeneratorAtomicity}
    };

    int passed = 0;
    int failed = 0;
    for (const TestCase &test : tests)
    {
        try
        {
            test.function();
            ++passed;
            std::cout << "PASS cfront TAC array: " << test.name << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront TAC array: " << test.name
                      << ": " << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, " << passed
              << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
