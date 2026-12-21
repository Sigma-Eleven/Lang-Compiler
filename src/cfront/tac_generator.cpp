#include "cfront/tac_generator.hpp"

#include "tac_generator_internal.hpp"

#include "cfront/ast.hpp"

#include <string>
#include <utility>
#include <variant>

namespace cfront
{

TacGenerationResult TacGenerator::generate(
    const TranslationUnit &unit, const SemanticModel &model) const
{
    detail::GenerationContext context(unit, model);
    return context.finish();
}

namespace detail
{

namespace
{

bool toTacType(SemanticType source, bool allowVoid, TacType &target) noexcept
{
    switch (source.kind)
    {
    case SemanticTypeKind::INT:
        target = TacType::INT;
        return true;
    case SemanticTypeKind::FLOAT:
        target = TacType::FLOAT;
        return true;
    case SemanticTypeKind::CHAR:
        target = TacType::CHAR;
        return true;
    case SemanticTypeKind::VOID:
        if (!allowVoid)
            return false;
        target = TacType::VOID;
        return true;
    case SemanticTypeKind::ARRAY:
    case SemanticTypeKind::ERROR:
        return false;
    }
    return false;
}

bool zeroConstant(TacType type, TacConstant &initializer) noexcept
{
    switch (type)
    {
    case TacType::INT:
        initializer = IntConstant{0};
        return true;
    case TacType::FLOAT:
        initializer = FloatConstant{0};
        return true;
    case TacType::CHAR:
        initializer = CharConstant{0};
        return true;
    case TacType::VOID:
        return false;
    }
    return false;
}

const char *symbolKindNameForDiagnostic(SymbolKind kind) noexcept
{
    switch (kind)
    {
    case SymbolKind::GLOBAL_VARIABLE: return "global variable";
    case SymbolKind::LOCAL_VARIABLE: return "local variable";
    case SymbolKind::PARAMETER: return "parameter";
    case SymbolKind::FUNCTION: return "function";
    }
    return "symbol";
}

}

GenerationContext::GenerationContext(
    const TranslationUnit &unit, const SemanticModel &model) noexcept
    : unit_(unit), model_(model)
{
}

void GenerationContext::report(
    const char *code, std::string message, const SourceSpan &span)
{
    diagnostics_.push_back(
        Diagnostic{code, std::move(message), span, DiagnosticSeverity::Error});
}

bool GenerationContext::hasErrors() const noexcept
{
    for (const Diagnostic &diagnostic : diagnostics_)
    {
        if (diagnostic.severity == DiagnosticSeverity::Error)
            return true;
    }
    return false;
}

bool GenerationContext::findSymbol(
    SymbolId id, const Symbol *&symbol, const SourceSpan &span)
{
    const auto found = symbolsById_.find(id);
    if (found == symbolsById_.end())
    {
        report("E_TAC_SYMBOL_NOT_FOUND",
               "declaration references missing SymbolId " +
                   std::to_string(id),
               span);
        symbol = nullptr;
        return false;
    }
    symbol = found->second;
    return true;
}

bool GenerationContext::buildMetadata()
{
    if (metadataBuilt_)
        return !hasErrors();

    metadataBuilt_ = true;
    buildSymbols();
    buildGlobals();
    buildFunctions();
    validateOwnedSymbols();
    return !hasErrors();
}

const TacProgram &GenerationContext::draftProgram() const noexcept
{
    return program_;
}

const DiagnosticList &GenerationContext::diagnostics() const noexcept
{
    return diagnostics_;
}

bool GenerationContext::hasFunctionDefinitions() const noexcept
{
    return !functionDefinitionSpans_.empty();
}

void GenerationContext::buildSymbols()
{
    const std::vector<Symbol> &symbols = model_.symbolTable().symbols();
    program_.symbols.reserve(symbols.size());

    for (const Symbol &symbol : symbols)
    {
        bool valid = true;
        if (symbol.id == 0 ||
            symbolsById_.find(symbol.id) != symbolsById_.end())
        {
            report("E_TAC_INVALID_SYMBOL_METADATA",
                   "SymbolTable contains a zero or duplicate SymbolId",
                   symbol.declarationSpan);
            valid = false;
        }
        else
        {
            symbolsById_.emplace(symbol.id, &symbol);
        }

        TacType type = TacType::INT;
        const bool function =
            symbol.kind == SymbolKind::FUNCTION;
        std::optional<std::uint32_t> mappedArrayLength;
        if (isArrayType(symbol.type))
        {
            if (function || symbol.kind == SymbolKind::PARAMETER)
            {
                report("E_TAC_INVALID_SYMBOL_METADATA",
                       "function or parameter symbol '" + symbol.name +
                           "' cannot carry an array type",
                       symbol.declarationSpan);
                valid = false;
            }
            const SemanticType elementType =
                arrayElementType(symbol.type);
            if (!toTacType(elementType, false, type))
            {
                report("E_TAC_INVALID_SYMBOL_TYPE",
                       "array symbol '" + symbol.name +
                           "' has illegal element type " +
                           semanticTypeKindName(elementType.kind),
                       symbol.declarationSpan);
                valid = false;
            }
            else
            {
                const std::uint32_t sourceLength =
                    arrayLength(symbol.type);
                if (sourceLength < 1U || sourceLength > 65536U)
                {
                    report("E_TAC_INVALID_SYMBOL_METADATA",
                           "array symbol '" + symbol.name +
                               "' has invalid array length",
                           symbol.declarationSpan);
                    valid = false;
                }
                else
                {
                    mappedArrayLength = sourceLength;
                }
            }
        }
        else if (!toTacType(symbol.type, function, type))
        {
            report("E_TAC_INVALID_SYMBOL_TYPE",
                   "symbol '" + symbol.name + "' has illegal type " +
                       semanticTypeKindName(symbol.type.kind),
                   symbol.declarationSpan);
            valid = false;
        }

        std::vector<TacType> parameterTypes;
        if (function)
        {
            if (symbol.ownerFunction)
            {
                report("E_TAC_INVALID_SYMBOL_METADATA",
                       "function symbol '" + symbol.name +
                           "' must not have an owner function",
                       symbol.declarationSpan);
                valid = false;
            }

            parameterTypes.reserve(symbol.parameterTypes.size());
            for (const SemanticType parameterType : symbol.parameterTypes)
            {
                TacType mapped = TacType::INT;
                if (!toTacType(parameterType, false, mapped))
                {
                    report("E_TAC_INVALID_SYMBOL_TYPE",
                           "function '" + symbol.name +
                               "' has an illegal parameter type " +
                               semanticTypeKindName(parameterType.kind),
                           symbol.declarationSpan);
                    valid = false;
                }
                else
                {
                    parameterTypes.push_back(mapped);
                }
            }
        }
        else
        {
            if (!symbol.parameterTypes.empty() || symbol.hasDefinition)
            {
                report("E_TAC_INVALID_SYMBOL_METADATA",
                       "non-function symbol '" + symbol.name +
                           "' carries function-only metadata",
                       symbol.declarationSpan);
                valid = false;
            }

            if (symbol.kind == SymbolKind::GLOBAL_VARIABLE)
            {
                if (symbol.ownerFunction)
                {
                    report("E_TAC_INVALID_SYMBOL_METADATA",
                           "global variable '" + symbol.name +
                               "' must not have an owner function",
                           symbol.declarationSpan);
                    valid = false;
                }
            }
            else if (symbol.kind == SymbolKind::PARAMETER ||
                     symbol.kind == SymbolKind::LOCAL_VARIABLE)
            {
                if (!symbol.ownerFunction)
                {
                    report("E_TAC_INVALID_SYMBOL_METADATA",
                           std::string(symbolKindNameForDiagnostic(
                                           symbol.kind)) +
                               " '" + symbol.name +
                               "' has no owner function",
                           symbol.declarationSpan);
                    valid = false;
                }
            }
            else
            {
                report("E_TAC_INVALID_SYMBOL_METADATA",
                       "symbol '" + symbol.name +
                           "' has an unsupported SymbolKind",
                       symbol.declarationSpan);
                valid = false;
            }
        }

        if (!valid)
            continue;

        TacSymbolInfo info;
        info.id = symbol.id;
        info.sourceName = symbol.name;
        info.kind = symbol.kind;
        info.type = type;
        info.ownerFunction = symbol.ownerFunction;
        info.parameterTypes = std::move(parameterTypes);
        info.hasDefinition = symbol.hasDefinition;
        info.arrayLength = mappedArrayLength;
        program_.symbols.push_back(std::move(info));
    }
}

void GenerationContext::buildGlobals()
{
    std::unordered_set<SymbolId> mappedGlobals;

    for (const DeclarationPtr &declarationPtr : unit_.declarations)
    {
        if (!declarationPtr)
        {
            report("E_TAC_INVALID_AST", "null top-level declaration",
                   unit_.span);
            continue;
        }

        const auto *variable =
            dynamic_cast<const VariableDeclaration *>(declarationPtr.get());
        if (variable == nullptr)
            continue;

        const std::optional<SymbolId> symbolId =
            model_.declarationSymbol(*variable);
        if (!symbolId)
        {
            report("E_TAC_MISSING_DECLARATION_SYMBOL",
                   "global variable '" + variable->name +
                       "' has no SemanticModel symbol mapping",
                   variable->nameSpan);
            continue;
        }

        const Symbol *symbol = nullptr;
        if (!findSymbol(*symbolId, symbol, variable->nameSpan))
            continue;
        if (symbol->kind != SymbolKind::GLOBAL_VARIABLE)
        {
            report("E_TAC_SYMBOL_KIND_MISMATCH",
                   "global declaration '" + variable->name +
                       "' maps to a non-global Symbol",
                   variable->nameSpan);
            continue;
        }
        if (!mappedGlobals.insert(*symbolId).second)
        {
            report("E_TAC_GLOBAL_MAPPING_MISMATCH",
                   "multiple global declarations map to SymbolId " +
                       std::to_string(*symbolId),
                   variable->nameSpan);
            continue;
        }
        if (variable->name != symbol->name)
        {
            report("E_TAC_GLOBAL_MAPPING_MISMATCH",
                   "global declaration '" + variable->name +
                       "' does not match symbol name '" + symbol->name +
                       "'",
                   variable->nameSpan);
            continue;
        }

        if (isArrayType(symbol->type))
        {
            TacType elementType = TacType::INT;
            const std::uint32_t length = arrayLength(symbol->type);
            if (!toTacType(
                    arrayElementType(symbol->type), false, elementType) ||
                length < 1U || length > 65536U)
            {
                report("E_TAC_INVALID_SYMBOL_TYPE",
                       "global array '" + symbol->name +
                           "' has invalid element type or length",
                       symbol->declarationSpan);
                continue;
            }
            if (variable->initializer)
            {
                report("E_TAC_INVALID_GLOBAL_INITIALIZER",
                       "global array '" + variable->name +
                           "' cannot have an explicit initializer",
                       variable->initializer->span);
                continue;
            }
            program_.globals.push_back(
                TacGlobal{*symbolId, ArrayZeroInitializer{}});
            continue;
        }

        TacType targetType = TacType::INT;
        if (!toTacType(symbol->type, false, targetType))
        {
            report("E_TAC_INVALID_SYMBOL_TYPE",
                   "global variable '" + symbol->name +
                       "' has illegal type " +
                       semanticTypeKindName(symbol->type.kind),
                   symbol->declarationSpan);
            continue;
        }

        TacConstant initializer;
        bool initializerValid = true;
        if (!variable->initializer)
        {
            initializerValid = zeroConstant(targetType, initializer);
        }
        else if (!model_.hasExpressionInfo(*variable->initializer))
        {
            report("E_TAC_MISSING_EXPRESSION_INFO",
                   "global initializer for '" + variable->name +
                       "' has no ExpressionInfo",
                   variable->initializer->span);
            initializerValid = false;
        }
        else
        {
            const ExpressionInfo &info =
                model_.expressionInfo(*variable->initializer);
            initializerValid = materializeGlobalInitializer(
                info, symbol->type, initializer);
            if (!initializerValid)
            {
                report("E_TAC_INVALID_GLOBAL_INITIALIZER",
                       "global initializer for '" + variable->name +
                           "' cannot be materialized as " +
                           semanticTypeKindName(symbol->type.kind),
                       variable->initializer->span);
            }
        }

        if (initializerValid)
            program_.globals.push_back(
                TacGlobal{
                    *symbolId,
                    TacConstant{std::move(initializer)}});
    }

    for (const Symbol &symbol : model_.symbolTable().symbols())
    {
        if (symbol.kind == SymbolKind::GLOBAL_VARIABLE &&
            mappedGlobals.find(symbol.id) == mappedGlobals.end())
        {
            report("E_TAC_GLOBAL_MAPPING_MISMATCH",
                   "global variable SymbolId " +
                       std::to_string(symbol.id) +
                       " has no matching source declaration",
                   symbol.declarationSpan);
        }
    }
}

bool GenerationContext::materializeGlobalInitializer(
    const ExpressionInfo &info, SemanticType targetType,
    TacConstant &initializer)
{
    if (info.convertedType != targetType)
        return false;

    switch (info.implicitConversion)
    {
    case ImplicitConversionKind::NONE:
    {
        if (info.type != targetType)
            return false;
        if (targetType.kind == SemanticTypeKind::INT)
        {
            const auto *value = std::get_if<std::int64_t>(
                &info.constantValue);
            if (value == nullptr)
                return false;
            initializer = IntConstant{*value};
            return true;
        }
        if (targetType.kind == SemanticTypeKind::FLOAT)
        {
            const auto *value = std::get_if<double>(&info.constantValue);
            if (value == nullptr)
                return false;
            initializer = FloatConstant{
                floatConstantFromDouble(*value).binary64Bits};
            return true;
        }
        if (targetType.kind == SemanticTypeKind::CHAR)
        {
            const auto *value = std::get_if<std::uint8_t>(
                &info.constantValue);
            if (value == nullptr)
                return false;
            initializer = CharConstant{*value};
            return true;
        }
        return false;
    }
    case ImplicitConversionKind::CHAR_TO_INT:
    {
        if (info.type.kind != SemanticTypeKind::CHAR ||
            targetType.kind != SemanticTypeKind::INT)
            return false;
        const auto *value =
            std::get_if<std::uint8_t>(&info.constantValue);
        if (value == nullptr)
            return false;
        initializer = IntConstant{static_cast<std::int64_t>(*value)};
        return true;
    }
    case ImplicitConversionKind::CHAR_TO_FLOAT:
    {
        if (info.type.kind != SemanticTypeKind::CHAR ||
            targetType.kind != SemanticTypeKind::FLOAT)
            return false;
        const auto *value =
            std::get_if<std::uint8_t>(&info.constantValue);
        if (value == nullptr)
            return false;
        const double converted = static_cast<double>(*value);
        initializer = FloatConstant{
            floatConstantFromDouble(converted).binary64Bits};
        return true;
    }
    case ImplicitConversionKind::INT_TO_FLOAT:
    {
        if (info.type.kind != SemanticTypeKind::INT ||
            targetType.kind != SemanticTypeKind::FLOAT)
            return false;
        const auto *value =
            std::get_if<std::int64_t>(&info.constantValue);
        if (value == nullptr)
            return false;
        const double converted = static_cast<double>(*value);
        initializer = FloatConstant{
            floatConstantFromDouble(converted).binary64Bits};
        return true;
    }
    }
    return false;
}

void GenerationContext::validateLocalDeclaration(
    const VariableDeclaration &declaration, SymbolId functionId,
    const std::unordered_set<SymbolId> &parameterIds,
    std::unordered_set<SymbolId> &localIds)
{
    const std::optional<SymbolId> symbolId =
        model_.declarationSymbol(declaration);
    if (!symbolId)
    {
        report("E_TAC_MISSING_DECLARATION_SYMBOL",
               "local declaration '" + declaration.name +
                   "' has no SemanticModel symbol mapping",
               declaration.nameSpan);
        return;
    }

    const Symbol *symbol = nullptr;
    if (!findSymbol(*symbolId, symbol, declaration.nameSpan))
        return;

    if (parameterIds.find(*symbolId) != parameterIds.end())
    {
        report("E_TAC_FUNCTION_MAPPING_MISMATCH",
               "local declaration '" + declaration.name +
                   "' reuses a parameter SymbolId",
               declaration.nameSpan);
        return;
    }
    if (symbol->kind != SymbolKind::LOCAL_VARIABLE)
    {
        report("E_TAC_FUNCTION_MAPPING_MISMATCH",
               "local declaration '" + declaration.name +
                   "' maps to a non-local SymbolKind",
               declaration.nameSpan);
        return;
    }
    if (!symbol->ownerFunction ||
        *symbol->ownerFunction != functionId)
    {
        report("E_TAC_FUNCTION_MAPPING_MISMATCH",
               "local declaration '" + declaration.name +
                   "' maps to a symbol owned by another function",
               declaration.nameSpan);
        return;
    }
    if (symbol->name != declaration.name)
    {
        report("E_TAC_FUNCTION_MAPPING_MISMATCH",
               "local declaration '" + declaration.name +
                   "' does not match symbol name '" + symbol->name + "'",
               declaration.nameSpan);
        return;
    }
    if (!localIds.insert(*symbolId).second)
    {
        report("E_TAC_FUNCTION_MAPPING_MISMATCH",
               "multiple local declarations map to SymbolId " +
                   std::to_string(*symbolId),
               declaration.nameSpan);
    }
}

void GenerationContext::collectLocalDeclarations(
    const Statement &statement, SymbolId functionId,
    const std::unordered_set<SymbolId> &parameterIds,
    std::unordered_set<SymbolId> &localIds)
{
    if (const auto *block =
            dynamic_cast<const BlockStatement *>(&statement))
    {
        for (const StatementPtr &child : block->statements)
        {
            if (!child)
            {
                report("E_TAC_INVALID_AST",
                       "null statement in function body block",
                       block->span);
                continue;
            }
            collectLocalDeclarations(
                *child, functionId, parameterIds, localIds);
        }
        return;
    }

    if (const auto *declaration =
            dynamic_cast<const VariableDeclarationStatement *>(&statement))
    {
        if (!declaration->declaration)
        {
            report("E_TAC_INVALID_AST",
                   "null local declaration statement",
                   declaration->span);
            return;
        }
        validateLocalDeclaration(
            *declaration->declaration, functionId,
            parameterIds, localIds);
        return;
    }

    if (const auto *selection =
            dynamic_cast<const IfStatement *>(&statement))
    {
        if (selection->thenBranch)
        {
            collectLocalDeclarations(
                *selection->thenBranch, functionId,
                parameterIds, localIds);
        }
        else
        {
            report("E_TAC_INVALID_AST",
                   "if statement has no then branch",
                   selection->span);
        }
        if (selection->elseBranch)
        {
            collectLocalDeclarations(
                *selection->elseBranch, functionId,
                parameterIds, localIds);
        }
        return;
    }

    if (const auto *loop =
            dynamic_cast<const WhileStatement *>(&statement))
    {
        if (loop->body)
        {
            collectLocalDeclarations(
                *loop->body, functionId, parameterIds, localIds);
        }
        else
        {
            report("E_TAC_INVALID_AST",
                   "while statement has no body",
                   loop->span);
        }
        return;
    }

    if (const auto *loop =
            dynamic_cast<const DoWhileStatement *>(&statement))
    {
        if (loop->body)
        {
            collectLocalDeclarations(
                *loop->body, functionId, parameterIds, localIds);
        }
        else
        {
            report("E_TAC_INVALID_AST",
                   "do-while statement has no body",
                   loop->span);
        }
        return;
    }

    if (const auto *loop =
            dynamic_cast<const ForStatement *>(&statement))
    {
        switch (loop->initializer.kind)
        {
        case ForInitializer::Kind::NONE:
            if (loop->initializer.declaration)
            {
                report("E_TAC_INVALID_AST",
                       "for initializer NONE carries a declaration",
                       loop->initializer.span);
            }
            if (loop->initializer.expression)
            {
                report("E_TAC_INVALID_AST",
                       "for initializer NONE carries an expression",
                       loop->initializer.span);
            }
            break;
        case ForInitializer::Kind::EXPRESSION:
            if (!loop->initializer.expression)
            {
                report("E_TAC_INVALID_AST",
                       "for expression initializer has no expression",
                       loop->initializer.span);
            }
            if (loop->initializer.declaration)
            {
                report("E_TAC_INVALID_AST",
                       "for expression initializer carries a declaration",
                       loop->initializer.span);
            }
            break;
        case ForInitializer::Kind::DECLARATION:
            if (!loop->initializer.declaration)
            {
                report("E_TAC_INVALID_AST",
                       "for declaration initializer has no declaration",
                       loop->initializer.span);
            }
            else
            {
                validateLocalDeclaration(
                    *loop->initializer.declaration, functionId,
                    parameterIds, localIds);
            }
            if (loop->initializer.expression)
            {
                report("E_TAC_INVALID_AST",
                       "for declaration initializer carries an expression",
                       loop->initializer.span);
            }
            break;
        default:
            report("E_TAC_INVALID_AST",
                   "for statement has an unknown initializer kind",
                   loop->initializer.span);
            break;
        }

        if (loop->body)
        {
            collectLocalDeclarations(
                *loop->body, functionId, parameterIds, localIds);
        }
        else
        {
            report("E_TAC_INVALID_AST",
                   "for statement has no body",
                   loop->span);
        }
        return;
    }

    if (dynamic_cast<const ExpressionStatement *>(&statement) != nullptr ||
        dynamic_cast<const EmptyStatement *>(&statement) != nullptr ||
        dynamic_cast<const BreakStatement *>(&statement) != nullptr ||
        dynamic_cast<const ContinueStatement *>(&statement) != nullptr ||
        dynamic_cast<const ReturnStatement *>(&statement) != nullptr)
    {
        return;
    }

    report("E_TAC_INVALID_AST",
           "unsupported statement node while validating local declarations",
           statement.span);
}

void GenerationContext::validateLocalDeclarationSet(
    SymbolId functionId, const std::string &functionName,
    const std::unordered_set<SymbolId> &astLocalIds,
    const SourceSpan &functionSpan)
{
    std::unordered_set<SymbolId> symbolLocalIds;
    for (const Symbol &symbol : model_.symbolTable().symbols())
    {
        if (symbol.kind != SymbolKind::LOCAL_VARIABLE ||
            symbol.ownerFunction != functionId)
            continue;
        if (!symbolLocalIds.insert(symbol.id).second)
        {
            report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                   "duplicate local SymbolId in function '" +
                       functionName + "'",
                   symbol.declarationSpan);
        }
    }

