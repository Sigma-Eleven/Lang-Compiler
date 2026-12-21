#include "tac_generator_internal.hpp"

#include "cfront/ast.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace cfront::detail
{

namespace
{

bool toTacType(SemanticType source, TacType &target) noexcept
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
    case SemanticTypeKind::ARRAY:
    case SemanticTypeKind::ERROR:
        return false;
    }
    return false;
}

bool isScalarType(TacType type) noexcept
{
    return type == TacType::INT ||
           type == TacType::FLOAT ||
           type == TacType::CHAR;
}

bool zeroConstant(TacType type, TacConstant &value) noexcept
{
    switch (type)
    {
    case TacType::INT:
        value = IntConstant{0};
        return true;
    case TacType::FLOAT:
        value = FloatConstant{0};
        return true;
    case TacType::CHAR:
        value = CharConstant{0};
        return true;
    case TacType::VOID:
        return false;
    }
    return false;
}

template <typename T>
class StackPopGuard
{
public:
    explicit StackPopGuard(std::vector<T> &stack) noexcept
        : stack_(stack)
    {
    }

    StackPopGuard(const StackPopGuard &) = delete;
    StackPopGuard &operator=(const StackPopGuard &) = delete;

    ~StackPopGuard()
    {
        stack_.pop_back();
    }

private:
    std::vector<T> &stack_;
};

} // namespace

FunctionBodyLowerer::FunctionBodyLowerer(
    GenerationContext &context, FunctionBuilder &builder,
    BlockId entryBlock, const FunctionDefinition &definition,
    TacType returnType) noexcept
    : context_(context),
      builder_(builder),
      definition_(definition),
      returnType_(returnType),
      currentBlock_(entryBlock)
{
}

bool FunctionBodyLowerer::fail() noexcept
{
    failed_ = true;
    return false;
}

bool FunctionBodyLowerer::appendInstruction(
    TacInstruction instruction, const SourceSpan &span)
{
    if (failed_)
        return false;
    if (!currentBlock_)
    {
        context_.report(
            "E_TAC_INVALID_BLOCK_STRUCTURE",
            "cannot append an instruction without an open basic block",
            span);
        return fail();
    }
    return appendInstructionTo(
        *currentBlock_, std::move(instruction), span);
}

bool FunctionBodyLowerer::appendInstructionTo(
    BlockId block, TacInstruction instruction, const SourceSpan &span)
{
    if (failed_)
        return false;

    const FunctionBuildStatus status =
        builder_.appendInstruction(block, std::move(instruction));
    if (status == FunctionBuildStatus::OK)
        return true;

    const std::optional<Diagnostic> diagnostic =
        functionBuildDiagnostic(status, span);
    if (diagnostic)
        context_.diagnostics_.push_back(*diagnostic);
    return fail();
}

bool FunctionBodyLowerer::terminateBlock(
    BlockId block, TacInstruction terminator, const SourceSpan &span)
{
    if (failed_)
        return false;

    const FunctionBuildStatus status =
        builder_.terminateBlock(block, std::move(terminator));
    if (status == FunctionBuildStatus::OK)
        return true;

    const std::optional<Diagnostic> diagnostic =
        functionBuildDiagnostic(status, span);
    if (diagnostic)
        context_.diagnostics_.push_back(*diagnostic);
    return fail();
}

bool FunctionBodyLowerer::createBlock(
    BlockId &block, const SourceSpan &span)
{
    if (failed_)
        return false;

    const FunctionBuildStatus status = builder_.createBlock(block);
    if (status == FunctionBuildStatus::OK)
        return true;

    const std::optional<Diagnostic> diagnostic =
        functionBuildDiagnostic(status, span);
    if (diagnostic)
        context_.diagnostics_.push_back(*diagnostic);
    return fail();
}

bool FunctionBodyLowerer::readStatementFlow(
    const Statement &statement, ControlFlowInfo &flow)
{
    if (failed_)
        return false;

    const std::optional<ControlFlowInfo> recorded =
        context_.model_.statementFlow(statement);
    if (!recorded)
    {
        context_.report(
            "E_TAC_MISSING_CONTROL_FLOW_INFO",
            "statement has no SemanticModel control-flow information",
            statement.span);
        return fail();
    }
    flow = *recorded;
    return true;
}

