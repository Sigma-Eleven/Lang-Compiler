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
    SemanticResult semantic =
        analyzer.analyze(*parsed.translationUnit);
    check(semantic.success && semantic.model != nullptr &&
              !semantic.hasErrors(),
          "fixture source failed semantic analysis");
    return Fixture{std::move(parsed), std::move(semantic)};
}

TacType expectedTacType(SemanticType type)
{
    switch (type.kind)
    {
    case SemanticTypeKind::INT: return TacType::INT;
    case SemanticTypeKind::FLOAT: return TacType::FLOAT;
    case SemanticTypeKind::CHAR: return TacType::CHAR;
    case SemanticTypeKind::VOID: return TacType::VOID;
    case SemanticTypeKind::ERROR: break;
    }
    throw Failure("fixture contains an error SemanticType");
}

const TacSymbolInfo &tacSymbol(const TacProgram &program, SymbolId id)
{
    for (const TacSymbolInfo &symbol : program.symbols)
    {
        if (symbol.id == id)
            return symbol;
    }
    throw Failure("TacProgram is missing SymbolId " + std::to_string(id));
}

const FunctionDefinition &functionAt(
    const TranslationUnit &unit, std::size_t declarationIndex)
{
    const auto *definition = dynamic_cast<const FunctionDefinition *>(
        unit.declarations.at(declarationIndex).get());
    check(definition != nullptr, "declaration is not a FunctionDefinition");
    return *definition;
}

FunctionDefinition &functionAt(
    TranslationUnit &unit, std::size_t declarationIndex)
{
    auto *definition = dynamic_cast<FunctionDefinition *>(
        unit.declarations.at(declarationIndex).get());
    check(definition != nullptr, "declaration is not a FunctionDefinition");
    return *definition;
}

void collectLocalNodes(
    const Statement &statement,
    std::vector<const VariableDeclaration *> &declarations)
{
    if (const auto *block =
            dynamic_cast<const BlockStatement *>(&statement))
    {
        for (const StatementPtr &child : block->statements)
            collectLocalNodes(*child, declarations);
        return;
    }
    if (const auto *local =
            dynamic_cast<const VariableDeclarationStatement *>(&statement))
    {
        declarations.push_back(local->declaration.get());
        return;
    }
    if (const auto *selection =
            dynamic_cast<const IfStatement *>(&statement))
    {
        collectLocalNodes(*selection->thenBranch, declarations);
        if (selection->elseBranch)
            collectLocalNodes(*selection->elseBranch, declarations);
        return;
    }
    if (const auto *loop =
            dynamic_cast<const WhileStatement *>(&statement))
    {
        collectLocalNodes(*loop->body, declarations);
        return;
    }
    if (const auto *loop =
            dynamic_cast<const DoWhileStatement *>(&statement))
    {
        collectLocalNodes(*loop->body, declarations);
        return;
    }
    if (const auto *loop =
            dynamic_cast<const ForStatement *>(&statement))
    {
        if (loop->initializer.kind ==
                ForInitializer::Kind::DECLARATION &&
            loop->initializer.declaration)
            declarations.push_back(loop->initializer.declaration.get());
        collectLocalNodes(*loop->body, declarations);
        return;
    }
    if (dynamic_cast<const ExpressionStatement *>(&statement) != nullptr ||
        dynamic_cast<const EmptyStatement *>(&statement) != nullptr ||
        dynamic_cast<const BreakStatement *>(&statement) != nullptr ||
        dynamic_cast<const ContinueStatement *>(&statement) != nullptr ||
        dynamic_cast<const ReturnStatement *>(&statement) != nullptr)
        return;

    throw Failure("test traversal encountered unsupported statement");
}

std::vector<const VariableDeclaration *> localNodes(
    const FunctionDefinition &definition)
{
    std::vector<const VariableDeclaration *> declarations;
    if (definition.body)
        collectLocalNodes(*definition.body, declarations);
    return declarations;
}

const VariableDeclaration &localNamed(
    const FunctionDefinition &definition, const std::string &name,
    std::size_t occurrence = 0)
{
    std::size_t seen = 0;
    for (const VariableDeclaration *declaration :
         localNodes(definition))
    {
        if (declaration->name != name)
            continue;
        if (seen == occurrence)
            return *declaration;
        ++seen;
    }
    throw Failure("local declaration not found: " + name);
}