    for (const SymbolId id : astLocalIds)
    {
        if (symbolLocalIds.find(id) == symbolLocalIds.end())
        {
            report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                   "AST local declaration SymbolId " +
                       std::to_string(id) +
                       " is absent from SymbolTable locals for function '" +
                       functionName + "'",
                   functionSpan);
        }
    }
    for (const Symbol &symbol : model_.symbolTable().symbols())
    {
        if (symbol.kind == SymbolKind::LOCAL_VARIABLE &&
            symbol.ownerFunction == functionId &&
            astLocalIds.find(symbol.id) == astLocalIds.end())
        {
            report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                   "local symbol '" + symbol.name +
                       "' has no matching declaration in function '" +
                       functionName + "'",
                   symbol.declarationSpan);
        }
    }
}

void GenerationContext::buildFunctions()
{
    for (const DeclarationPtr &declarationPtr : unit_.declarations)
    {
        if (!declarationPtr)
            continue;

        const auto *definition =
            dynamic_cast<const FunctionDefinition *>(declarationPtr.get());
        if (definition == nullptr)
            continue;

        functionDefinitionSpans_.push_back(definition->span);
        const std::optional<SymbolId> functionId =
            model_.declarationSymbol(*definition);
        if (!functionId)
        {
            report("E_TAC_MISSING_DECLARATION_SYMBOL",
                   "function definition '" + definition->signature.name +
                       "' has no SemanticModel symbol mapping",
                   definition->span);
            continue;
        }

        const Symbol *functionSymbol = nullptr;
        if (!findSymbol(*functionId, functionSymbol, definition->span))
            continue;
        if (functionSymbol->kind != SymbolKind::FUNCTION)
        {
            report("E_TAC_SYMBOL_KIND_MISMATCH",
                   "function definition '" + definition->signature.name +
                       "' maps to a non-function Symbol",
                   definition->span);
            continue;
        }
        if (definition->signature.name != functionSymbol->name)
        {
            report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                   "function definition '" + definition->signature.name +
                       "' does not match symbol name '" +
                       functionSymbol->name + "'",
                   definition->signature.nameSpan);
        }
        if (!functionSymbol->hasDefinition)
        {
            report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                   "function definition '" + functionSymbol->name +
                       "' maps to a symbol without hasDefinition",
                   definition->span);
        }
        if (!definedFunctionIds_.insert(*functionId).second)
        {
            report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                   "multiple function definitions map to SymbolId " +
                       std::to_string(*functionId),
                   definition->span);
            continue;
        }

        TacType returnType = TacType::VOID;
        if (!toTacType(functionSymbol->type, true, returnType))
        {
            report("E_TAC_INVALID_SYMBOL_TYPE",
                   "function '" + functionSymbol->name +
                       "' has illegal return type " +
                       semanticTypeKindName(functionSymbol->type.kind),
                   definition->span);
            continue;
        }

        TacFunction function;
        function.symbol = *functionId;
        function.sourceName = functionSymbol->name;
        function.returnType = returnType;

        if (functionSymbol->parameterTypes.size() !=
            definition->signature.parameters.size())
        {
            report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                   "function '" + functionSymbol->name +
                       "' parameter metadata does not match its definition",
                   definition->span);
        }

        std::unordered_set<SymbolId> parameterIds;
        for (std::size_t i = 0;
             i < definition->signature.parameters.size(); ++i)
        {
            const std::unique_ptr<ParameterDeclaration> &parameterPtr =
                definition->signature.parameters[i];
            if (!parameterPtr)
            {
                report("E_TAC_INVALID_AST",
                       "null parameter in function '" +
                           functionSymbol->name + "'",
                       definition->span);
                continue;
            }

            const std::optional<SymbolId> parameterId =
                model_.declarationSymbol(*parameterPtr);
            if (!parameterId)
            {
                report("E_TAC_MISSING_DECLARATION_SYMBOL",
                       "parameter '" + parameterPtr->name +
                           "' has no SemanticModel symbol mapping",
                       parameterPtr->span);
                continue;
            }

            const Symbol *parameterSymbol = nullptr;
            if (!findSymbol(*parameterId, parameterSymbol,
                            parameterPtr->span))
                continue;
            if (parameterSymbol->kind != SymbolKind::PARAMETER ||
                parameterSymbol->ownerFunction != *functionId)
            {
                report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                       "parameter '" + parameterPtr->name +
                           "' does not belong to function '" +
                           functionSymbol->name + "'",
                       parameterPtr->span);
                continue;
            }
            if (parameterSymbol->name != parameterPtr->name)
            {
                report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                       "parameter name does not match its Symbol metadata",
                       parameterPtr->span);
                continue;
            }
            if (!parameterIds.insert(*parameterId).second)
            {
                report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                       "duplicate parameter SymbolId in function '" +
                           functionSymbol->name + "'",
                       parameterPtr->span);
                continue;
            }
            if (i >= functionSymbol->parameterTypes.size() ||
                functionSymbol->parameterTypes[i] != parameterSymbol->type)
            {
                report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                       "parameter type does not match function signature metadata",
                       parameterPtr->span);
            }

            TacType parameterType = TacType::INT;
            if (!toTacType(parameterSymbol->type, false, parameterType))
            {
                report("E_TAC_INVALID_SYMBOL_TYPE",
                       "parameter '" + parameterSymbol->name +
                           "' has illegal type " +
                           semanticTypeKindName(parameterSymbol->type.kind),
                       parameterPtr->span);
                continue;
            }
            function.parameters.push_back(
                TacParameter{*parameterId, parameterType,
                             parameterSymbol->name});
        }

        for (const Symbol &symbol : model_.symbolTable().symbols())
        {
            if (symbol.kind == SymbolKind::PARAMETER &&
                symbol.ownerFunction == *functionId &&
                parameterIds.find(symbol.id) == parameterIds.end())
            {
                report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                       "parameter symbol '" + symbol.name +
                           "' has no matching declaration in function '" +
                           functionSymbol->name + "'",
                       symbol.declarationSpan);
            }
        }

        std::unordered_set<SymbolId> astLocalIds;
        if (!definition->body)
        {
            report("E_TAC_INVALID_AST",
                   "function definition '" + functionSymbol->name +
                       "' has no body",
                   definition->span);
        }
        else
        {
            collectLocalDeclarations(
                *definition->body, *functionId,
                parameterIds, astLocalIds);
        }
        validateLocalDeclarationSet(
            *functionId, functionSymbol->name, astLocalIds,
            definition->span);

        for (const Symbol &symbol : model_.symbolTable().symbols())
        {
            if (symbol.kind != SymbolKind::LOCAL_VARIABLE ||
                symbol.ownerFunction != *functionId)
                continue;

            TacType localType = TacType::INT;
            const bool validLocalType =
                isArrayType(symbol.type)
                    ? (arrayLength(symbol.type) >= 1U &&
                       arrayLength(symbol.type) <= 65536U &&
                       toTacType(
                           arrayElementType(symbol.type),
                           false, localType))
                    : toTacType(symbol.type, false, localType);
            if (!validLocalType)
            {
                report("E_TAC_INVALID_SYMBOL_TYPE",
                       "local variable '" + symbol.name +
                           "' has illegal type " +
                           semanticTypeKindName(symbol.type.kind),
                       symbol.declarationSpan);
                continue;
            }
            function.locals.push_back(
                TacLocal{symbol.id, localType, symbol.name});
        }

        program_.functions.push_back(std::move(function));
    }

    for (const Symbol &symbol : model_.symbolTable().symbols())
    {
        if (symbol.kind == SymbolKind::FUNCTION &&
            symbol.hasDefinition &&
            definedFunctionIds_.find(symbol.id) ==
                definedFunctionIds_.end())
        {
            report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                   "defined function '" + symbol.name +
                       "' has no matching FunctionDefinition",
                   symbol.declarationSpan);
        }
    }
}