bool FunctionBodyLowerer::lower()
{
    if (failed_)
        return false;
    if (!definition_.body)
    {
        context_.report(
            "E_TAC_INVALID_AST",
            "function definition has no body",
            definition_.span);
        return fail();
    }

    const std::optional<FunctionFlowInfo> flow =
        context_.model_.functionFlow(definition_);
    if (!flow)
    {
        context_.report(
            "E_TAC_MISSING_CONTROL_FLOW_INFO",
            "function definition has no SemanticModel control-flow information",
            definition_.span);
        return fail();
    }

    if (returnType_ == TacType::VOID)
    {
        if (flow->requiresImplicitVoidReturn != flow->reachableEnd)
        {
            context_.report(
                "E_TAC_CONTROL_FLOW_MISMATCH",
                "void function flow metadata is inconsistent",
                definition_.span);
            return fail();
        }
    }
    else if (flow->requiresImplicitVoidReturn || flow->reachableEnd)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "non-void function metadata requires a synthesized return",
            definition_.span);
        return fail();
    }

    if (!lowerBlock(*definition_.body))
        return false;

    const bool generatedFallsThrough = currentBlock_.has_value();
    if (generatedFallsThrough != flow->reachableEnd)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "generated function flow does not match SemanticModel",
            definition_.span);
        return fail();
    }

    if (!currentBlock_)
    {
        if (flow->requiresImplicitVoidReturn)
        {
            context_.report(
                "E_TAC_CONTROL_FLOW_MISMATCH",
                "required implicit void return has no reachable open block",
                definition_.span);
            return fail();
        }
        return true;
    }

    if (returnType_ != TacType::VOID ||
        !flow->requiresImplicitVoidReturn)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "open function exit is not permitted by SemanticModel",
            definition_.span);
        return fail();
    }

    if (!terminateBlock(
            *currentBlock_,
            ReturnInstruction{std::nullopt, definition_.body->span},
            definition_.body->span))
        return false;
    currentBlock_.reset();
    return true;
}

bool FunctionBodyLowerer::lowerStatement(const Statement &statement)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;

    if (const auto *block =
            dynamic_cast<const BlockStatement *>(&statement))
        return lowerBlock(*block);
    if (const auto *declaration =
            dynamic_cast<const VariableDeclarationStatement *>(&statement))
    {
        if (!declaration->declaration)
        {
            context_.report(
                "E_TAC_INVALID_AST",
                "null local declaration statement",
                declaration->span);
            return fail();
        }
        return lowerLocalDeclaration(*declaration->declaration);
    }
    if (const auto *expression =
            dynamic_cast<const ExpressionStatement *>(&statement))
        return lowerExpressionStatement(*expression);
    if (const auto *selection =
            dynamic_cast<const IfStatement *>(&statement))
        return lowerIf(*selection);
    if (const auto *loop =
            dynamic_cast<const WhileStatement *>(&statement))
        return lowerWhile(*loop);
    if (const auto *loop =
            dynamic_cast<const DoWhileStatement *>(&statement))
        return lowerDoWhile(*loop);
    if (const auto *loop =
            dynamic_cast<const ForStatement *>(&statement))
        return lowerFor(*loop);
    if (const auto *broken =
            dynamic_cast<const BreakStatement *>(&statement))
        return lowerBreak(*broken);
    if (const auto *continued =
            dynamic_cast<const ContinueStatement *>(&statement))
        return lowerContinue(*continued);
    if (const auto *returned =
            dynamic_cast<const ReturnStatement *>(&statement))
        return lowerReturn(*returned);
    if (dynamic_cast<const EmptyStatement *>(&statement) != nullptr)
        return true;

    context_.report(
        "E_TAC_INVALID_AST",
        "unsupported statement node in function body",
        statement.span);
    return fail();
}

