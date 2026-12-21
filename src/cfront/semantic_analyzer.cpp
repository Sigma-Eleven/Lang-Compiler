#include "cfront/semantic_analyzer.hpp"

#include "semantic_analyzer_internal.hpp"

#include <cstdint>
#include <limits>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

namespace cfront
{

bool SemanticResult::hasErrors() const noexcept
{
    for (const Diagnostic &diagnostic : diagnostics)
    {
        if (diagnostic.severity == DiagnosticSeverity::Error)
            return true;
    }
    return false;
}

SemanticResult SemanticAnalyzer::analyze(const TranslationUnit &unit) const
{
    detail::SemanticAnalysisContext context;
    return context.run(unit);
}

namespace detail
{

namespace
{

constexpr std::uint64_t kLocalArrayBudget = 1048576U;
constexpr std::uint64_t kGlobalArrayBudget = 8388608U;

bool isArrayLengthConstantExpression(const Expression &expression)
{
    if (dynamic_cast<const IntegerLiteralExpression *>(&expression) ||
        dynamic_cast<const FloatLiteralExpression *>(&expression) ||
        dynamic_cast<const CharacterLiteralExpression *>(&expression))
    {
        return true;
    }
    if (const auto *unary =
            dynamic_cast<const UnaryExpression *>(&expression))
    {
        return unary->operand &&
               isArrayLengthConstantExpression(*unary->operand);
    }
    if (const auto *binary =
            dynamic_cast<const BinaryExpression *>(&expression))
    {
        return binary->left && binary->right &&
               isArrayLengthConstantExpression(*binary->left) &&
               isArrayLengthConstantExpression(*binary->right);
    }
    if (const auto *cast =
            dynamic_cast<const CastExpression *>(&expression))
    {
        return cast->operand &&
               isArrayLengthConstantExpression(*cast->operand);
    }
    return false;
}

} // namespace

SemanticResult SemanticAnalysisContext::run(const TranslationUnit &unit)
{
    model_ = SemanticModel{};
    diagnostics_.clear();
    callSites_.clear();
    globalArrayBytes_ = 0;
    localArrayBytes_ = 0;

    analyzeGlobalDeclarations(unit);
    checkCalledFunctionsHaveDefinitions();

    SemanticResult result;
    result.success = !hasErrors();
    result.diagnostics = std::move(diagnostics_);
    if (result.success)
        result.model = std::make_unique<SemanticModel>(std::move(model_));
    return result;
}

void SemanticAnalysisContext::report(
    const char *code, std::string message, const SourceSpan &span)
{
    diagnostics_.push_back(
        {code, std::move(message), span, DiagnosticSeverity::Error});
}

bool SemanticAnalysisContext::hasErrors() const noexcept
{
    for (const Diagnostic &diagnostic : diagnostics_)
    {
        if (diagnostic.severity == DiagnosticSeverity::Error)
            return true;
    }
    return false;
}

void SemanticAnalysisContext::analyzeGlobalDeclarations(
    const TranslationUnit &unit)
{
    for (const DeclarationPtr &declarationPtr : unit.declarations)
    {
        if (!declarationPtr)
        {
            report("E_SEM_INVALID_AST",
                   "null top-level declaration",
                   unit.span);
            continue;
        }

        const Declaration &declaration = *declarationPtr;
        if (const auto *variable =
                dynamic_cast<const VariableDeclaration *>(&declaration))
        {
            analyzeGlobalVariable(*variable);
        }
        else if (const auto *prototype =
                     dynamic_cast<const FunctionDeclaration *>(&declaration))
        {
            (void)analyzeFunctionDeclaration(*prototype);
        }
        else if (const auto *definition =
                     dynamic_cast<const FunctionDefinition *>(&declaration))
        {
            (void)analyzeFunctionDefinition(*definition);
        }
        else
        {
            report("E_SEM_INVALID_DECLARATION",
                   "declaration is not valid at translation-unit scope",
                   declaration.span);
        }
    }
}

void SemanticAnalysisContext::validateVariableType(
    const VariableDeclaration &declaration, SemanticType &type)
{
    const SemanticType elementType =
        semanticTypeFromSpecifier(declaration.type.kind);
    if (!declaration.array)
    {
        type = elementType;
        if (type.kind == SemanticTypeKind::VOID)
        {
            report("E_SEM_VOID_VARIABLE",
                   "variable '" + declaration.name +
                       "' cannot have type void",
                   declaration.type.span);
            type = SemanticType::errorType();
        }
        return;
    }

    std::optional<std::uint32_t> length;
    if (declaration.array->length)
        length = analyzeArrayLength(*declaration.array->length);

    if (!isScalarNumeric(elementType))
    {
        report("E_SEM_ARRAY_ELEMENT_TYPE",
               "array '" + declaration.name +
                   "' element type must be int, float or char",
               declaration.type.span);
        type = SemanticType::errorType();
        return;
    }
    if (!length)
    {
        type = SemanticType::errorType();
        return;
    }
    type = SemanticType::arrayType(elementType.kind, *length);
}

std::optional<std::uint32_t>
SemanticAnalysisContext::analyzeArrayLength(
    const Expression &lengthExpression)
{
    const SemanticType lengthType = analyzeExpression(lengthExpression);
    if (isErrorType(lengthType))
        return std::nullopt;
    if (lengthType.kind != SemanticTypeKind::INT &&
        lengthType.kind != SemanticTypeKind::CHAR)
    {
        report("E_SEM_ARRAY_LENGTH_TYPE",
               "array length must have integer type",
               lengthExpression.span);
        return std::nullopt;
    }
    if (!isArrayLengthConstantExpression(lengthExpression))
    {
        report("E_SEM_ARRAY_LENGTH_NOT_CONSTANT",
               "array length must be a compile-time constant expression",
               lengthExpression.span);
        return std::nullopt;
    }
    if (!applyImplicitConversion(
            lengthExpression, SemanticType::intType(),
            "E_SEM_ARRAY_LENGTH_TYPE", lengthExpression.span, false))
    {
        return std::nullopt;
    }

    const ExpressionInfo &info =
        model_.expressionInfo(lengthExpression);
    const ConstantValue converted = convertConstant(
        info.constantValue, info.type, SemanticType::intType());
    const std::int64_t *constant = std::get_if<std::int64_t>(&converted);
    if (constant == nullptr)
    {
        report("E_SEM_ARRAY_LENGTH_NOT_CONSTANT",
               "array length must be a compile-time constant expression",
               lengthExpression.span);
        return std::nullopt;
    }
    if (*constant < 1 || *constant > 65536)
    {
        report("E_SEM_ARRAY_LENGTH_RANGE",
               "array length must be in the range 1..65536",
               lengthExpression.span);
        return std::nullopt;
    }
    return static_cast<std::uint32_t>(*constant);
}

bool SemanticAnalysisContext::accountArrayBudget(
    SemanticType type, bool global, const SourceSpan &span)
{
    if (!isArrayType(type))
        return true;

    const std::uint64_t length = arrayLength(type);
    const std::uint64_t elementSize =
        type.arrayElementKind == SemanticTypeKind::CHAR ? 1U : 8U;
    const std::uint64_t limit =
        global ? kGlobalArrayBudget : kLocalArrayBudget;
    std::uint64_t &total =
        global ? globalArrayBytes_ : localArrayBytes_;

    if (length >
        std::numeric_limits<std::uint64_t>::max() / elementSize)
    {
        report("E_SEM_ARRAY_MEMORY_LIMIT",
               global ? "global array storage exceeds 8 MiB"
                      : "local array storage exceeds 1 MiB",
               span);
        return false;
    }
    const std::uint64_t bytes = length * elementSize;
    if (bytes > limit || total > limit - bytes)
    {
        report("E_SEM_ARRAY_MEMORY_LIMIT",
               global ? "global array storage exceeds 8 MiB"
                      : "local array storage exceeds 1 MiB",
               span);
        return false;
    }
    total += bytes;
    return true;
}

void SemanticAnalysisContext::analyzeGlobalVariable(
    const VariableDeclaration &declaration)
{
    SemanticType type;
    validateVariableType(declaration, type);
    if (isArrayType(type))
    {
        (void)accountArrayBudget(
            type, true, declaration.nameSpan);
    }

    const std::optional<SymbolId> existing =
        model_.symbolTable().findGlobal(declaration.name);
    if (existing)
    {
        const Symbol &symbol = model_.symbolTable().symbol(*existing);
        if (symbol.kind == SymbolKind::FUNCTION)
        {
            report("E_SEM_NAME_CONFLICT",
                   "global variable '" + declaration.name +
                       "' conflicts with a function of the same name",
                   declaration.nameSpan);
        }
        else
        {
            report("E_SEM_DUPLICATE_DECLARATION",
                   "duplicate global variable '" + declaration.name + "'",
                   declaration.nameSpan);
        }
    }

    const SymbolId id = model_.symbolTable().createSymbol(
        declaration.name, SymbolKind::GLOBAL_VARIABLE, type,
        declaration.span, std::nullopt);
    if (!existing)
        model_.symbolTable().bind(0, declaration.name, id);
    model_.recordDeclarationSymbol(declaration, id);

    if (!declaration.initializer)
        return;

    const SemanticType initializerType =
        analyzeExpression(*declaration.initializer);
    if (isErrorType(initializerType))
        return;
    if (isVoid(initializerType))
    {
        report("E_SEM_VOID_VALUE",
               "global initializer expression has no value",
               declaration.initializer->span);
        return;
    }

    if (!applyImplicitConversion(
            *declaration.initializer, type,
            "E_SEM_INCOMPATIBLE_INITIALIZATION",
            declaration.initializer->span, true))
    {
        return;
    }

    const ExpressionInfo &info =
        model_.expressionInfo(*declaration.initializer);
    if (std::holds_alternative<std::monostate>(info.constantValue))
    {
        report("E_SEM_GLOBAL_INITIALIZER_NOT_CONSTANT",
               "global initializer must be a constant expression",
               declaration.initializer->span);
    }
}

void SemanticAnalysisContext::validateParameterList(
    const FunctionSignature &signature, bool checkDuplicateNames)
{
    std::unordered_map<std::string, bool> names;
    for (const auto &parameterPtr : signature.parameters)
    {
        if (!parameterPtr)
            continue;
        const ParameterDeclaration &parameter = *parameterPtr;
        const SemanticType type =
            semanticTypeFromSpecifier(parameter.type.kind);
        if (type.kind == SemanticTypeKind::VOID)
        {
            report("E_SEM_VOID_PARAMETER",
                   "parameter '" + parameter.name + "' cannot have type void",
                   parameter.type.span);
        }
        if (checkDuplicateNames && !names.emplace(parameter.name, true).second)
        {
            report("E_SEM_DUPLICATE_DECLARATION",
                   "duplicate parameter '" + parameter.name + "'",
                   parameter.nameSpan);
        }
    }
}

bool SemanticAnalysisContext::signaturesCompatible(
    const Symbol &symbol, const FunctionSignature &signature) const
{
    const SemanticType returnType =
        semanticTypeFromSpecifier(signature.returnType.kind);
    if (symbol.type != returnType ||
        symbol.parameterTypes.size() != signature.parameters.size())
        return false;

    for (std::size_t i = 0; i < signature.parameters.size(); ++i)
    {
        const TypeSpecifierKind parameterKind =
            signature.parameters[i]->type.kind;
        SemanticType parameterType =
            semanticTypeFromSpecifier(parameterKind);
        if (parameterType.kind == SemanticTypeKind::VOID)
            parameterType = SemanticType::errorType();
        if (symbol.parameterTypes[i] != parameterType)
            return false;
    }
    return true;
}

SymbolId SemanticAnalysisContext::registerFunction(
    const FunctionSignature &signature, bool isDefinition,
    const SourceSpan &span)
{
    validateParameterList(signature, true);

    const SemanticType returnType =
        semanticTypeFromSpecifier(signature.returnType.kind);
    std::vector<SemanticType> parameterTypes;
    parameterTypes.reserve(signature.parameters.size());
    for (const auto &parameter : signature.parameters)
    {
        SemanticType type =
            semanticTypeFromSpecifier(parameter->type.kind);
        if (type.kind == SemanticTypeKind::VOID)
            type = SemanticType::errorType();
        parameterTypes.push_back(type);
    }

    const std::optional<SymbolId> existing =
        model_.symbolTable().findGlobal(signature.name);
    if (!existing)
    {
        const SymbolId id = model_.symbolTable().createSymbol(
            signature.name, SymbolKind::FUNCTION, returnType,
            span, std::nullopt);
        Symbol &symbol = model_.symbolTable().symbol(id);
        symbol.parameterTypes = std::move(parameterTypes);
        symbol.hasDefinition = isDefinition;
        model_.symbolTable().bind(0, signature.name, id);
        return id;
    }

    Symbol &symbol = model_.symbolTable().symbol(*existing);
    if (symbol.kind != SymbolKind::FUNCTION)
    {
        report("E_SEM_NAME_CONFLICT",
               "function '" + signature.name +
                   "' conflicts with a global variable of the same name",
               signature.nameSpan);
        const SymbolId id = model_.symbolTable().createSymbol(
            signature.name, SymbolKind::FUNCTION, returnType,
            span, std::nullopt);
        Symbol &unbound = model_.symbolTable().symbol(id);
        unbound.parameterTypes = std::move(parameterTypes);
        unbound.hasDefinition = isDefinition;
        return id;
    }

    if (!signaturesCompatible(symbol, signature))
    {
        if (isDefinition)
        {
            report("E_SEM_FUNCTION_DEFINITION_MISMATCH",
                   "function definition '" + signature.name +
                       "' does not match its prior declaration",
                   signature.nameSpan);
        }
        else
        {
            report("E_SEM_INCOMPATIBLE_FUNCTION_DECLARATION",
                   "incompatible redeclaration of function '" +
                       signature.name + "'",
                   signature.nameSpan);
        }
    }

    if (isDefinition)
    {
        if (symbol.hasDefinition)
        {
            report("E_SEM_FUNCTION_REDEFINITION",
                   "duplicate definition of function '" +
                       signature.name + "'",
                   signature.nameSpan);
        }
        else
        {
            symbol.hasDefinition = true;
        }
    }
    return symbol.id;
}

SymbolId SemanticAnalysisContext::analyzeFunctionDeclaration(
    const FunctionDeclaration &declaration)
{
    const SymbolId id = registerFunction(
        declaration.signature, false, declaration.span);
    model_.recordDeclarationSymbol(declaration, id);
    return id;
}

SymbolId SemanticAnalysisContext::analyzeFunctionDefinition(
    const FunctionDefinition &definition)
{
    const SymbolId id = registerFunction(
        definition.signature, true, definition.span);
    model_.recordDeclarationSymbol(definition, id);
    analyzeFunctionBody(definition, id);
    return id;
}

void SemanticAnalysisContext::declareParameter(
    const ParameterDeclaration &parameter, SymbolId functionId)
{
    SemanticType type =
        semanticTypeFromSpecifier(parameter.type.kind);
    if (type.kind == SemanticTypeKind::VOID)
        type = SemanticType::errorType();

    const bool duplicate =
        model_.symbolTable().lookupInCurrentScope(parameter.name).has_value();

    const SymbolId id = model_.symbolTable().createSymbol(
        parameter.name, SymbolKind::PARAMETER, type,
        parameter.span, functionId);
    if (!duplicate)
        model_.symbolTable().bind(
            model_.symbolTable().currentScope(), parameter.name, id);
    model_.recordDeclarationSymbol(parameter, id);
}

void SemanticAnalysisContext::analyzeFunctionBody(
    const FunctionDefinition &definition, SymbolId functionId)
{
    currentFunction_ = functionId;
    currentReturnType_ =
        semanticTypeFromSpecifier(definition.signature.returnType.kind);
    currentDefinition_ = &definition;
    loopDepth_ = 0;
    localArrayBytes_ = 0;

    (void)model_.symbolTable().pushScope();
    for (const auto &parameter : definition.signature.parameters)
        declareParameter(*parameter, functionId);

    ControlFlow flow{true, false, false};
    if (definition.body)
        flow = analyzeBlock(*definition.body, false);
    else
        report("E_SEM_INVALID_AST",
               "function definition has no body",
               definition.span);

    const bool returnIsVoid =
        currentReturnType_.kind == SemanticTypeKind::VOID;
    if (!returnIsVoid &&
        currentReturnType_.kind != SemanticTypeKind::ERROR &&
        flow.fallsThrough)
    {
        report("E_SEM_MISSING_RETURN",
               "non-void function '" + definition.signature.name +
                   "' can reach its end without returning a value",
               definition.body ? definition.body->span : definition.span);
    }

    FunctionFlowInfo functionFlow;
    functionFlow.reachableEnd = flow.fallsThrough;
    functionFlow.requiresImplicitVoidReturn =
        returnIsVoid && flow.fallsThrough;
    model_.recordFunctionFlow(definition, functionFlow);

    (void)model_.symbolTable().popScope();
    currentFunction_.reset();
    currentDefinition_ = nullptr;
    currentReturnType_ = SemanticType::errorType();
    loopDepth_ = 0;
    localArrayBytes_ = 0;
}

SemanticType SemanticAnalysisContext::declareLocalVariable(
    const VariableDeclaration &declaration,
    std::optional<SymbolId> ownerFunction)
{
    SemanticType type;
    validateVariableType(declaration, type);
    if (isArrayType(type))
    {
        (void)accountArrayBudget(
            type, false, declaration.nameSpan);
    }

    const bool duplicate =
        model_.symbolTable().lookupInCurrentScope(declaration.name).has_value();
    if (duplicate)
    {
        report("E_SEM_DUPLICATE_DECLARATION",
               "duplicate declaration of '" + declaration.name +
                   "' in the same scope",
               declaration.nameSpan);
    }

    const SymbolId id = model_.symbolTable().createSymbol(
        declaration.name, SymbolKind::LOCAL_VARIABLE, type,
        declaration.span, ownerFunction);
    if (!duplicate)
    {
        model_.symbolTable().bind(
            model_.symbolTable().currentScope(), declaration.name, id);
    }
    model_.recordDeclarationSymbol(declaration, id);

    if (declaration.initializer)
    {
        const SemanticType initializerType =
            analyzeExpression(*declaration.initializer);
        if (!isErrorType(initializerType) &&
            !isErrorType(type))
        {
            if (isVoid(initializerType))
            {
                report("E_SEM_VOID_VALUE",
                       "initializer expression has no value",
                       declaration.initializer->span);
            }
            else
            {
                (void)applyImplicitConversion(
                    *declaration.initializer, type,
                    "E_SEM_INCOMPATIBLE_INITIALIZATION",
                    declaration.initializer->span, true);
            }
        }
    }
    return type;
}

ControlFlow SemanticAnalysisContext::analyzeBlock(
    const BlockStatement &block, bool createScope)
{
    if (createScope)
        (void)model_.symbolTable().pushScope();

    ControlFlow result{true, false, false};
    bool prefixFallsThrough = true;
    for (const StatementPtr &statement : block.statements)
    {
        if (!statement)
        {
            report("E_SEM_INVALID_AST", "null statement in block", block.span);
            continue;
        }
        const ControlFlow child = analyzeStatement(*statement);
        if (prefixFallsThrough)
        {
            result.canBreak = result.canBreak || child.canBreak;
            result.canContinue = result.canContinue || child.canContinue;
            result.fallsThrough = child.fallsThrough;
        }
        prefixFallsThrough = result.fallsThrough;
    }

    if (createScope)
        (void)model_.symbolTable().popScope();
    return result;
}

void SemanticAnalysisContext::analyzeLocalDeclarationStatement(
    const VariableDeclarationStatement &statement)
{
    if (!statement.declaration)
    {
        report("E_SEM_INVALID_AST",
               "null local declaration", statement.span);
        return;
    }
    (void)declareLocalVariable(
        *statement.declaration, currentFunction_);
}

ControlFlow SemanticAnalysisContext::analyzeIf(const IfStatement &statement)
{
    (void)analyzeCondition(*statement.condition, "if");
    ControlFlow thenFlow{true, false, false};
    ControlFlow elseFlow{true, false, false};
    if (statement.thenBranch)
        thenFlow = analyzeStatement(*statement.thenBranch);
    if (statement.elseBranch)
        elseFlow = analyzeStatement(*statement.elseBranch);
    return {
        thenFlow.fallsThrough || elseFlow.fallsThrough,
        thenFlow.canBreak || elseFlow.canBreak,
        thenFlow.canContinue || elseFlow.canContinue
    };
}

ControlFlow SemanticAnalysisContext::analyzeWhile(
    const WhileStatement &statement)
{
    (void)analyzeCondition(*statement.condition, "while");
    ++loopDepth_;
    if (statement.body)
        (void)analyzeStatement(*statement.body);
    --loopDepth_;
    // A while condition may be false initially; breaks are consumed here.
    return {true, false, false};
}

ControlFlow SemanticAnalysisContext::analyzeDoWhile(
    const DoWhileStatement &statement)
{
    ++loopDepth_;
    ControlFlow bodyFlow{true, false, false};
    if (statement.body)
        bodyFlow = analyzeStatement(*statement.body);
    --loopDepth_;
    (void)analyzeCondition(*statement.condition, "do-while");
    const bool canReachCondition =
        bodyFlow.fallsThrough || bodyFlow.canContinue;
    return {canReachCondition || bodyFlow.canBreak, false, false};
}

ControlFlow SemanticAnalysisContext::analyzeFor(const ForStatement &statement)
{
    (void)model_.symbolTable().pushScope();

    if (statement.initializer.kind == ForInitializer::Kind::DECLARATION)
    {
        if (statement.initializer.declaration)
        {
            (void)declareLocalVariable(
                *statement.initializer.declaration, currentFunction_);
        }
    }
    else if (statement.initializer.kind ==
                 ForInitializer::Kind::EXPRESSION &&
             statement.initializer.expression)
    {
        (void)analyzeExpression(*statement.initializer.expression);
    }

    if (statement.condition)
        (void)analyzeCondition(*statement.condition, "for");
    if (statement.iteration)
        (void)analyzeExpression(*statement.iteration);

    ++loopDepth_;
    if (statement.body)
        (void)analyzeStatement(*statement.body);
    --loopDepth_;

    (void)model_.symbolTable().popScope();
    // A for loop may execute zero times; breaks are consumed here.
    return {true, false, false};
}

ControlFlow SemanticAnalysisContext::analyzeReturn(
    const ReturnStatement &statement)
{
    if (!currentFunction_)
    {
        report("E_SEM_RETURN_OUTSIDE_FUNCTION",
               "return statement is not inside a function",
               statement.span);
        if (statement.value)
            (void)analyzeExpression(*statement.value);
        return {false, false, false};
    }

    if (statement.value)
        (void)analyzeExpression(*statement.value);

    if (currentReturnType_.kind == SemanticTypeKind::VOID)
    {
        if (statement.value)
        {
            report("E_SEM_RETURN_VALUE_IN_VOID_FUNCTION",
                   "void function must not return a value",
                   statement.value->span);
        }
        return {false, false, false};
    }

    if (currentReturnType_.kind == SemanticTypeKind::ERROR)
        return {false, false, false};

    if (!statement.value)
    {
        report("E_SEM_RETURN_VALUE_REQUIRED",
               "non-void function must return a value",
               statement.span);
        return {false, false, false};
    }

    const SemanticType actual =
        model_.expressionInfo(*statement.value).type;
    if (isErrorType(actual))
        return {false, false, false};
    if (isVoid(actual))
    {
        report("E_SEM_VOID_VALUE",
               "return expression has no value",
               statement.value->span);
        return {false, false, false};
    }

    (void)applyImplicitConversion(
        *statement.value, currentReturnType_,
        "E_SEM_RETURN_TYPE_MISMATCH", statement.value->span, true);
    return {false, false, false};
}

ControlFlow SemanticAnalysisContext::analyzeBreak(
    const BreakStatement &statement)
{
    if (loopDepth_ == 0)
    {
        report("E_SEM_BREAK_OUTSIDE_LOOP",
               "break is only valid inside a loop",
               statement.span);
    }
    return {false, true, false};
}

ControlFlow SemanticAnalysisContext::analyzeContinue(
    const ContinueStatement &statement)
{
    if (loopDepth_ == 0)
    {
        report("E_SEM_CONTINUE_OUTSIDE_LOOP",
               "continue is only valid inside a loop",
               statement.span);
    }
    return {false, false, true};
}

void SemanticAnalysisContext::analyzeExpressionStatement(
    const ExpressionStatement &statement)
{
    if (statement.expression)
        (void)analyzeExpression(*statement.expression);
    else
        report("E_SEM_INVALID_AST",
               "null expression statement", statement.span);
}

ControlFlow SemanticAnalysisContext::analyzeStatement(
    const Statement &statement)
{
    ControlFlow flow{true, false, false};
    if (const auto *block =
            dynamic_cast<const BlockStatement *>(&statement))
        flow = analyzeBlock(*block, true);
    else if (const auto *declaration =
                 dynamic_cast<const VariableDeclarationStatement *>(&statement))
    {
        analyzeLocalDeclarationStatement(*declaration);
    }
    else if (const auto *expression =
                 dynamic_cast<const ExpressionStatement *>(&statement))
        analyzeExpressionStatement(*expression);
    else if (const auto *ifStatement =
                 dynamic_cast<const IfStatement *>(&statement))
        flow = analyzeIf(*ifStatement);
    else if (const auto *whileStatement =
                 dynamic_cast<const WhileStatement *>(&statement))
        flow = analyzeWhile(*whileStatement);
    else if (const auto *doWhile =
                 dynamic_cast<const DoWhileStatement *>(&statement))
        flow = analyzeDoWhile(*doWhile);
    else if (const auto *forStatement =
                 dynamic_cast<const ForStatement *>(&statement))
        flow = analyzeFor(*forStatement);
    else if (const auto *returned =
                 dynamic_cast<const ReturnStatement *>(&statement))
        flow = analyzeReturn(*returned);
    else if (const auto *broken =
                 dynamic_cast<const BreakStatement *>(&statement))
        flow = analyzeBreak(*broken);
    else if (const auto *continued =
                 dynamic_cast<const ContinueStatement *>(&statement))
        flow = analyzeContinue(*continued);
    else if (dynamic_cast<const EmptyStatement *>(&statement) != nullptr)
        flow = {true, false, false};
    else
    {
        report("E_SEM_INVALID_AST",
               "unsupported statement node",
               statement.span);
        flow = {true, false, false};
    }

    model_.recordStatementFlow(
        statement, {flow.fallsThrough, flow.canBreak, flow.canContinue});
    return flow;
}

void SemanticAnalysisContext::checkCalledFunctionsHaveDefinitions()
{
    for (const auto &entry : callSites_)
    {
        const Symbol &symbol = model_.symbolTable().symbol(entry.first);
        if (symbol.hasDefinition)
            continue;
        for (const SourceSpan &span : entry.second)
        {
            report("E_SEM_UNDEFINED_FUNCTION_DEFINITION",
                   "called function '" + symbol.name +
                       "' has no definition in this translation unit",
                   span);
        }
    }
}

}
}