void GenerationContext::validateOwnedSymbols()
{
    for (const Symbol &symbol : model_.symbolTable().symbols())
    {
        if (symbol.kind != SymbolKind::PARAMETER &&
            symbol.kind != SymbolKind::LOCAL_VARIABLE)
            continue;
        if (!symbol.ownerFunction)
            continue;
        if (definedFunctionIds_.find(*symbol.ownerFunction) ==
            definedFunctionIds_.end())
        {
            report("E_TAC_FUNCTION_MAPPING_MISMATCH",
                   "owned symbol '" + symbol.name +
                       "' refers to a function without a definition mapping",
                   symbol.declarationSpan);
        }
    }
}

bool GenerationContext::buildFunctionBodies()
{
    std::size_t functionIndex = 0;
    for (const DeclarationPtr &declarationPtr : unit_.declarations)
    {
        if (!declarationPtr)
            continue;
        const auto *definition =
            dynamic_cast<const FunctionDefinition *>(declarationPtr.get());
        if (definition == nullptr)
            continue;

        if (functionIndex >= program_.functions.size())
        {
            report(
                "E_TAC_INVALID_FUNCTION_STRUCTURE",
                "function definition has no matching TAC metadata",
                definition->span);
            return false;
        }

        TacFunction metadata =
            std::move(program_.functions[functionIndex]);
        const TacType returnType = metadata.returnType;
        FunctionBuilder builder(std::move(metadata));
        BlockId entryBlock = 0;
        FunctionBuildStatus status = builder.createEntryBlock(entryBlock);
        if (status != FunctionBuildStatus::OK)
        {
            const std::optional<Diagnostic> diagnostic =
                functionBuildDiagnostic(status, definition->span);
            if (diagnostic)
                diagnostics_.push_back(*diagnostic);
            return false;
        }

        FunctionBodyLowerer lowerer(
            *this, builder, entryBlock, *definition, returnType);
        if (!lowerer.lower())
            return false;

        TacFunction finalized;
        status = builder.finalize(finalized);
        if (status != FunctionBuildStatus::OK)
        {
            const std::optional<Diagnostic> diagnostic =
                functionBuildDiagnostic(status, definition->span);
            if (diagnostic)
                diagnostics_.push_back(*diagnostic);
            return false;
        }

        program_.functions[functionIndex] = std::move(finalized);
        ++functionIndex;
    }

    if (functionIndex != program_.functions.size())
    {
        report(
            "E_TAC_INVALID_FUNCTION_STRUCTURE",
            "TAC function metadata has no matching definition",
            unit_.span);
        return false;
    }
    return true;
}

TacGenerationResult GenerationContext::finish()
{
    if (finished_)
    {
        DiagnosticList repeated = completedDiagnostics_;
        repeated.push_back(
            Diagnostic{"E_TAC_GENERATION_ALREADY_FINISHED",
                       "TAC generation context has already finished",
                       unit_.span, DiagnosticSeverity::Error});
        return TacGenerationResult::failure(std::move(repeated));
    }

    finished_ = true;
    buildMetadata();
    if (!hasErrors())
        (void)buildFunctionBodies();
    completedDiagnostics_ = diagnostics_;

    for (const Diagnostic &diagnostic : completedDiagnostics_)
    {
        if (diagnostic.severity == DiagnosticSeverity::Error)
            return TacGenerationResult::failure(
                completedDiagnostics_);
    }

    return TacGenerationResult::success(std::move(program_));
}

}

}