bool FunctionBodyLowerer::lowerBlock(const BlockStatement &block)
{
    if (failed_)
        return false;

    for (const StatementPtr &statement : block.statements)
    {
        if (!statement)
        {
            context_.report(
                "E_TAC_INVALID_AST",
                "null statement in function body block",
                block.span);
            return fail();
        }
        if (!lowerStatement(*statement))
            return false;
    }
    return true;
}

bool FunctionBodyLowerer::lowerLocalDeclaration(
    const VariableDeclaration &declaration)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;

    const std::optional<SymbolId> symbolId =
        context_.model_.declarationSymbol(declaration);
    if (!symbolId)
    {
        context_.report(
            "E_TAC_MISSING_DECLARATION_SYMBOL",
            "local declaration '" + declaration.name +
                "' has no SemanticModel symbol mapping",
            declaration.nameSpan);
        return fail();
    }

    const Symbol *symbol = nullptr;
    if (!context_.findSymbol(*symbolId, symbol, declaration.nameSpan))
        return fail();

    const std::optional<SymbolId> functionId =
        context_.model_.declarationSymbol(definition_);
    if (!functionId ||
        symbol->kind != SymbolKind::LOCAL_VARIABLE ||
        symbol->ownerFunction != functionId)
    {
        context_.report(
            "E_TAC_FUNCTION_MAPPING_MISMATCH",
            "local declaration does not map to a local owned by this function",
            declaration.nameSpan);
        return fail();
    }

    if (isArrayType(symbol->type))
    {
        TacType elementType = TacType::INT;
        if (!toTacType(
                arrayElementType(symbol->type), elementType) ||
            arrayLength(symbol->type) < 1U ||
            arrayLength(symbol->type) > 65536U)
        {
            context_.report(
                "E_TAC_INVALID_SYMBOL_TYPE",
                "local array '" + symbol->name +
                    "' has invalid element type or length",
                declaration.nameSpan);
            return fail();
        }
        if (declaration.initializer)
        {
            context_.report(
                "E_TAC_INVALID_AST",
                "local array declaration must not carry an initializer",
                declaration.initializer->span);
            return fail();
        }
        return appendInstruction(
            ArrayZeroInstruction{symbol->id, declaration.span},
            declaration.span);
    }

    TacType type = TacType::INT;
    TacConstant zero;
    if (!toTacType(symbol->type, type) ||
        !isScalarType(type) ||
        !zeroConstant(type, zero))
    {
        context_.report(
            "E_TAC_INVALID_SYMBOL_TYPE",
            "local variable '" + symbol->name +
                "' has a non-scalar type",
            declaration.nameSpan);
        return fail();
    }

    if (!appendInstruction(
            AssignInstruction{
                TacTarget{type, SymbolRef{symbol->id}},
                TacOperand{type, zero},
                declaration.span},
            declaration.span))
        return false;

    if (!declaration.initializer)
        return true;

    ExpressionLowerer lowerer(
        context_, builder_, *currentBlock_);
    const LoweredExpression value =
        lowerer.lower(*declaration.initializer);
    currentBlock_ = lowerer.currentBlock();
    if (!value.succeeded)
        return fail();
    if (!value.value || value.value->type != type)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "local initializer type does not match the declared variable",
            declaration.initializer->span);
        return fail();
    }

    if (!appendInstruction(
            AssignInstruction{
                TacTarget{type, SymbolRef{symbol->id}},
                *value.value,
                declaration.initializer->span},
            declaration.initializer->span))
        return false;
    return true;
}

bool FunctionBodyLowerer::lowerExpressionForEffect(
    const Expression &expression)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;

    ExpressionLowerer lowerer(
        context_, builder_, *currentBlock_);
    const LoweredExpression lowered =
        lowerer.lower(expression);
    currentBlock_ = lowerer.currentBlock();
    return lowered.succeeded ? true : fail();
}

bool FunctionBodyLowerer::lowerExpressionStatement(
    const ExpressionStatement &statement)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;
    if (!statement.expression)
    {
        context_.report(
            "E_TAC_INVALID_AST",
            "expression statement has no expression",
            statement.span);
        return fail();
    }

    return lowerExpressionForEffect(*statement.expression);
}