std::unique_ptr<VariableDeclaration> makeVariableDeclaration(
    const std::string &name, const SourceSpan &sourceSpan)
{
    return std::make_unique<VariableDeclaration>(
        TypeSpecifier{TypeSpecifierKind::INT, sourceSpan},
        name, sourceSpan, nullptr, sourceSpan);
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

bool hasDiagnostic(const TacGenerationResult &result, const char *code)
{
    return findDiagnostic(result.diagnostics(), code) != nullptr;
}

void requireFailureWithoutProgram(
    TacGenerationResult &result, const char *code,
    const std::string &label);

void requireInvalidAst(
    Fixture &fixture, const SourceSpan &expectedSpan,
    const std::string &label)
{
    detail::GenerationContext context(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
    check(!context.buildMetadata(),
          label + ": malformed AST was accepted");

    bool located = false;
    for (const Diagnostic &diagnostic : context.diagnostics())
    {
        if (diagnostic.code == "E_TAC_INVALID_AST" &&
            diagnostic.severity == DiagnosticSeverity::Error &&
            sameSpan(diagnostic.span, expectedSpan))
        {
            located = true;
            break;
        }
    }
    check(located, label + ": missing or mislocated invalid-AST diagnostic");

    TacGenerationResult result = context.finish();
    requireFailureWithoutProgram(result, "E_TAC_INVALID_AST", label);
}

using ForInitializerMutation = void (*)(ForInitializer &);

void checkForInitializerMutation(
    std::string source, ForInitializerMutation mutate,
    const std::string &label)
{
    Fixture fixture = analyzeSource(std::move(source));
    FunctionDefinition &definition =
        functionAt(*fixture.parsed.translationUnit, 0);
    auto *loop = dynamic_cast<ForStatement *>(
        definition.body->statements.at(0).get());
    check(loop != nullptr, label + ": fixture is not a ForStatement");
    const SourceSpan expectedSpan = loop->initializer.span;
    mutate(loop->initializer);
    requireInvalidAst(fixture, expectedSpan, label);
}

void requireFailureWithoutProgram(
    TacGenerationResult &result, const char *code,
    const std::string &label)
{
    check(!result.succeeded() && !static_cast<bool>(result) &&
              result.program() == nullptr &&
              result.takeProgram() == nullptr &&
              hasDiagnostic(result, code),
          label + ": result did not fail atomically with expected code");
}

std::uint64_t bitsOf(double value)
{
    return floatConstantFromDouble(value).binary64Bits;
}

void testEmptyTranslationUnit()
{
    Fixture fixture = analyzeSource("");
    TacGenerator generator;
    TacGenerationResult result = generator.generate(
        *fixture.parsed.translationUnit, *fixture.semantic.model);

    check(result.succeeded() && result.program() != nullptr &&
              result.diagnostics().empty(),
          "empty translation unit did not succeed");
    check(result.program()->symbols.empty() &&
              result.program()->globals.empty() &&
              result.program()->functions.empty(),
          "empty translation unit produced non-empty TAC metadata");
}

void testGlobalMetadataAndInitializers()
{
    Fixture fixture = analyzeSource(
        "int zero_int;\n"
        "char zero_char;\n"
        "float zero_float;\n"
        "int from_char = 'A';\n"
        "float float_from_char = 'B';\n"
        "float float_from_int = 16777217;\n"
        "int explicit_int = 1 + 2;\n"
        "char explicit_char = 'Z';\n"
        "float negative_zero = -0.0;\n");
    TacGenerator generator;
    TacGenerationResult result = generator.generate(
        *fixture.parsed.translationUnit, *fixture.semantic.model);

    check(result.succeeded() && result.program() != nullptr,
          "global-only translation unit did not succeed");
    const TacProgram &program = *result.program();
    check(program.symbols.size() == 9 && program.globals.size() == 9 &&
              program.functions.empty(),
          "global metadata counts mismatch");
    for (std::size_t i = 0; i < 9; ++i)
        check(program.symbols[i].id == i + 1 &&
                  program.symbols[i].kind == SymbolKind::GLOBAL_VARIABLE,
              "global Symbol metadata order or kind mismatch");

    const auto integerAt = [&](std::size_t index) -> std::int64_t {
        const TacGlobalInitializer &initializer =
            program.globals[index].initializer;
        check(std::holds_alternative<TacConstant>(initializer) &&
                  std::holds_alternative<IntConstant>(
                      std::get<TacConstant>(initializer)),
              "expected integer global initializer");
        return std::get<IntConstant>(
            std::get<TacConstant>(initializer)).value;
    };
    const auto charAt = [&](std::size_t index) -> std::uint8_t {
        const TacGlobalInitializer &initializer =
            program.globals[index].initializer;
        check(std::holds_alternative<TacConstant>(initializer) &&
                  std::holds_alternative<CharConstant>(
                      std::get<TacConstant>(initializer)),
              "expected char global initializer");
        return std::get<CharConstant>(
            std::get<TacConstant>(initializer)).value;
    };
    const auto floatBitsAt = [&](std::size_t index) -> std::uint64_t {
        const TacGlobalInitializer &initializer =
            program.globals[index].initializer;
        check(std::holds_alternative<TacConstant>(initializer) &&
                  std::holds_alternative<FloatConstant>(
                      std::get<TacConstant>(initializer)),
              "expected float global initializer");
        return std::get<FloatConstant>(
            std::get<TacConstant>(initializer)).binary64Bits;
    };

    check(integerAt(0) == 0, "int zero initialization mismatch");
    check(charAt(1) == 0, "char zero initialization mismatch");
    check(floatBitsAt(2) == 0, "float zero initialization is not positive zero");
    check(integerAt(3) == 65, "CHAR_TO_INT materialization mismatch");
    check(floatBitsAt(4) == bitsOf(66.0),
          "CHAR_TO_FLOAT materialization mismatch");
    check(floatBitsAt(5) == bitsOf(static_cast<double>(16777217LL)),
          "INT_TO_FLOAT materialization mismatch");
    check(integerAt(6) == 3, "explicit integer constant mismatch");
    check(charAt(7) == 90, "explicit char constant mismatch");
    check(floatBitsAt(8) == 0x8000000000000000ULL,
          "negative-zero binary64 bits were not preserved");
}

void testPrototypesAndStableOrdering()
{
    Fixture fixture = analyzeSource(
        "int g_two = 2;\n"
        "int proto_a(int x, char c);\n"
        "float g_one = 1;\n"
        "void proto_b(void);\n"
        "int proto_c();\n"
        "int g_three;\n");
    TacGenerator generator;
    TacGenerationResult result = generator.generate(
        *fixture.parsed.translationUnit, *fixture.semantic.model);

    check(result.succeeded() && result.program() != nullptr,
          "prototype-only translation unit did not succeed");
    const TacProgram &program = *result.program();
    check(program.globals.size() == 3 && program.functions.empty(),
          "prototypes must not create TacFunction entries");

    const auto &declarations = fixture.parsed.translationUnit->declarations;
    const SymbolId twoId = *fixture.semantic.model->declarationSymbol(
        *declarations[0]);
    const SymbolId protoAId = *fixture.semantic.model->declarationSymbol(
        *declarations[1]);
    const SymbolId oneId = *fixture.semantic.model->declarationSymbol(
        *declarations[2]);
    const SymbolId protoBId = *fixture.semantic.model->declarationSymbol(
        *declarations[3]);
    const SymbolId protoCId = *fixture.semantic.model->declarationSymbol(
        *declarations[4]);
    const SymbolId threeId = *fixture.semantic.model->declarationSymbol(
        *declarations[5]);

    check(program.globals[0].symbol == twoId &&
              program.globals[1].symbol == oneId &&
              program.globals[2].symbol == threeId,
          "global metadata does not preserve source declaration order");

    const TacSymbolInfo &protoA = tacSymbol(program, protoAId);
    check(protoA.sourceName == "proto_a" &&
              protoA.kind == SymbolKind::FUNCTION &&
              protoA.type == TacType::INT && !protoA.ownerFunction &&
              !protoA.hasDefinition &&
              protoA.parameterTypes ==
                  std::vector<TacType>{TacType::INT, TacType::CHAR},
          "two-parameter prototype metadata mismatch");

    const TacSymbolInfo &protoB = tacSymbol(program, protoBId);
    check(protoB.sourceName == "proto_b" &&
              protoB.type == TacType::VOID &&
              protoB.parameterTypes.empty() && !protoB.hasDefinition,
          "f(void) must have an empty parameter list");

    const TacSymbolInfo &protoC = tacSymbol(program, protoCId);
    check(protoC.type == TacType::INT && protoC.parameterTypes.empty() &&
              !protoC.hasDefinition,
          "f() must have an empty parameter list");
}

void testFunctionDraftMetadataAndBodyGeneration()
{
    Fixture fixture = analyzeSource(
        "int proto(int value);\n"
        "int global = 5;\n"
        "int proto(int value);\n"
        "int func(int a, char b) {\n"
        "  int x = a;\n"
        "  { int a = 2; int y = a; }\n"
        "  for (int i = 0; i < 1; i = i + 1) { int y = 3; }\n"
        "  return global + x;\n"
        "}\n");
    detail::GenerationContext context(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
    check(context.buildMetadata(), "function metadata extraction failed");
    check(context.hasFunctionDefinitions(),
          "FunctionDefinition was not detected");

    const TacProgram &draft = context.draftProgram();
    const SymbolTable &table = fixture.semantic.model->symbolTable();
    check(draft.symbols.size() == table.symbols().size(),
          "TAC symbol count does not match SymbolTable");
    for (std::size_t i = 0; i < table.symbols().size(); ++i)
    {
        const Symbol &source = table.symbols()[i];
        const TacSymbolInfo &mapped = draft.symbols[i];
        check(mapped.id == source.id &&
                  mapped.sourceName == source.name &&
                  mapped.kind == source.kind &&
                  mapped.type == expectedTacType(source.type) &&
                  mapped.ownerFunction == source.ownerFunction &&
                  mapped.hasDefinition == source.hasDefinition &&
                  mapped.parameterTypes.size() ==
                      source.parameterTypes.size(),
              "TacSymbolInfo does not match SymbolTable entry");
        for (std::size_t j = 0; j < source.parameterTypes.size(); ++j)
            check(mapped.parameterTypes[j] ==
                      expectedTacType(source.parameterTypes[j]),
                  "TacSymbolInfo parameter type mismatch");
    }

    check(draft.functions.size() == 1,
          "function definition metadata count mismatch");
    const FunctionDefinition &definition =
        functionAt(*fixture.parsed.translationUnit, 3);
    const SymbolId functionId =
        *fixture.semantic.model->declarationSymbol(definition);
    const TacFunction &function = draft.functions[0];
    check(function.symbol == functionId &&
              function.sourceName == "func" &&
              function.returnType == TacType::INT &&
              function.entryBlock == 0 && function.tempCount == 0 &&
              function.blocks.empty(),
          "draft function metadata mismatch");

    check(function.parameters.size() == 2,
          "function parameter metadata count mismatch");
    const SymbolId aId = *fixture.semantic.model->declarationSymbol(
        *definition.signature.parameters[0]);
    const SymbolId bId = *fixture.semantic.model->declarationSymbol(
        *definition.signature.parameters[1]);
    check(function.parameters[0].symbol == aId &&
              function.parameters[0].sourceName == "a" &&
              function.parameters[0].type == TacType::INT &&
              function.parameters[1].symbol == bId &&
              function.parameters[1].sourceName == "b" &&
              function.parameters[1].type == TacType::CHAR,
          "function parameters are not in signature order");

    const std::vector<std::string> expectedLocals{
        "x", "a", "y", "i", "y"};
    check(function.locals.size() == expectedLocals.size(),
          "function local metadata count mismatch");
    std::vector<SymbolId> localIds;
    std::size_t symbolIndex = 0;
    for (const Symbol &symbol : table.symbols())
    {
        if (symbol.kind != SymbolKind::LOCAL_VARIABLE ||
            symbol.ownerFunction != functionId)
            continue;
        check(symbolIndex < function.locals.size() &&
                  function.locals[symbolIndex].symbol == symbol.id &&
                  function.locals[symbolIndex].sourceName ==
                      expectedLocals[symbolIndex] &&
                  function.locals[symbolIndex].sourceName == symbol.name &&
                  function.locals[symbolIndex].type ==
                      expectedTacType(symbol.type),
              "local metadata does not follow SymbolTable creation order");
        localIds.push_back(function.locals[symbolIndex].symbol);
        ++symbolIndex;
    }
    check(symbolIndex == expectedLocals.size(),
          "not all local symbols were mapped");
    for (std::size_t i = 0; i < localIds.size(); ++i)
    {
        for (std::size_t j = i + 1; j < localIds.size(); ++j)
            check(localIds[i] != localIds[j],
                  "shadowed locals reused a SymbolId");
    }

    TacGenerationResult result = context.finish();
    check(result.succeeded() && result.program() != nullptr &&
              result.program()->functions.size() == 1 &&
              !result.program()->functions[0].blocks.empty(),
          "function body generation failed after metadata validation");

    TacGenerator generator;
    TacGenerationResult generated = generator.generate(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
    check(generated.succeeded() && generated.program() != nullptr &&
              generated.program()->functions.size() == 1,
          "public generator function body generation failed");
}

void testMultipleDefinitionsFailAtomically()
{
    Fixture fixture = analyzeSource(
        "int first() { return 1; }\n"
        "int second(int x) { return x; }\n");
    FunctionDefinition &second =
        functionAt(*fixture.parsed.translationUnit, 1);
    auto *returned = dynamic_cast<ReturnStatement *>(
        second.body->statements.at(0).get());
    check(returned != nullptr && returned->value,
          "atomic failure fixture is not a return");
    returned->value = std::make_unique<IntegerLiteralExpression>(
        IntegerLiteralValue{7}, span(9000, 100, 1));

    TacGenerator generator;
    TacGenerationResult result = generator.generate(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
    requireFailureWithoutProgram(
        result, "E_TAC_MISSING_EXPRESSION_INFO",
        "multiple function definitions");

    std::size_t failureCount = 0;
    for (const Diagnostic &diagnostic : result.diagnostics())
    {
        if (diagnostic.code == "E_TAC_MISSING_EXPRESSION_INFO")
            ++failureCount;
    }
    check(failureCount == 1,
          "later function failure must stop after its first diagnostic");
}

void testFunctionBuilderAndIndependentIds()
{
    Fixture fixture = analyzeSource(
        "int first() { return 1; }\n"
        "int second(int x) { return x; }\n");
    detail::GenerationContext context(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
    check(context.buildMetadata() &&
              context.draftProgram().functions.size() == 2,
          "function metadata setup for builders failed");
    check(context.draftProgram().functions[0].sourceName == "first" &&
              context.draftProgram().functions[1].sourceName == "second",
          "function metadata does not preserve source definition order");

    detail::FunctionBuilder first(context.draftProgram().functions[0]);
    detail::FunctionBuilder second(context.draftProgram().functions[1]);

    TempId firstTemp0 = 99;
    TempId firstTemp1 = 99;
    TempId secondTemp0 = 99;
    BlockId firstEntry = 99;
    BlockId secondEntry = 99;
    check(first.allocateTemp(firstTemp0) ==
                  detail::FunctionBuildStatus::OK &&
              first.allocateTemp(firstTemp1) ==
                  detail::FunctionBuildStatus::OK &&
              second.allocateTemp(secondTemp0) ==
                  detail::FunctionBuildStatus::OK,
          "TempId allocation failed");
    check(firstTemp0 == 0 && firstTemp1 == 1 && secondTemp0 == 0,
          "TempId counters are not function-local and dense");
    check(first.createEntryBlock(firstEntry) ==
                  detail::FunctionBuildStatus::OK &&
              second.createEntryBlock(secondEntry) ==
                  detail::FunctionBuildStatus::OK,
          "entry block creation failed");
    check(firstEntry == 0 && secondEntry == 0,
          "BlockId counters are not function-local");

    const TacInstruction firstReturn{ReturnInstruction{
        TacOperand{TacType::INT, TacConstant{IntConstant{1}}},
        span(10, 1, 11)}};
    const TacInstruction secondReturn{ReturnInstruction{
        TacOperand{TacType::INT, TacConstant{IntConstant{2}}},
        span(30, 2, 11)}};
    check(first.terminateBlock(firstEntry, firstReturn) ==
                  detail::FunctionBuildStatus::OK &&
              second.terminateBlock(secondEntry, secondReturn) ==
                  detail::FunctionBuildStatus::OK,
          "builder terminator insertion failed");

    TacFunction firstResult;
    TacFunction secondResult;
    check(first.finalize(firstResult) ==
                  detail::FunctionBuildStatus::OK &&
              second.finalize(secondResult) ==
                  detail::FunctionBuildStatus::OK,
          "builder finalization failed");
    check(firstResult.entryBlock == 0 && firstResult.tempCount == 2 &&
              firstResult.blocks.size() == 1 &&
              firstResult.blocks[0].instructions.size() == 1 &&
              secondResult.entryBlock == 0 &&
              secondResult.tempCount == 1 &&
              secondResult.blocks.size() == 1,
          "finalized function structure mismatch");
}

void testIdAllocatorBoundaries()
{
    constexpr std::uint64_t maxId = std::numeric_limits<TempId>::max();
    constexpr std::uint64_t exhaustedCount =
        static_cast<std::uint64_t>(maxId) + 1U;

    detail::TempIdAllocator temps(maxId);
    const std::optional<TempId> lastTemp = temps.allocate();
    check(lastTemp && *lastTemp ==
                          std::numeric_limits<TempId>::max() &&
              temps.count() == exhaustedCount,
          "TempId allocator did not issue UINT32_MAX");
    check(!temps.allocate() && temps.count() == exhaustedCount,
          "TempId allocator wrapped or reused an exhausted ID");

    detail::BlockIdAllocator blocks(exhaustedCount);
    check(!blocks.allocate() && blocks.count() == exhaustedCount,
          "BlockId allocator accepted next == 2^32");

    TacFunction metadata;
    metadata.symbol = 1;
    metadata.sourceName = "sparse";
    metadata.returnType = TacType::VOID;
    detail::FunctionBuilder sparse(
        metadata, maxId, maxId);
    TempId temp = 0;
    BlockId block = 0;
    check(sparse.allocateTemp(temp) ==
                  detail::FunctionBuildStatus::OK &&
              temp == std::numeric_limits<TempId>::max() &&
              sparse.allocateTemp(temp) ==
                  detail::FunctionBuildStatus::TEMP_ID_EXHAUSTED,
          "FunctionBuilder TempId boundary mismatch");
    check(sparse.createBlock(block) ==
                  detail::FunctionBuildStatus::OK &&
              block == std::numeric_limits<BlockId>::max() &&
              sparse.createBlock(block) ==
                  detail::FunctionBuildStatus::BLOCK_ID_EXHAUSTED,
          "FunctionBuilder BlockId boundary mismatch");
    check(std::string(detail::functionBuildDiagnosticCode(
                          detail::FunctionBuildStatus::
                              TEMP_ID_EXHAUSTED)) ==
                  "E_TAC_TEMP_ID_EXHAUSTED" &&
              std::string(detail::functionBuildDiagnosticCode(
                          detail::FunctionBuildStatus::
                              BLOCK_ID_EXHAUSTED)) ==
                  "E_TAC_BLOCK_ID_EXHAUSTED",
          "ID exhaustion diagnostic codes mismatch");
    const std::optional<Diagnostic> exhaustedDiagnostic =
        detail::functionBuildDiagnostic(
            detail::FunctionBuildStatus::TEMP_ID_EXHAUSTED,
            span(2, 1, 3));
    check(exhaustedDiagnostic &&
              exhaustedDiagnostic->code ==
                  "E_TAC_TEMP_ID_EXHAUSTED" &&
              exhaustedDiagnostic->severity ==
                  DiagnosticSeverity::Error &&
              exhaustedDiagnostic->span.start.byteOffset == 2 &&
              !detail::functionBuildDiagnostic(
                  detail::FunctionBuildStatus::OK, span(0, 1, 1)),
          "FunctionBuilder diagnostics are not error diagnostics");
}

void testFunctionBuilderStructureChecks()
{
    TacFunction metadata;
    metadata.symbol = 1;
    metadata.sourceName = "builder";
    metadata.returnType = TacType::VOID;

    detail::FunctionBuilder builder(metadata);
    const TacInstruction ordinary{AssignInstruction{
        TacTarget{TacType::INT, SymbolRef{2}},
        TacOperand{TacType::INT, TacConstant{IntConstant{0}}},
        span(0, 1, 1)}};
    const TacInstruction terminator{
        ReturnInstruction{std::nullopt, span(4, 1, 5)}};

    BlockId entry = 0;
    check(builder.appendInstruction(entry, ordinary) ==
                  detail::FunctionBuildStatus::BLOCK_NOT_FOUND,
          "append to missing block was accepted");
    check(builder.createEntryBlock(entry) ==
                  detail::FunctionBuildStatus::OK && entry == 0,
          "builder failed to create entry block");
    check(builder.createEntryBlock(entry) ==
                  detail::FunctionBuildStatus::ENTRY_ALREADY_EXISTS,
          "duplicate entry block was accepted");

    TacFunction invalidOutput;
    check(builder.finalize(invalidOutput) ==
                  detail::FunctionBuildStatus::EMPTY_BLOCK,
          "finalize accepted an empty block");
    check(builder.appendInstruction(entry, terminator) ==
                  detail::FunctionBuildStatus::TERMINATOR_NOT_ALLOWED,
          "appendInstruction accepted a terminator");
    check(builder.terminateBlock(entry, ordinary) ==
                  detail::FunctionBuildStatus::INVALID_TERMINATOR,
          "terminateBlock accepted a non-terminator");
    check(builder.appendInstruction(entry, ordinary) ==
                  detail::FunctionBuildStatus::OK,
          "ordinary instruction append failed");
    check(builder.finalize(invalidOutput) ==
                  detail::FunctionBuildStatus::MISSING_TERMINATOR,
          "finalize accepted a block without a terminator");
    check(builder.terminateBlock(entry, terminator) ==
                  detail::FunctionBuildStatus::OK,
          "terminator placement failed");
    check(builder.appendInstruction(entry, ordinary) ==
                  detail::FunctionBuildStatus::BLOCK_ALREADY_TERMINATED &&
              builder.terminateBlock(entry, terminator) ==
                  detail::FunctionBuildStatus::BLOCK_ALREADY_TERMINATED,
          "terminated block accepted another instruction or terminator");
    check(builder.appendInstruction(99, ordinary) ==
                  detail::FunctionBuildStatus::BLOCK_NOT_FOUND,
          "append accepted an unknown BlockId");

    BlockId second = 0;
    check(builder.createBlock(second) ==
                  detail::FunctionBuildStatus::OK && second == 1,
          "second block creation failed");
    check(builder.finalize(invalidOutput) ==
                  detail::FunctionBuildStatus::EMPTY_BLOCK,
          "finalize accepted an empty second block");
    check(builder.terminateBlock(second, terminator) ==
                  detail::FunctionBuildStatus::OK,
          "second block termination failed");

    TacFunction finalized;
    check(builder.finalize(finalized) ==
                  detail::FunctionBuildStatus::OK &&
              finalized.blocks.size() == 2 &&
              finalized.blocks[0].id == 0 &&
              finalized.blocks[1].id == 1 &&
              finalized.tempCount == 0,
          "valid builder did not finalize");
    check(builder.finalize(invalidOutput) ==
                  detail::FunctionBuildStatus::ALREADY_FINALIZED &&
              builder.appendInstruction(entry, ordinary) ==
                  detail::FunctionBuildStatus::ALREADY_FINALIZED,
          "finalized builder accepted mutation or second finalization");

    detail::FunctionBuilder blockBeforeEntry(metadata);
    BlockId stray = 0;
    check(blockBeforeEntry.createBlock(stray) ==
                  detail::FunctionBuildStatus::OK &&
              blockBeforeEntry.createEntryBlock(stray) ==
                  detail::FunctionBuildStatus::ENTRY_NOT_FIRST,
          "entry block was allowed after another block");

    detail::FunctionBuilder badBlocks(metadata, 0, 7);
    check(badBlocks.createEntryBlock(stray) ==
                  detail::FunctionBuildStatus::OK &&
              badBlocks.terminateBlock(stray, terminator) ==
                  detail::FunctionBuildStatus::OK &&
              badBlocks.finalize(invalidOutput) ==
                  detail::FunctionBuildStatus::INVALID_BLOCK_ID,
          "finalize accepted non-dense BlockIds");

    detail::FunctionBuilder badTemps(metadata, 5, 0);
    check(badTemps.createEntryBlock(stray) ==
                  detail::FunctionBuildStatus::OK &&
              badTemps.terminateBlock(stray, terminator) ==
                  detail::FunctionBuildStatus::OK &&
              badTemps.finalize(invalidOutput) ==
                  detail::FunctionBuildStatus::INVALID_TEMP_COUNT,
          "finalize accepted non-zero initial TempId state");
}

void testMismatchedAstAndModel()
{
    Fixture modelFixture = analyzeSource("int source_global = 1;\n");
    Fixture unitFixture = analyzeSource("int target_global = 2;\n");
    TacGenerator generator;
    TacGenerationResult result = generator.generate(
        *unitFixture.parsed.translationUnit,
        *modelFixture.semantic.model);

    requireFailureWithoutProgram(
        result, "E_TAC_MISSING_DECLARATION_SYMBOL",
        "mismatched AST and SemanticModel");
    check(hasDiagnostic(result, "E_TAC_GLOBAL_MAPPING_MISMATCH"),
          "mismatched model did not report the orphaned global symbol");

    bool located = false;
    for (const Diagnostic &diagnostic : result.diagnostics())
    {
        if (diagnostic.code == "E_TAC_MISSING_DECLARATION_SYMBOL")
        {
            located =
                diagnostic.span.end.byteOffset >
                    diagnostic.span.start.byteOffset &&
                diagnostic.severity == DiagnosticSeverity::Error;
        }
    }
    check(located, "mismatched mapping diagnostic has no usable SourceSpan");
}

void testConsumedFailureRetainsDiagnostics()
{
    Fixture fixture = analyzeSource("int f() { return 0; }\n");
    FunctionDefinition &definition =
        functionAt(*fixture.parsed.translationUnit, 0);
    auto *returned = dynamic_cast<ReturnStatement *>(
        definition.body->statements.at(0).get());
    check(returned != nullptr && returned->value,
          "failure diagnostic fixture is not a return");
    returned->value = std::make_unique<IntegerLiteralExpression>(
        IntegerLiteralValue{1}, span(9000, 100, 1));

    TacGenerator generator;
    TacGenerationResult result = generator.generate(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
    check(!result.succeeded() && result.program() == nullptr &&
              result.takeProgram() == nullptr,
          "failure unexpectedly carried a program");
    check(result.takeProgram() == nullptr &&
              hasDiagnostic(
                  result, "E_TAC_MISSING_EXPRESSION_INFO") &&
              !result.succeeded(),
          "failed result changed state after takeProgram");
}

void testLocalDeclarationTraversalCoverage()
{
    Fixture fixture = analyzeSource(
        "int f(int p) {\n"
        "  int outer = p;\n"
        "  { int nested = outer; }\n"
        "  if (p) { int then_local = 1; } else { int else_local = 2; }\n"
        "  while (p) { int while_local = 3; break; }\n"
        "  do { int do_local = 4; } while (p);\n"
        "  for (int loop_outer = 0; loop_outer < 1; "
        "       loop_outer = loop_outer + 1) { int loop_body = 5; }\n"
        "  return outer;\n"
        "}\n");
    detail::GenerationContext context(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
    check(context.buildMetadata(),
          "valid local declaration traversal failed");

    const std::vector<std::string> expected{
        "outer", "nested", "then_local", "else_local",
        "while_local", "do_local", "loop_outer", "loop_body"};
    const TacFunction &function = context.draftProgram().functions[0];
    check(function.locals.size() == expected.size(),
          "traversed local metadata count mismatch");
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        check(function.locals[i].sourceName == expected[i] &&
                  function.locals[i].sourceName != "p",
              "local metadata order or parameter exclusion mismatch");
    }

    const FunctionDefinition &definition =
        functionAt(*fixture.parsed.translationUnit, 0);
    const auto declarations = localNodes(definition);
    check(declarations.size() == expected.size(),
          "local AST traversal missed or duplicated declarations");
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        check(declarations[i]->name == expected[i],
              "local AST traversal order mismatch");
    }
}

void testLocalDeclarationMappingFailures()
{
    {
        Fixture fixture = analyzeSource(
            "int f() { int mapped = 1; return mapped; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        const SourceSpan addedSpan = span(1000, 100, 1);
        auto declaration = std::make_unique<VariableDeclaration>(
            TypeSpecifier{TypeSpecifierKind::INT, addedSpan},
            "missing_mapping", addedSpan, nullptr, addedSpan);
        definition.body->statements.push_back(
            std::make_unique<VariableDeclarationStatement>(
                std::move(declaration), addedSpan));

        detail::GenerationContext context(
            *fixture.parsed.translationUnit, *fixture.semantic.model);
        check(!context.buildMetadata(),
              "missing local declarationSymbol was accepted");
        const Diagnostic *diagnostic = findDiagnostic(
            context.diagnostics(), "E_TAC_MISSING_DECLARATION_SYMBOL");
        check(diagnostic &&
                  diagnostic->severity == DiagnosticSeverity::Error &&
                  diagnostic->span.start.byteOffset ==
                      addedSpan.start.byteOffset,
              "missing local mapping diagnostic mismatch");
        TacGenerationResult result = context.finish();
        requireFailureWithoutProgram(
            result, "E_TAC_MISSING_DECLARATION_SYMBOL",
            "missing local declaration mapping");
    }

    {
        Fixture fixture = analyzeSource(
            "int f() { int same = 1; { int same = 2; } return same; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        const auto declarations = localNodes(definition);
        check(declarations.size() == 2,
              "duplicate mapping fixture has wrong local count");
        const SymbolId outerId =
            *fixture.semantic.model->declarationSymbol(
                *declarations[0]);
        fixture.semantic.model->recordDeclarationSymbol(
            *declarations[1], outerId);

        detail::GenerationContext context(
            *fixture.parsed.translationUnit, *fixture.semantic.model);
        check(!context.buildMetadata(),
              "duplicate local SymbolId mapping was accepted");
        const Diagnostic *diagnostic = findDiagnostic(
            context.diagnostics(), "E_TAC_FUNCTION_MAPPING_MISMATCH");
        check(diagnostic &&
                  diagnostic->severity == DiagnosticSeverity::Error &&
                  diagnostic->span.start.byteOffset ==
                      declarations[1]->nameSpan.start.byteOffset,
              "duplicate local mapping diagnostic mismatch");
        TacGenerationResult result = context.finish();
        requireFailureWithoutProgram(
            result, "E_TAC_FUNCTION_MAPPING_MISMATCH",
            "duplicate local mapping");
    }

    {
        Fixture fixture = analyzeSource(
            "int same; int f() { int same = 1; return same; }\n");
        const VariableDeclaration &global =
            dynamic_cast<const VariableDeclaration &>(
                *fixture.parsed.translationUnit->declarations[0]);
        const SymbolId globalId =
            *fixture.semantic.model->declarationSymbol(global);
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 1);
        const VariableDeclaration &local = localNamed(definition, "same");
        fixture.semantic.model->recordDeclarationSymbol(local, globalId);

        detail::GenerationContext context(
            *fixture.parsed.translationUnit, *fixture.semantic.model);
        check(!context.buildMetadata(),
              "local mapped to Global Symbol was accepted");
        const Diagnostic *diagnostic = findDiagnostic(
            context.diagnostics(), "E_TAC_FUNCTION_MAPPING_MISMATCH");
        check(diagnostic &&
                  diagnostic->severity == DiagnosticSeverity::Error &&
                  diagnostic->span.start.byteOffset ==
                      local.nameSpan.start.byteOffset,
              "wrong-kind local mapping diagnostic mismatch");
        TacGenerationResult result = context.finish();
        requireFailureWithoutProgram(
            result, "E_TAC_FUNCTION_MAPPING_MISMATCH",
            "wrong-kind local mapping");
    }

    {
        Fixture fixture = analyzeSource(
            "int f() { int owned = 1; return owned; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        const SymbolId functionId =
            *fixture.semantic.model->declarationSymbol(definition);
        const VariableDeclaration &local =
            localNamed(definition, "owned");
        const SymbolId localId =
            *fixture.semantic.model->declarationSymbol(local);
        fixture.semantic.model->symbolTable().symbol(localId).ownerFunction =
            functionId + 1000U;

        detail::GenerationContext context(
            *fixture.parsed.translationUnit, *fixture.semantic.model);
        check(!context.buildMetadata(),
              "local with wrong ownerFunction was accepted");
        const Diagnostic *diagnostic = findDiagnostic(
            context.diagnostics(), "E_TAC_FUNCTION_MAPPING_MISMATCH");
        check(diagnostic &&
                  diagnostic->severity == DiagnosticSeverity::Error &&
                  diagnostic->span.start.byteOffset ==
                      local.nameSpan.start.byteOffset,
              "wrong-owner local diagnostic mismatch");
        TacGenerationResult result = context.finish();
        requireFailureWithoutProgram(
            result, "E_TAC_FUNCTION_MAPPING_MISMATCH",
            "wrong local ownerFunction");
    }

    {
        Fixture fixture = analyzeSource(
            "int f() { int mapped = 1; return mapped; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        const SymbolId functionId =
            *fixture.semantic.model->declarationSymbol(definition);
        const SourceSpan orphanSpan = span(900, 50, 1);
        const SymbolId orphanId =
            fixture.semantic.model->symbolTable().createSymbol(
                "orphan_local", SymbolKind::LOCAL_VARIABLE,
                SemanticType::intType(), orphanSpan, functionId);
        check(orphanId != 0, "could not create orphan local fixture");

        detail::GenerationContext context(
            *fixture.parsed.translationUnit, *fixture.semantic.model);
        check(!context.buildMetadata(),
              "orphan local SymbolTable entry was accepted");
        const DiagnosticList &diagnostics = context.diagnostics();
        bool found = false;
        for (const Diagnostic &diagnostic : diagnostics)
        {
            if (diagnostic.code == "E_TAC_FUNCTION_MAPPING_MISMATCH" &&
                diagnostic.severity == DiagnosticSeverity::Error &&
                diagnostic.span.start.byteOffset ==
                    orphanSpan.start.byteOffset)
                found = true;
        }
        check(found, "orphan local diagnostic missing or wrong span");
        TacGenerationResult result = context.finish();
        requireFailureWithoutProgram(
            result, "E_TAC_FUNCTION_MAPPING_MISMATCH",
            "orphan local symbol");
    }
}

void testRequiredStatementChildrenValidation()
{
    {
        Fixture fixture = analyzeSource(
            "int f(int p) { if (p) return 0; return 1; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        auto *statement = dynamic_cast<IfStatement *>(
            definition.body->statements.at(0).get());
        check(statement != nullptr, "missing-then fixture is not an if");
        const SourceSpan expectedSpan = statement->span;
        statement->thenBranch.reset();
        requireInvalidAst(
            fixture, expectedSpan, "if without then branch");
    }

    {
        Fixture fixture = analyzeSource(
            "int f(int p) { while (p) break; return 0; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        auto *statement = dynamic_cast<WhileStatement *>(
            definition.body->statements.at(0).get());
        check(statement != nullptr, "missing-body fixture is not a while");
        const SourceSpan expectedSpan = statement->span;
        statement->body.reset();
        requireInvalidAst(
            fixture, expectedSpan, "while without body");
    }

    {
        Fixture fixture = analyzeSource(
            "int f(int p) { do break; while (p); return 0; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        auto *statement = dynamic_cast<DoWhileStatement *>(
            definition.body->statements.at(0).get());
        check(statement != nullptr,
              "missing-body fixture is not a do-while");
        const SourceSpan expectedSpan = statement->span;
        statement->body.reset();
        requireInvalidAst(
            fixture, expectedSpan, "do-while without body");
    }

    {
        Fixture fixture = analyzeSource(
            "int f(int p) { for (p = 0; p < 1; p = p + 1) ; return 0; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        auto *statement = dynamic_cast<ForStatement *>(
            definition.body->statements.at(0).get());
        check(statement != nullptr, "missing-body fixture is not a for");
        const SourceSpan expectedSpan = statement->span;
        statement->body.reset();
        requireInvalidAst(
            fixture, expectedSpan, "for without body");
    }
}

void testForInitializerKindValidation()
{
    const std::string expressionSource =
        "int f(int p) { for (p = 0; p < 1; p = p + 1) ; return 0; }\n";
    const std::string declarationSource =
        "int f(int p) { for (int i = 0; i < 1; i = i + 1) ; return 0; }\n";

    checkForInitializerMutation(
        expressionSource,
        [](ForInitializer &initializer) {
            initializer.kind = ForInitializer::Kind::NONE;
        },
        "NONE initializer carries an expression");

    checkForInitializerMutation(
        expressionSource,
        [](ForInitializer &initializer) {
            initializer.kind = ForInitializer::Kind::NONE;
            initializer.expression.reset();
            initializer.declaration =
                makeVariableDeclaration(
                    "unexpected", initializer.span);
        },
        "NONE initializer carries a declaration");

    checkForInitializerMutation(
        expressionSource,
        [](ForInitializer &initializer) {
            initializer.kind = ForInitializer::Kind::EXPRESSION;
            initializer.expression.reset();
        },
        "EXPRESSION initializer without expression");

    checkForInitializerMutation(
        expressionSource,
        [](ForInitializer &initializer) {
            initializer.kind = ForInitializer::Kind::EXPRESSION;
            initializer.declaration =
                makeVariableDeclaration(
                    "unexpected", initializer.span);
        },
        "EXPRESSION initializer carries a declaration");

    checkForInitializerMutation(
        expressionSource,
        [](ForInitializer &initializer) {
            initializer.kind = ForInitializer::Kind::DECLARATION;
            initializer.expression.reset();
        },
        "DECLARATION initializer without declaration");

    checkForInitializerMutation(
        declarationSource,
        [](ForInitializer &initializer) {
            initializer.kind = ForInitializer::Kind::DECLARATION;
            initializer.expression =
                std::make_unique<IntegerLiteralExpression>(
                    IntegerLiteralValue{0}, initializer.span);
        },
        "DECLARATION initializer carries an expression");

    checkForInitializerMutation(
        expressionSource,
        [](ForInitializer &initializer) {
            initializer.kind =
                static_cast<ForInitializer::Kind>(99);
        },
        "unknown ForInitializer kind");
}

void testValidAstStructuresRemainAccepted()
{
    Fixture fixture = analyzeSource(
        "int f(int p) {\n"
        "  if (p) ;\n"
        "  if (p) ; else ;\n"
        "  while (p) ;\n"
        "  do ; while (p);\n"
        "  for (p = 0; p < 1; p = p + 1) ;\n"
        "  for (int i = 0; i < 1; i = i + 1) ;\n"
        "  return 0;\n"
        "}\n");
    detail::GenerationContext context(
        *fixture.parsed.translationUnit, *fixture.semantic.model);
    check(context.buildMetadata() && context.diagnostics().empty(),
          "legal empty statement or for initializer was rejected");
    check(context.draftProgram().functions.size() == 1 &&
              context.draftProgram().functions[0].locals.size() == 1 &&
              context.draftProgram().functions[0].locals[0].sourceName == "i",
          "legal AST metadata or local declaration extraction mismatch");
}

void testGlobalAndFunctionNameConsistency()
{
    {
        Fixture fixture = analyzeSource("int original_global = 1;\n");
        const VariableDeclaration &global =
            dynamic_cast<const VariableDeclaration &>(
                *fixture.parsed.translationUnit->declarations[0]);
        const SymbolId globalId =
            *fixture.semantic.model->declarationSymbol(global);
        fixture.semantic.model->symbolTable().symbol(globalId).name =
            "renamed_global";

        detail::GenerationContext context(
            *fixture.parsed.translationUnit, *fixture.semantic.model);
        check(!context.buildMetadata(),
              "mismatched Global declaration/symbol names were accepted");
        const Diagnostic *diagnostic = findDiagnostic(
            context.diagnostics(), "E_TAC_GLOBAL_MAPPING_MISMATCH");
        check(diagnostic &&
                  diagnostic->severity == DiagnosticSeverity::Error &&
                  diagnostic->span.start.byteOffset ==
                      global.nameSpan.start.byteOffset,
              "Global name mismatch diagnostic incorrect");
        TacGenerationResult result = context.finish();
        requireFailureWithoutProgram(
            result, "E_TAC_GLOBAL_MAPPING_MISMATCH",
            "Global name mismatch");
    }

    {
        Fixture fixture = analyzeSource(
            "int original_function(int p) { return p; }\n");
        const FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        const SymbolId functionId =
            *fixture.semantic.model->declarationSymbol(definition);
        fixture.semantic.model->symbolTable().symbol(functionId).name =
            "renamed_function";

        detail::GenerationContext context(
            *fixture.parsed.translationUnit, *fixture.semantic.model);
        check(!context.buildMetadata(),
              "mismatched Function definition/symbol names were accepted");
        const Diagnostic *diagnostic = findDiagnostic(
            context.diagnostics(), "E_TAC_FUNCTION_MAPPING_MISMATCH");
        check(diagnostic &&
                  diagnostic->severity == DiagnosticSeverity::Error &&
                  diagnostic->span.start.byteOffset ==
                      definition.signature.nameSpan.start.byteOffset,
              "Function name mismatch diagnostic incorrect");
        TacGenerationResult result = context.finish();
        requireFailureWithoutProgram(
            result, "E_TAC_FUNCTION_MAPPING_MISMATCH",
            "Function name mismatch");
    }
}

void testGenerationContextFinishesOnlyOnce()
{
    {
        Fixture fixture = analyzeSource("");
        const SourceSpan unitSpan =
            fixture.parsed.translationUnit->span;
        detail::GenerationContext context(
            *fixture.parsed.translationUnit, *fixture.semantic.model);
        TacGenerationResult first = context.finish();
        const TacProgram *firstProgram = first.program();
        check(first.succeeded() && firstProgram != nullptr &&
                  firstProgram->symbols.empty(),
              "first successful finish did not return its Program");

        TacGenerationResult second = context.finish();
        const Diagnostic *diagnostic = findDiagnostic(
            second.diagnostics(),
            "E_TAC_GENERATION_ALREADY_FINISHED");
        check(!second.succeeded() && second.program() == nullptr &&
                  second.takeProgram() == nullptr && diagnostic &&
                  diagnostic->severity == DiagnosticSeverity::Error &&
                  diagnostic->span.start.byteOffset ==
                      unitSpan.start.byteOffset &&
                  diagnostic->span.end.byteOffset ==
                      unitSpan.end.byteOffset,
              "second successful finish was not rejected atomically");
        check(first.succeeded() && first.program() == firstProgram &&
                  first.program()->symbols.empty(),
              "second finish corrupted the first successful result");

        TacGenerationResult third = context.finish();
        check(!third.succeeded() && third.program() == nullptr &&
                  hasDiagnostic(
                      third, "E_TAC_GENERATION_ALREADY_FINISHED"),
              "third finish changed the completed context state");
    }

    {
        Fixture fixture = analyzeSource(
            "int f() { return 0; }\n");
        FunctionDefinition &definition =
            functionAt(*fixture.parsed.translationUnit, 0);
        auto *returned = dynamic_cast<ReturnStatement *>(
            definition.body->statements.at(0).get());
        check(returned != nullptr && returned->value,
              "repeated finish fixture is not a return");
        returned->value = std::make_unique<IntegerLiteralExpression>(
            IntegerLiteralValue{1}, span(9000, 100, 1));

        const SourceSpan unitSpan =
            fixture.parsed.translationUnit->span;
        detail::GenerationContext context(
            *fixture.parsed.translationUnit, *fixture.semantic.model);
        TacGenerationResult first = context.finish();
        const std::size_t firstDiagnosticCount =
            first.diagnostics().size();
        check(firstDiagnosticCount == 1 &&
                  hasDiagnostic(
                      first, "E_TAC_MISSING_EXPRESSION_INFO"),
              "first failed finish diagnostics mismatch");

        TacGenerationResult second = context.finish();
        const Diagnostic *diagnostic = findDiagnostic(
            second.diagnostics(),
            "E_TAC_GENERATION_ALREADY_FINISHED");
        check(!second.succeeded() && second.program() == nullptr &&
                  second.takeProgram() == nullptr && diagnostic &&
                  diagnostic->severity == DiagnosticSeverity::Error &&
                  diagnostic->span.start.byteOffset ==
                      unitSpan.start.byteOffset &&
                  diagnostic->span.end.byteOffset ==
                      unitSpan.end.byteOffset &&
                  hasDiagnostic(
                      second, "E_TAC_MISSING_EXPRESSION_INFO"),
              "repeated failed finish lost diagnostics or changed outcome");
        check(!first.succeeded() && first.program() == nullptr &&
                  first.diagnostics().size() == firstDiagnosticCount &&
                  hasDiagnostic(
                  first, "E_TAC_MISSING_EXPRESSION_INFO"),
              "repeated finish corrupted the first failed result");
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
        {"empty translation unit", testEmptyTranslationUnit},
        {"global metadata and initializers",
         testGlobalMetadataAndInitializers},
        {"prototypes and stable ordering",
         testPrototypesAndStableOrdering},
        {"function draft metadata and body generation",
         testFunctionDraftMetadataAndBodyGeneration},
        {"multiple definitions fail atomically",
         testMultipleDefinitionsFailAtomically},
        {"function builder and independent IDs",
         testFunctionBuilderAndIndependentIds},
        {"TempId and BlockId boundaries",
         testIdAllocatorBoundaries},
        {"function builder structural checks",
         testFunctionBuilderStructureChecks},
        {"mismatched AST and SemanticModel",
         testMismatchedAstAndModel},
        {"failed result remains diagnostic-only",
         testConsumedFailureRetainsDiagnostics},
        {"local declaration traversal coverage",
         testLocalDeclarationTraversalCoverage},
        {"local declaration mapping failures",
         testLocalDeclarationMappingFailures},
        {"required statement child validation",
         testRequiredStatementChildrenValidation},
        {"ForInitializer kind validation",
         testForInitializerKindValidation},
        {"valid AST structures remain accepted",
         testValidAstStructuresRemainAccepted},
        {"Global and Function name consistency",
         testGlobalAndFunctionNameConsistency},
        {"generation context finishes only once",
         testGenerationContextFinishesOnlyOnce}
    };

    int passed = 0;
    int failed = 0;
    for (const TestCase &test : tests)
    {
        try
        {
            test.function();
            ++passed;
            std::cout << "PASS cfront TAC generator: " << test.name
                      << '\n';
        }
        catch (const std::exception &error)
        {
            ++failed;
            std::cout << "FAIL cfront TAC generator: " << test.name
                      << ": " << error.what() << '\n';
        }
    }

    std::cout << "\n" << (passed + failed) << " tests, " << passed
              << " passed, " << failed << " failed\n";
    return failed == 0 ? 0 : 1;
}