bool FunctionBodyLowerer::lowerIf(const IfStatement &statement)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;
    if (!statement.condition)
    {
        context_.report(
            "E_TAC_INVALID_AST",
            "if statement has no condition",
            statement.span);
        return fail();
    }
    if (!statement.thenBranch)
    {
        context_.report(
            "E_TAC_INVALID_AST",
            "if statement has no then branch",
            statement.span);
        return fail();
    }

    ControlFlowInfo thenFlow;
    if (!readStatementFlow(*statement.thenBranch, thenFlow))
        return false;

    ControlFlowInfo elseFlow{true, false, false};
    if (statement.elseBranch &&
        !readStatementFlow(*statement.elseBranch, elseFlow))
        return false;

    ExpressionLowerer conditionLowerer(
        context_, builder_, *currentBlock_);
    const LoweredExpression condition =
        conditionLowerer.lower(*statement.condition);
    currentBlock_ = conditionLowerer.currentBlock();
    if (!condition.succeeded)
        return fail();
    if (!condition.value ||
        !isScalarType(condition.value->type))
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "if condition did not produce a scalar value",
            statement.condition->span);
        return fail();
    }

    const BlockId preheaderBlock = *currentBlock_;
    BlockId thenBlock = 0;
    if (!createBlock(thenBlock, statement.thenBranch->span))
        return false;

    BlockId elseBlock = 0;
    if (statement.elseBranch &&
        !createBlock(elseBlock, statement.elseBranch->span))
        return false;

    const bool needsJoin = thenFlow.fallsThrough ||
                           elseFlow.fallsThrough;
    BlockId joinBlock = 0;
    if (needsJoin &&
        !createBlock(joinBlock, statement.span))
        return false;

    const BlockId falseTarget =
        statement.elseBranch ? elseBlock : joinBlock;
    if (!terminateBlock(
            preheaderBlock,
            BranchInstruction{
                *condition.value, thenBlock, falseTarget,
                statement.span},
            statement.span))
        return false;

    currentBlock_ = thenBlock;
    if (!lowerStatement(*statement.thenBranch))
        return false;
    const bool thenOpen = currentBlock_.has_value();
    if (thenOpen != thenFlow.fallsThrough)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "generated then-branch flow does not match SemanticModel",
            statement.thenBranch->span);
        return fail();
    }
    if (thenOpen &&
        !terminateBlock(
            *currentBlock_,
            JumpInstruction{joinBlock, statement.thenBranch->span},
            statement.thenBranch->span))
        return false;

    if (statement.elseBranch)
    {
        currentBlock_ = elseBlock;
        if (!lowerStatement(*statement.elseBranch))
            return false;
        const bool elseOpen = currentBlock_.has_value();
        if (elseOpen != elseFlow.fallsThrough)
        {
            context_.report(
                "E_TAC_CONTROL_FLOW_MISMATCH",
                "generated else-branch flow does not match SemanticModel",
                statement.elseBranch->span);
            return fail();
        }
        if (elseOpen &&
            !terminateBlock(
                *currentBlock_,
                JumpInstruction{joinBlock, statement.elseBranch->span},
                statement.elseBranch->span))
            return false;
    }

    if (needsJoin)
        currentBlock_ = joinBlock;
    else
        currentBlock_.reset();
    return true;
}

bool FunctionBodyLowerer::lowerLoopCondition(
    const Expression &condition, BlockId trueBlock,
    BlockId falseBlock)
{
    if (failed_)
        return false;
    if (!currentBlock_)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "loop condition has no open basic block",
            condition.span);
        return fail();
    }

    ExpressionLowerer lowerer(
        context_, builder_, *currentBlock_);
    const LoweredExpression lowered =
        lowerer.lower(condition);
    currentBlock_ = lowerer.currentBlock();
    if (!lowered.succeeded)
        return fail();
    if (!lowered.value || !isScalarType(lowered.value->type))
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "loop condition did not produce a scalar value",
            condition.span);
        return fail();
    }

    return terminateBlock(
        *currentBlock_,
        BranchInstruction{
            *lowered.value, trueBlock, falseBlock, condition.span},
        condition.span);
}

bool FunctionBodyLowerer::lowerWhile(
    const WhileStatement &statement)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;
    if (!statement.condition || !statement.body)
    {
        context_.report(
            "E_TAC_INVALID_AST",
            "while statement has a missing condition or body",
            statement.span);
        return fail();
    }

    ControlFlowInfo bodyFlow;
    ControlFlowInfo loopFlow;
    if (!readStatementFlow(*statement.body, bodyFlow) ||
        !readStatementFlow(statement, loopFlow))
        return false;
    if (!loopFlow.fallsThrough ||
        loopFlow.canBreak || loopFlow.canContinue)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "while control-flow metadata is inconsistent",
            statement.span);
        return fail();
    }

    const BlockId preheader = *currentBlock_;
    BlockId conditionBlock = 0;
    BlockId bodyBlock = 0;
    BlockId endBlock = 0;
    if (!createBlock(conditionBlock, statement.condition->span) ||
        !createBlock(bodyBlock, statement.body->span) ||
        !createBlock(endBlock, statement.span))
        return false;
    if (!terminateBlock(
            preheader,
            JumpInstruction{conditionBlock, statement.span},
            statement.span))
        return false;

    currentBlock_ = conditionBlock;
    if (!lowerLoopCondition(
            *statement.condition, bodyBlock, endBlock))
        return false;

    loopStack_.push_back(
        LoopLoweringContext{endBlock, conditionBlock});
    StackPopGuard<LoopLoweringContext> stackGuard(loopStack_);

    currentBlock_ = bodyBlock;
    if (!lowerStatement(*statement.body))
        return false;
    const bool bodyOpen = currentBlock_.has_value();
    if (bodyOpen != bodyFlow.fallsThrough)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "generated while body flow does not match SemanticModel",
            statement.body->span);
        return fail();
    }
    if (bodyOpen &&
        !terminateBlock(
            *currentBlock_,
            JumpInstruction{conditionBlock, statement.body->span},
            statement.body->span))
        return false;

    currentBlock_ = endBlock;
    return true;
}

bool FunctionBodyLowerer::lowerDoWhile(
    const DoWhileStatement &statement)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;
    if (!statement.body || !statement.condition)
    {
        context_.report(
            "E_TAC_INVALID_AST",
            "do-while statement has a missing body or condition",
            statement.span);
        return fail();
    }

    ControlFlowInfo bodyFlow;
    ControlFlowInfo loopFlow;
    if (!readStatementFlow(*statement.body, bodyFlow) ||
        !readStatementFlow(statement, loopFlow))
        return false;

    const bool canReachCondition =
        bodyFlow.fallsThrough || bodyFlow.canContinue;
    const bool generatedLoopFallsThrough =
        canReachCondition || bodyFlow.canBreak;
    if (loopFlow.fallsThrough != generatedLoopFallsThrough ||
        loopFlow.canBreak || loopFlow.canContinue)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "do-while control-flow metadata is inconsistent",
            statement.span);
        return fail();
    }

    const BlockId preheader = *currentBlock_;
    BlockId bodyBlock = 0;
    if (!createBlock(bodyBlock, statement.body->span))
        return false;

    BlockId conditionBlock = 0;
    if (canReachCondition &&
        !createBlock(conditionBlock, statement.condition->span))
        return false;

    BlockId endBlock = 0;
    if (generatedLoopFallsThrough &&
        !createBlock(endBlock, statement.span))
        return false;
    if (!terminateBlock(
            preheader,
            JumpInstruction{bodyBlock, statement.span},
            statement.span))
        return false;

    loopStack_.push_back(LoopLoweringContext{
        generatedLoopFallsThrough
            ? std::optional<BlockId>{endBlock}
            : std::nullopt,
        canReachCondition
            ? std::optional<BlockId>{conditionBlock}
            : std::nullopt});
    StackPopGuard<LoopLoweringContext> stackGuard(loopStack_);

    currentBlock_ = bodyBlock;
    if (!lowerStatement(*statement.body))
        return false;
    const bool bodyOpen = currentBlock_.has_value();
    if (bodyOpen != bodyFlow.fallsThrough)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "generated do-while body flow does not match SemanticModel",
            statement.body->span);
        return fail();
    }
    if (bodyOpen &&
        !terminateBlock(
            *currentBlock_,
            JumpInstruction{conditionBlock, statement.body->span},
            statement.body->span))
        return false;

    if (canReachCondition)
    {
        currentBlock_ = conditionBlock;
        if (!lowerLoopCondition(
                *statement.condition, bodyBlock, endBlock))
            return false;
    }

    if (generatedLoopFallsThrough)
        currentBlock_ = endBlock;
    else
        currentBlock_.reset();
    return true;
}

bool FunctionBodyLowerer::lowerForInitializer(
    const ForInitializer &initializer)
{
    switch (initializer.kind)
    {
    case ForInitializer::Kind::NONE:
        if (initializer.expression || initializer.declaration)
        {
            context_.report(
                "E_TAC_INVALID_AST",
                "NONE for initializer carries a child",
                initializer.span);
            return fail();
        }
        return true;
    case ForInitializer::Kind::EXPRESSION:
        if (!initializer.expression || initializer.declaration)
        {
            context_.report(
                "E_TAC_INVALID_AST",
                "invalid expression for initializer",
                initializer.span);
            return fail();
        }
        return lowerExpressionForEffect(*initializer.expression);
    case ForInitializer::Kind::DECLARATION:
        if (!initializer.declaration || initializer.expression)
        {
            context_.report(
                "E_TAC_INVALID_AST",
                "invalid declaration for initializer",
                initializer.span);
            return fail();
        }
        return lowerLocalDeclaration(*initializer.declaration);
    }

    context_.report(
        "E_TAC_INVALID_AST",
        "for initializer has an unknown kind",
        initializer.span);
    return fail();
}

bool FunctionBodyLowerer::lowerFor(
    const ForStatement &statement)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;
    if (!statement.body)
    {
        context_.report(
            "E_TAC_INVALID_AST",
            "for statement has no body",
            statement.span);
        return fail();
    }

    ControlFlowInfo bodyFlow;
    ControlFlowInfo loopFlow;
    if (!readStatementFlow(*statement.body, bodyFlow) ||
        !readStatementFlow(statement, loopFlow))
        return false;
    if (!loopFlow.fallsThrough ||
        loopFlow.canBreak || loopFlow.canContinue)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "for control-flow metadata is inconsistent",
            statement.span);
        return fail();
    }

    if (!lowerForInitializer(statement.initializer))
        return false;
    if (!currentBlock_)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "for initializer closed its basic block",
            statement.span);
        return fail();
    }
    const BlockId preheader = *currentBlock_;

    BlockId conditionBlock = 0;
    BlockId bodyBlock = 0;
    BlockId endBlock = 0;
    if (!createBlock(conditionBlock, statement.span) ||
        !createBlock(bodyBlock, statement.body->span) ||
        !createBlock(endBlock, statement.span))
        return false;

    const bool needsUpdate =
        statement.iteration &&
        (bodyFlow.fallsThrough || bodyFlow.canContinue);
    BlockId updateBlock = 0;
    if (needsUpdate &&
        !createBlock(updateBlock, statement.iteration->span))
        return false;

    if (!terminateBlock(
            preheader,
            JumpInstruction{conditionBlock, statement.span},
            statement.span))
        return false;

    currentBlock_ = conditionBlock;
    if (statement.condition)
    {
        if (!lowerLoopCondition(
                *statement.condition, bodyBlock, endBlock))
            return false;
    }
    else if (!terminateBlock(
                 conditionBlock,
                 BranchInstruction{
                     TacOperand{
                         TacType::INT,
                         TacConstant{IntConstant{1}}},
                     bodyBlock, endBlock, statement.span},
                 statement.span))
    {
        return false;
    }

    const BlockId continueTarget =
        needsUpdate ? updateBlock : conditionBlock;
    loopStack_.push_back(
        LoopLoweringContext{endBlock, continueTarget});
    StackPopGuard<LoopLoweringContext> stackGuard(loopStack_);

    currentBlock_ = bodyBlock;
    if (!lowerStatement(*statement.body))
        return false;
    const bool bodyOpen = currentBlock_.has_value();
    if (bodyOpen != bodyFlow.fallsThrough)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "generated for body flow does not match SemanticModel",
            statement.body->span);
        return fail();
    }
    if (bodyOpen &&
        !terminateBlock(
            *currentBlock_,
            JumpInstruction{continueTarget, statement.body->span},
            statement.body->span))
        return false;

    if (needsUpdate)
    {
        currentBlock_ = updateBlock;
        if (!lowerExpressionForEffect(*statement.iteration))
            return false;
        if (!currentBlock_)
        {
            context_.report(
                "E_TAC_CONTROL_FLOW_MISMATCH",
                "for update closed its basic block",
                statement.iteration->span);
            return fail();
        }
        if (!terminateBlock(
                *currentBlock_,
                JumpInstruction{conditionBlock, statement.iteration->span},
                statement.iteration->span))
            return false;
    }

    currentBlock_ = endBlock;
    return true;
}

bool FunctionBodyLowerer::lowerBreak(
    const BreakStatement &statement)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;

    ControlFlowInfo flow;
    if (!readStatementFlow(statement, flow))
        return false;
    if (flow.fallsThrough || !flow.canBreak || flow.canContinue)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "break statement control-flow metadata is inconsistent",
            statement.span);
        return fail();
    }
    if (loopStack_.empty() ||
        !loopStack_.back().breakTarget)
    {
        context_.report(
            "E_TAC_INVALID_LOOP_CONTROL",
            "break statement has no enclosing loop break target",
            statement.span);
        return fail();
    }

    if (!terminateBlock(
            *currentBlock_,
            JumpInstruction{
                *loopStack_.back().breakTarget, statement.span},
            statement.span))
        return false;
    currentBlock_.reset();
    return true;
}

bool FunctionBodyLowerer::lowerContinue(
    const ContinueStatement &statement)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;

    ControlFlowInfo flow;
    if (!readStatementFlow(statement, flow))
        return false;
    if (flow.fallsThrough || flow.canBreak || !flow.canContinue)
    {
        context_.report(
            "E_TAC_CONTROL_FLOW_MISMATCH",
            "continue statement control-flow metadata is inconsistent",
            statement.span);
        return fail();
    }
    if (loopStack_.empty() ||
        !loopStack_.back().continueTarget)
    {
        context_.report(
            "E_TAC_INVALID_LOOP_CONTROL",
            "continue statement has no enclosing loop continue target",
            statement.span);
        return fail();
    }

    if (!terminateBlock(
            *currentBlock_,
            JumpInstruction{
                *loopStack_.back().continueTarget, statement.span},
            statement.span))
        return false;
    currentBlock_.reset();
    return true;
}

bool FunctionBodyLowerer::lowerReturn(const ReturnStatement &statement)
{
    if (failed_)
        return false;
    if (!currentBlock_)
        return true;

    if (!statement.value)
    {
        if (returnType_ != TacType::VOID)
        {
            context_.report(
                "E_TAC_RETURN_TYPE_MISMATCH",
                "non-void return statement has no value",
                statement.span);
            return fail();
        }
        if (!terminateBlock(
                *currentBlock_,
                ReturnInstruction{std::nullopt, statement.span},
                statement.span))
            return false;
        currentBlock_.reset();
        return true;
    }

    if (returnType_ == TacType::VOID)
    {
        context_.report(
            "E_TAC_RETURN_TYPE_MISMATCH",
            "void return statement must not carry a value",
            statement.value->span);
        return fail();
    }

    ExpressionLowerer lowerer(
        context_, builder_, *currentBlock_);
    const LoweredExpression value = lowerer.lower(*statement.value);
    currentBlock_ = lowerer.currentBlock();
    if (!value.succeeded)
        return fail();
    if (!value.value || value.value->type != returnType_)
    {
        context_.report(
            "E_TAC_RETURN_TYPE_MISMATCH",
            "return value type does not match the function return type",
            statement.value->span);
        return fail();
    }

    if (!terminateBlock(
            *currentBlock_,
            ReturnInstruction{*value.value, statement.span},
            statement.span))
        return false;
    currentBlock_.reset();
    return true;
}

} // namespace cfront::detail
