#include "tac_generator_internal.hpp"

#include "cfront/ast.hpp"

#include <cstdint>
#include <limits>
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

bool toFunctionTacType(SemanticType source, TacType &target) noexcept
{
    if (source.kind == SemanticTypeKind::VOID)
    {
        target = TacType::VOID;
        return true;
    }
    return toTacType(source, target);
}

bool scalarTacType(TacType type) noexcept
{
    return type == TacType::INT ||
           type == TacType::FLOAT ||
           type == TacType::CHAR;
}

TacOperand tempOperand(TempId id, TacType type)
{
    return TacOperand{type, TempRef{id}};
}

bool implicitCastKind(
    ImplicitConversionKind conversion, CastKind &kind) noexcept
{
    switch (conversion)
    {
    case ImplicitConversionKind::CHAR_TO_INT:
        kind = CastKind::CHAR_TO_INT;
        return true;
    case ImplicitConversionKind::CHAR_TO_FLOAT:
        kind = CastKind::CHAR_TO_FLOAT;
        return true;
    case ImplicitConversionKind::INT_TO_FLOAT:
        kind = CastKind::INT_TO_FLOAT;
        return true;
    case ImplicitConversionKind::NONE:
        return false;
    }
    return false;
}

bool explicitCastKind(
    SemanticType source, SemanticType target, CastKind &kind) noexcept
{
    if (source.kind == SemanticTypeKind::CHAR &&
        target.kind == SemanticTypeKind::INT)
    {
        kind = CastKind::CHAR_TO_INT;
        return true;
    }
    if (source.kind == SemanticTypeKind::CHAR &&
        target.kind == SemanticTypeKind::FLOAT)
    {
        kind = CastKind::CHAR_TO_FLOAT;
        return true;
    }
    if (source.kind == SemanticTypeKind::INT &&
        target.kind == SemanticTypeKind::FLOAT)
    {
        kind = CastKind::INT_TO_FLOAT;
        return true;
    }
    if (source.kind == SemanticTypeKind::INT &&
        target.kind == SemanticTypeKind::CHAR)
    {
        kind = CastKind::INT_TO_CHAR;
        return true;
    }
    if (source.kind == SemanticTypeKind::FLOAT &&
        target.kind == SemanticTypeKind::INT)
    {
        kind = CastKind::FLOAT_TO_INT;
        return true;
    }
    if (source.kind == SemanticTypeKind::FLOAT &&
        target.kind == SemanticTypeKind::CHAR)
    {
        kind = CastKind::FLOAT_TO_CHAR;
        return true;
    }
    return false;
}

bool binaryKind(BinaryOperator op, BinaryOp &kind) noexcept
{
    switch (op)
    {
    case BinaryOperator::ADD: kind = BinaryOp::ADD; return true;
    case BinaryOperator::SUBTRACT:
        kind = BinaryOp::SUBTRACT;
        return true;
    case BinaryOperator::MULTIPLY:
        kind = BinaryOp::MULTIPLY;
        return true;
    case BinaryOperator::DIVIDE:
        kind = BinaryOp::DIVIDE;
        return true;
    case BinaryOperator::MODULO:
        kind = BinaryOp::MODULO;
        return true;
    default:
        return false;
    }
}

bool compareKind(BinaryOperator op, CompareOp &kind) noexcept
{
    switch (op)
    {
    case BinaryOperator::LESS: kind = CompareOp::LESS; return true;
    case BinaryOperator::LESS_EQUAL:
        kind = CompareOp::LESS_EQUAL;
        return true;
    case BinaryOperator::GREATER:
        kind = CompareOp::GREATER;
        return true;
    case BinaryOperator::GREATER_EQUAL:
        kind = CompareOp::GREATER_EQUAL;
        return true;
    case BinaryOperator::EQUAL:
        kind = CompareOp::EQUAL;
        return true;
    case BinaryOperator::NOT_EQUAL:
        kind = CompareOp::NOT_EQUAL;
        return true;
    default:
        return false;
    }
}

}

ExpressionLowerer::ExpressionLowerer(
    GenerationContext &context, FunctionBuilder &builder,
    BlockId currentBlock) noexcept
    : context_(context), builder_(builder), currentBlock_(currentBlock)
{
}

BlockId ExpressionLowerer::currentBlock() const noexcept
{
    return currentBlock_;
}

bool ExpressionLowerer::failed() const noexcept
{
    return failed_;
}

LoweredExpression ExpressionLowerer::fail() noexcept
{
    failed_ = true;
    return LoweredExpression{};
}

bool ExpressionLowerer::appendInstruction(
    TacInstruction instruction, const SourceSpan &span)
{
    return appendInstructionTo(
        currentBlock_, std::move(instruction), span);
}

bool ExpressionLowerer::appendInstructionTo(
    BlockId block, TacInstruction instruction, const SourceSpan &span)
{
    const FunctionBuildStatus status =
        builder_.appendInstruction(block, std::move(instruction));
    if (status == FunctionBuildStatus::OK)
        return true;

    const std::optional<Diagnostic> diagnostic =
        functionBuildDiagnostic(status, span);
    if (diagnostic)
        context_.diagnostics_.push_back(*diagnostic);
    return false;
}

bool ExpressionLowerer::terminateBlock(
    BlockId block, TacInstruction terminator, const SourceSpan &span)
{
    const FunctionBuildStatus status =
        builder_.terminateBlock(block, std::move(terminator));
    if (status == FunctionBuildStatus::OK)
        return true;

    const std::optional<Diagnostic> diagnostic =
        functionBuildDiagnostic(status, span);
    if (diagnostic)
        context_.diagnostics_.push_back(*diagnostic);
    return false;
}

bool ExpressionLowerer::createBlock(
    BlockId &block, const SourceSpan &span)
{
    const FunctionBuildStatus status = builder_.createBlock(block);
    if (status == FunctionBuildStatus::OK)
        return true;

    const std::optional<Diagnostic> diagnostic =
        functionBuildDiagnostic(status, span);
    if (diagnostic)
        context_.diagnostics_.push_back(*diagnostic);
    return false;
}

bool ExpressionLowerer::allocateTemp(
    TempId &id, const SourceSpan &span)
{
    const FunctionBuildStatus status = builder_.allocateTemp(id);
    if (status == FunctionBuildStatus::OK)
        return true;

    const std::optional<Diagnostic> diagnostic =
        functionBuildDiagnostic(status, span);
    if (diagnostic)
        context_.diagnostics_.push_back(*diagnostic);
    return false;
}

bool ExpressionLowerer::snapshotSymbol(
    const TacOperand &operand, const SourceSpan &span,
    TacOperand &snapshot)
{
    TempId id = 0;
    if (!allocateTemp(id, span))
        return false;

    TacOperand result = tempOperand(id, operand.type);
    if (!appendInstruction(
            AssignInstruction{
                TacTarget{operand.type, TempRef{id}},
                operand, span},
            span))
        return false;

    snapshot = result;
    return true;
}

bool ExpressionLowerer::applyImplicitConversion(
    const Expression &expression, const ExpressionInfo &info,
    const TacOperand &operand, TacOperand &converted)
{
    TacType sourceType = TacType::INT;
    if (!toTacType(info.type, sourceType) ||
        operand.type != sourceType ||
        !scalarTacType(operand.type))
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "expression operand type does not match SemanticModel",
            expression.span);
        return false;
    }

    if (info.implicitConversion == ImplicitConversionKind::NONE)
    {
        if (info.convertedType != info.type)
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "NONE conversion has a different convertedType",
                expression.span);
            return false;
        }
        converted = operand;
        return true;
    }

    CastKind kind = CastKind::CHAR_TO_INT;
    TacType targetType = TacType::INT;
    if (!implicitCastKind(info.implicitConversion, kind) ||
        !toTacType(info.convertedType, targetType) ||
        castSourceType(kind) != operand.type ||
        castTargetType(kind) != targetType)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "invalid implicit conversion metadata",
            expression.span);
        return false;
    }

    TempId id = 0;
    if (!allocateTemp(id, expression.span))
        return false;
    if (!appendInstruction(
            CastInstruction{
                id, targetType, kind, operand, expression.span},
            expression.span))
        return false;

    converted = tempOperand(id, targetType);
    return true;
}

LoweredExpression ExpressionLowerer::lower(const Expression &expression)
{
    if (failed_)
        return LoweredExpression{};

    if (!context_.model_.hasExpressionInfo(expression))
    {
        context_.report(
            "E_TAC_MISSING_EXPRESSION_INFO",
            "expression has no SemanticModel information",
            expression.span);
        return fail();
    }

    const ExpressionInfo &info =
        context_.model_.expressionInfo(expression);
    if (info.type.kind == SemanticTypeKind::ERROR ||
        info.convertedType.kind == SemanticTypeKind::ERROR)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "expression carries an error SemanticType",
            expression.span);
        return fail();
    }

    LoweredExpression raw = lowerRaw(expression, info);
    if (!raw.succeeded)
        return raw;

    if (!raw.value)
    {
        if (info.type.kind != SemanticTypeKind::VOID ||
            info.convertedType != info.type ||
            info.implicitConversion != ImplicitConversionKind::NONE)
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "value-less expression has a non-void type or conversion",
                expression.span);
            return fail();
        }
        return raw;
    }

    TacOperand converted;
    if (!applyImplicitConversion(
            expression, info, *raw.value, converted))
        return fail();
    raw.value = converted;
    return raw;
}

LoweredExpression ExpressionLowerer::lowerRaw(
    const Expression &expression, const ExpressionInfo &info)
{
    if (dynamic_cast<const IntegerLiteralExpression *>(&expression) != nullptr ||
        dynamic_cast<const FloatLiteralExpression *>(&expression) != nullptr ||
        dynamic_cast<const CharacterLiteralExpression *>(&expression) != nullptr)
        return lowerLiteral(expression, info);

    if (const auto *identifier =
            dynamic_cast<const IdentifierExpression *>(&expression))
        return lowerIdentifier(*identifier, info);
    if (const auto *unary =
            dynamic_cast<const UnaryExpression *>(&expression))
        return lowerUnary(*unary, info);
    if (const auto *binary =
            dynamic_cast<const BinaryExpression *>(&expression))
        return lowerBinary(*binary, info);
    if (const auto *assignment =
            dynamic_cast<const AssignmentExpression *>(&expression))
        return lowerAssignment(*assignment, info);
    if (const auto *cast =
            dynamic_cast<const CastExpression *>(&expression))
        return lowerCast(*cast, info);
    if (const auto *call =
            dynamic_cast<const CallExpression *>(&expression))
        return lowerCall(*call, info);
    if (const auto *subscript =
            dynamic_cast<const SubscriptExpression *>(&expression))
        return lowerSubscript(*subscript, info);

    context_.report(
        "E_TAC_INVALID_AST",
        "unsupported expression node",
        expression.span);
    return fail();
}

LoweredExpression ExpressionLowerer::lowerLiteral(
    const Expression &expression, const ExpressionInfo &info)
{
    if (dynamic_cast<const IntegerLiteralExpression *>(&expression) != nullptr)
    {
        const auto *value =
            std::get_if<std::int64_t>(&info.constantValue);
        if (info.type != SemanticType::intType() || value == nullptr)
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "integer literal metadata is invalid",
                expression.span);
            return fail();
        }
        return LoweredExpression{
            true, TacOperand{
                      TacType::INT, TacConstant{IntConstant{*value}}}};
    }

    if (dynamic_cast<const FloatLiteralExpression *>(&expression) != nullptr)
    {
        const auto *value = std::get_if<double>(&info.constantValue);
        if (info.type != SemanticType::floatType() || value == nullptr)
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "floating literal metadata is invalid",
                expression.span);
            return fail();
        }
        return LoweredExpression{
            true, TacOperand{
                      TacType::FLOAT,
                      TacConstant{FloatConstant{
                          floatConstantFromDouble(*value).binary64Bits}}}};
    }

    const auto *character =
        dynamic_cast<const CharacterLiteralExpression *>(&expression);
    const auto *value = std::get_if<std::uint8_t>(&info.constantValue);
    if (character == nullptr ||
        info.type != SemanticType::charType() || value == nullptr)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "character literal metadata is invalid",
            expression.span);
        return fail();
    }
    return LoweredExpression{
        true, TacOperand{
                  TacType::CHAR, TacConstant{CharConstant{*value}}}};
}

LoweredExpression ExpressionLowerer::lowerIdentifier(
    const IdentifierExpression &identifier, const ExpressionInfo &info)
{
    if (!info.isLValue || !info.referencedSymbol)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "identifier is missing lvalue or referenced symbol metadata",
            identifier.span);
        return fail();
    }

    const Symbol *symbol = nullptr;
    if (!context_.findSymbol(
            *info.referencedSymbol, symbol, identifier.span))
        return fail();
    if (symbol->kind != SymbolKind::GLOBAL_VARIABLE &&
        symbol->kind != SymbolKind::LOCAL_VARIABLE &&
        symbol->kind != SymbolKind::PARAMETER)
    {
        context_.report(
            "E_TAC_SYMBOL_KIND_MISMATCH",
            "identifier does not reference a variable symbol",
            identifier.span);
        return fail();
    }
    if (symbol->type != info.type)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "identifier type does not match its symbol type",
            identifier.span);
        return fail();
    }
    if (isArrayType(symbol->type))
    {
        context_.report(
            "E_TAC_SYMBOL_TYPE_MISMATCH",
            "array symbol cannot be lowered as a scalar identifier",
            identifier.span);
        return fail();
    }

    TacType type = TacType::INT;
    if (!toTacType(symbol->type, type))
    {
        context_.report(
            "E_TAC_INVALID_SYMBOL_TYPE",
            "identifier symbol has a non-scalar type",
            identifier.span);
        return fail();
    }
    return LoweredExpression{
        true, TacOperand{type, SymbolRef{symbol->id}}};
}

LoweredExpression ExpressionLowerer::lowerSubscript(
    const SubscriptExpression &subscript,
    const ExpressionInfo &info)
{
    if (!info.isLValue || !info.arrayAccess ||
        !subscript.index)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "subscript expression is missing array access metadata",
            subscript.span);
        return fail();
    }

    const Symbol *arraySymbol = nullptr;
    if (!context_.findSymbol(
            info.arrayAccess->arraySymbol, arraySymbol, subscript.span))
        return fail();
    if ((arraySymbol->kind != SymbolKind::GLOBAL_VARIABLE &&
         arraySymbol->kind != SymbolKind::LOCAL_VARIABLE) ||
        !isArrayType(arraySymbol->type) ||
        arrayLength(arraySymbol->type) < 1U ||
        arrayLength(arraySymbol->type) > 65536U)
    {
        context_.report(
            "E_TAC_SYMBOL_KIND_MISMATCH",
            "subscript does not reference a valid array symbol",
            subscript.span);
        return fail();
    }

    TacType elementType = TacType::INT;
    if (!toTacType(arrayElementType(arraySymbol->type), elementType) ||
        info.type != arrayElementType(arraySymbol->type))
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "subscript element type metadata is inconsistent",
            subscript.span);
        return fail();
    }

    LoweredExpression index = lower(*subscript.index);
    if (!index.succeeded)
        return index;
    if (!index.value || index.value->type != TacType::INT)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "array subscript is not a converted int operand",
            subscript.index->span);
        return fail();
    }

    TempId resultId = 0;
    if (!allocateTemp(resultId, subscript.span))
        return fail();
    if (!appendInstruction(
            ArrayLoadInstruction{
                resultId, elementType, arraySymbol->id,
                *index.value, subscript.span},
            subscript.span))
        return fail();

    return LoweredExpression{
        true, tempOperand(resultId, elementType)};
}

LoweredExpression ExpressionLowerer::lowerUnary(
    const UnaryExpression &unary, const ExpressionInfo &info)
{
    if (!unary.operand)
    {
        context_.report(
            "E_TAC_INVALID_AST", "unary expression has no operand",
            unary.span);
        return fail();
    }

    const auto *literal =
        dynamic_cast<const IntegerLiteralExpression *>(unary.operand.get());
    constexpr std::uint64_t minMagnitude = std::uint64_t{1} << 63;
    if (unary.op == UnaryOperator::NEGATE && literal != nullptr &&
        literal->value.magnitude == minMagnitude)
    {
        if (!context_.model_.hasExpressionInfo(*unary.operand))
        {
            context_.report(
                "E_TAC_MISSING_EXPRESSION_INFO",
                "INT64_MIN operand has no SemanticModel information",
                unary.operand->span);
            return fail();
        }
        const ExpressionInfo &operandInfo =
            context_.model_.expressionInfo(*unary.operand);
        const auto *constant =
            std::get_if<std::int64_t>(&info.constantValue);
        if (info.type != SemanticType::intType() ||
            operandInfo.type != SemanticType::intType() ||
            constant == nullptr ||
            *constant != std::numeric_limits<std::int64_t>::min())
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "invalid INT64_MIN unary metadata",
                unary.span);
            return fail();
        }
        return LoweredExpression{
            true, TacOperand{
                      TacType::INT,
                      TacConstant{IntConstant{
                          std::numeric_limits<std::int64_t>::min()}}}};
    }

    LoweredExpression operand = lower(*unary.operand);
    if (!operand.succeeded)
        return operand;
    if (!operand.value)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "unary operator applied to a void expression",
            unary.span);
        return fail();
    }

    const TacOperand &value = *operand.value;
    if (unary.op == UnaryOperator::LOGICAL_NOT)
    {
        if (info.type != SemanticType::intType() ||
            !scalarTacType(value.type))
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "logical-not metadata or operand type is invalid",
                unary.span);
            return fail();
        }
        TempId id = 0;
        if (!allocateTemp(id, unary.span))
            return fail();
        if (!appendInstruction(
                UnaryInstruction{
                    id, TacType::INT, UnaryOp::LOGICAL_NOT,
                    value, unary.span},
                unary.span))
            return fail();
        return LoweredExpression{
            true, tempOperand(id, TacType::INT)};
    }

    TacType resultType = TacType::INT;
    if (!toTacType(info.type, resultType) ||
        value.type != resultType ||
        (resultType != TacType::INT &&
         resultType != TacType::FLOAT))
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "unary sign metadata or operand type is invalid",
            unary.span);
        return fail();
    }
    if (unary.op == UnaryOperator::PLUS)
        return operand;

    TempId id = 0;
    if (!allocateTemp(id, unary.span))
        return fail();
    if (!appendInstruction(
            UnaryInstruction{
                id, resultType, UnaryOp::NEGATE,
                value, unary.span},
            unary.span))
        return fail();
    return LoweredExpression{
        true, tempOperand(id, resultType)};
}

LoweredExpression ExpressionLowerer::lowerBinary(
    const BinaryExpression &binary, const ExpressionInfo &info)
{
    const bool logical =
        binary.op == BinaryOperator::LOGICAL_AND ||
        binary.op == BinaryOperator::LOGICAL_OR;
    if (logical)
        return lowerLogical(binary, info);
    if (info.shortCircuit)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "non-logical expression carries shortCircuit metadata",
            binary.span);
        return fail();
    }
    if (!binary.left || !binary.right)
    {
        context_.report(
            "E_TAC_INVALID_AST",
            "binary expression has a null operand",
            binary.span);
        return fail();
    }

    LoweredExpression left = lower(*binary.left);
    if (!left.succeeded)
        return left;
    if (!left.value)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "binary operator applied to a void left operand",
            binary.left->span);
        return fail();
    }

    TacOperand stableLeft = *left.value;
    if (std::holds_alternative<SymbolRef>(stableLeft.storage))
    {
        TacOperand snapshot;
        if (!snapshotSymbol(stableLeft, binary.left->span, snapshot))
            return fail();
        stableLeft = snapshot;
    }

    LoweredExpression right = lower(*binary.right);
    if (!right.succeeded)
        return right;
    if (!right.value)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "binary operator applied to a void right operand",
            binary.right->span);
        return fail();
    }

    const TacOperand &rightValue = *right.value;
    if (stableLeft.type != rightValue.type)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "binary operand types do not match after recorded conversions",
            binary.span);
        return fail();
    }

    CompareOp compareOp = CompareOp::EQUAL;
    if (compareKind(binary.op, compareOp))
    {
        if (info.type != SemanticType::intType() ||
            (stableLeft.type != TacType::INT &&
             stableLeft.type != TacType::FLOAT))
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "comparison metadata or operand type is invalid",
                binary.span);
            return fail();
        }
        TempId id = 0;
        if (!allocateTemp(id, binary.span))
            return fail();
        if (!appendInstruction(
                CompareInstruction{
                    id, compareOp, stableLeft.type,
                    stableLeft, rightValue, binary.span},
                binary.span))
            return fail();
        return LoweredExpression{
            true, tempOperand(id, TacType::INT)};
    }

    BinaryOp binaryOp = BinaryOp::ADD;
    TacType resultType = TacType::INT;
    if (!binaryKind(binary.op, binaryOp) ||
        !toTacType(info.type, resultType) ||
        resultType != stableLeft.type ||
        (resultType != TacType::INT &&
         resultType != TacType::FLOAT) ||
        (binaryOp == BinaryOp::MODULO &&
         resultType != TacType::INT))
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "arithmetic metadata or operand type is invalid",
            binary.span);
        return fail();
    }

    TempId id = 0;
    if (!allocateTemp(id, binary.span))
        return fail();
    if (!appendInstruction(
            BinaryInstruction{
                id, resultType, binaryOp,
                stableLeft, rightValue, binary.span},
            binary.span))
        return fail();
    return LoweredExpression{
        true, tempOperand(id, resultType)};
}

LoweredExpression ExpressionLowerer::lowerAssignment(
    const AssignmentExpression &assignment,
    const ExpressionInfo &info)
{
    if (!assignment.target || !assignment.value)
    {
        context_.report(
            "E_TAC_INVALID_AST",
            "assignment expression has a null child",
            assignment.span);
        return fail();
    }
    if (!context_.model_.hasExpressionInfo(*assignment.target))
    {
        context_.report(
            "E_TAC_MISSING_EXPRESSION_INFO",
            "assignment target has no SemanticModel information",
            assignment.target->span);
        return fail();
    }

    const ExpressionInfo &targetInfo =
        context_.model_.expressionInfo(*assignment.target);
    if (!targetInfo.isLValue)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "assignment target is not a modifiable lvalue",
            assignment.target->span);
        return fail();
    }

    if (targetInfo.arrayAccess)
    {
        const auto *subscript =
            dynamic_cast<const SubscriptExpression *>(assignment.target.get());
        if (subscript == nullptr || !subscript->index)
        {
            context_.report(
                "E_TAC_INVALID_AST",
                "array assignment target is not a subscript expression",
                assignment.target->span);
            return fail();
        }

        const Symbol *arraySymbol = nullptr;
        if (!context_.findSymbol(
                targetInfo.arrayAccess->arraySymbol,
                arraySymbol, assignment.target->span))
            return fail();
        if ((arraySymbol->kind != SymbolKind::GLOBAL_VARIABLE &&
             arraySymbol->kind != SymbolKind::LOCAL_VARIABLE) ||
            !isArrayType(arraySymbol->type) ||
            arrayLength(arraySymbol->type) < 1U ||
            arrayLength(arraySymbol->type) > 65536U)
        {
            context_.report(
                "E_TAC_SYMBOL_KIND_MISMATCH",
                "array assignment target does not reference a valid array",
                assignment.target->span);
            return fail();
        }

        TacType elementType = TacType::INT;
        if (!toTacType(
                arrayElementType(arraySymbol->type), elementType) ||
            targetInfo.type != arrayElementType(arraySymbol->type) ||
            info.type != arrayElementType(arraySymbol->type))
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "array assignment element type metadata is inconsistent",
                assignment.span);
            return fail();
        }

        LoweredExpression index = lower(*subscript->index);
        if (!index.succeeded)
            return index;
        if (!index.value || index.value->type != TacType::INT)
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "array assignment index is not a converted int operand",
                subscript->index->span);
            return fail();
        }

        TacOperand stableIndex = *index.value;
        if (std::holds_alternative<SymbolRef>(stableIndex.storage))
        {
            if (!snapshotSymbol(
                    stableIndex, subscript->index->span, stableIndex))
                return fail();
        }

        LoweredExpression value = lower(*assignment.value);
        if (!value.succeeded)
            return value;
        if (!value.value)
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "array assignment RHS has no value",
                assignment.value->span);
            return fail();
        }
        if (value.value->type != elementType)
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "converted array assignment RHS type does not match element",
                assignment.value->span);
            return fail();
        }

        TempId resultId = 0;
        if (!allocateTemp(resultId, assignment.span))
            return fail();
        if (!appendInstruction(
                ArrayStoreInstruction{
                    arraySymbol->id, stableIndex, *value.value,
                    assignment.span},
                assignment.span))
            return fail();
        if (!appendInstruction(
                AssignInstruction{
                    TacTarget{elementType, TempRef{resultId}},
                    *value.value, assignment.span},
                assignment.span))
            return fail();

        return LoweredExpression{
            true, tempOperand(resultId, elementType)};
    }

    if (!targetInfo.referencedSymbol)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "assignment target is not a bound lvalue symbol",
            assignment.target->span);
        return fail();
    }

    const Symbol *targetSymbol = nullptr;
    if (!context_.findSymbol(
            *targetInfo.referencedSymbol, targetSymbol,
            assignment.target->span))
        return fail();
    if (targetSymbol->kind != SymbolKind::GLOBAL_VARIABLE &&
        targetSymbol->kind != SymbolKind::LOCAL_VARIABLE &&
        targetSymbol->kind != SymbolKind::PARAMETER)
    {
        context_.report(
            "E_TAC_SYMBOL_KIND_MISMATCH",
            "assignment target is not a writable variable symbol",
            assignment.target->span);
        return fail();
    }

    TacType targetType = TacType::INT;
    if (!toTacType(targetSymbol->type, targetType) ||
        targetInfo.type != targetSymbol->type ||
        info.type != targetSymbol->type)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "assignment target type metadata is inconsistent",
            assignment.span);
        return fail();
    }

    LoweredExpression value = lower(*assignment.value);
    if (!value.succeeded)
        return value;
    if (!value.value)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "assignment RHS has no value",
            assignment.value->span);
        return fail();
    }
    if (value.value->type != targetType)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "converted assignment RHS type does not match target",
            assignment.value->span);
        return fail();
    }

    TempId resultId = 0;
    if (!allocateTemp(resultId, assignment.span))
        return fail();
    if (!appendInstruction(
            AssignInstruction{
                TacTarget{targetType, SymbolRef{targetSymbol->id}},
                *value.value, assignment.span},
            assignment.span))
        return fail();
    if (!appendInstruction(
            AssignInstruction{
                TacTarget{targetType, TempRef{resultId}},
                *value.value, assignment.span},
            assignment.span))
        return fail();

    return LoweredExpression{
        true, tempOperand(resultId, targetType)};
}

LoweredExpression ExpressionLowerer::lowerCast(
    const CastExpression &cast, const ExpressionInfo &info)
{
    if (!cast.operand)
    {
        context_.report(
            "E_TAC_INVALID_AST", "cast expression has no operand",
            cast.span);
        return fail();
    }
    if (!info.explicitCastTarget)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "cast expression has no explicitCastTarget",
            cast.span);
        return fail();
    }
    if (!context_.model_.hasExpressionInfo(*cast.operand))
    {
        context_.report(
            "E_TAC_MISSING_EXPRESSION_INFO",
            "cast operand has no SemanticModel information",
            cast.operand->span);
        return fail();
    }

    const SemanticType target = *info.explicitCastTarget;
    const SemanticType source =
        context_.model_.expressionInfo(*cast.operand).type;
    TacType sourceType = TacType::INT;
    TacType targetType = TacType::INT;
    if (!toTacType(source, sourceType) ||
        !toTacType(target, targetType) ||
        info.type != target)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "cast source, target or result type is invalid",
            cast.span);
        return fail();
    }

    if (source == target)
    {
        LoweredExpression operand = lower(*cast.operand);
        if (!operand.succeeded)
            return operand;
        if (!operand.value || operand.value->type != targetType)
        {
            context_.report(
                "E_TAC_INVALID_EXPRESSION_INFO",
                "identity cast operand type does not match target",
                cast.span);
            return fail();
        }
        return operand;
    }

    CastKind kind = CastKind::CHAR_TO_INT;
    if (!explicitCastKind(source, target, kind))
    {
        context_.report(
            "E_TAC_INVALID_CAST",
            "unsupported explicit cast type pair",
            cast.span);
        return fail();
    }

    LoweredExpression operand = lower(*cast.operand);
    if (!operand.succeeded)
        return operand;
    if (!operand.value || operand.value->type != sourceType)
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "explicit cast operand type does not match SemanticModel",
            cast.span);
        return fail();
    }

    TempId id = 0;
    if (!allocateTemp(id, cast.span))
        return fail();
    if (!appendInstruction(
            CastInstruction{
                id, targetType, kind, *operand.value, cast.span},
            cast.span))
        return fail();
    return LoweredExpression{
        true, tempOperand(id, targetType)};
}

LoweredExpression ExpressionLowerer::lowerCall(
    const CallExpression &call, const ExpressionInfo &info)
{
    if (!call.callee)
    {
        context_.report(
            "E_TAC_INVALID_AST", "call expression has no callee",
            call.span);
        return fail();
    }
    if (!info.callTarget)
    {
        context_.report(
            "E_TAC_CALL_MAPPING_MISMATCH",
            "call expression has no callTarget metadata",
            call.span);
        return fail();
    }
    if (!context_.model_.hasExpressionInfo(*call.callee))
    {
        context_.report(
            "E_TAC_MISSING_EXPRESSION_INFO",
            "call callee has no SemanticModel information",
            call.callee->span);
        return fail();
    }
    const ExpressionInfo &calleeInfo =
        context_.model_.expressionInfo(*call.callee);
    if (!calleeInfo.referencedSymbol ||
        *calleeInfo.referencedSymbol != *info.callTarget)
    {
        context_.report(
            "E_TAC_CALL_MAPPING_MISMATCH",
            "call callee binding does not match callTarget",
            call.callee->span);
        return fail();
    }

    const Symbol *function = nullptr;
    if (!context_.findSymbol(*info.callTarget, function, call.span))
        return fail();
    if (function->kind != SymbolKind::FUNCTION)
    {
        context_.report(
            "E_TAC_SYMBOL_KIND_MISMATCH",
            "call target is not a function symbol",
            call.span);
        return fail();
    }
    if (!function->hasDefinition)
    {
        context_.report(
            "E_TAC_CALL_MAPPING_MISMATCH",
            "call target function has no definition",
            call.span);
        return fail();
    }

    TacType returnType = TacType::VOID;
    if (!toFunctionTacType(function->type, returnType) ||
        function->type != info.type)
    {
        context_.report(
            "E_TAC_CALL_MAPPING_MISMATCH",
            "call return type does not match function symbol",
            call.span);
        return fail();
    }
    if (call.arguments.size() != function->parameterTypes.size())
    {
        context_.report(
            "E_TAC_CALL_MAPPING_MISMATCH",
            "call argument count does not match function signature",
            call.span);
        return fail();
    }

    std::vector<TacType> expectedParameterTypes;
    expectedParameterTypes.reserve(function->parameterTypes.size());
    for (const SemanticType parameterType :
         function->parameterTypes)
    {
        TacType mapped = TacType::INT;
        if (!toTacType(parameterType, mapped))
        {
            context_.report(
                "E_TAC_INVALID_SYMBOL_TYPE",
                "call parameter has an illegal type",
                call.span);
            return fail();
        }
        expectedParameterTypes.push_back(mapped);
    }

    std::vector<TempRef> arguments;
    arguments.reserve(call.arguments.size());
    for (std::size_t i = 0; i < call.arguments.size(); ++i)
    {
        const ExpressionPtr &argumentPtr = call.arguments[i];
        if (!argumentPtr)
        {
            context_.report(
                "E_TAC_INVALID_AST",
                "call expression contains a null argument",
                call.span);
            return fail();
        }

        LoweredExpression argument = lower(*argumentPtr);
        if (!argument.succeeded)
            return fail();
        if (!argument.value)
        {
            context_.report(
                "E_TAC_CALL_MAPPING_MISMATCH",
                "call argument has no value",
                argumentPtr->span);
            return fail();
        }

        const TacType parameterType = expectedParameterTypes[i];
        if (argument.value->type != parameterType)
        {
            context_.report(
                "E_TAC_CALL_MAPPING_MISMATCH",
                "converted call argument type does not match parameter",
                argumentPtr->span);
            return fail();
        }

        TempId snapshotId = 0;
        if (!allocateTemp(snapshotId, argumentPtr->span))
            return fail();
        if (!appendInstruction(
                AssignInstruction{
                    TacTarget{parameterType, TempRef{snapshotId}},
                    *argument.value, argumentPtr->span},
                argumentPtr->span))
            return fail();
        arguments.push_back(TempRef{snapshotId});
    }

    std::optional<TempId> resultId;
    if (returnType != TacType::VOID)
    {
        TempId id = 0;
        if (!allocateTemp(id, call.span))
            return fail();
        resultId = id;
    }

    if (!appendInstruction(
            CallInstruction{
                resultId, returnType, function->id,
                std::move(arguments), call.span},
            call.span))
        return fail();

    if (!resultId)
        return LoweredExpression{true, std::nullopt};
    return LoweredExpression{
        true, tempOperand(*resultId, returnType)};
}

LoweredExpression ExpressionLowerer::lowerLogical(
    const BinaryExpression &binary, const ExpressionInfo &info)
{
    if (!info.shortCircuit ||
        info.type != SemanticType::intType())
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "logical expression metadata is invalid",
            binary.span);
        return fail();
    }
    if (!binary.left || !binary.right)
    {
        context_.report(
            "E_TAC_INVALID_AST",
            "logical expression has a null operand",
            binary.span);
        return fail();
    }

    const bool isAnd = binary.op == BinaryOperator::LOGICAL_AND;
    LoweredExpression left = lower(*binary.left);
    if (!left.succeeded)
        return fail();
    if (!left.value || !scalarTacType(left.value->type))
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "logical left operand is not a non-void scalar",
            binary.left->span);
        return fail();
    }

    TempId resultId = 0;
    if (!allocateTemp(resultId, binary.span))
        return fail();
    const std::int64_t defaultValue = isAnd ? 0 : 1;
    if (!appendInstruction(
            AssignInstruction{
                TacTarget{TacType::INT, TempRef{resultId}},
                TacOperand{
                    TacType::INT,
                    TacConstant{IntConstant{defaultValue}}},
                binary.span},
            binary.span))
        return fail();

    BlockId rhsBlock = 0;
    BlockId endBlock = 0;
    if (!createBlock(rhsBlock, binary.span) ||
        !createBlock(endBlock, binary.span))
        return fail();

    const BlockId initialTrue =
        isAnd ? rhsBlock : endBlock;
    const BlockId initialFalse =
        isAnd ? endBlock : rhsBlock;
    if (!terminateBlock(
            currentBlock_,
            BranchInstruction{
                *left.value, initialTrue, initialFalse, binary.span},
            binary.span))
        return fail();

    currentBlock_ = rhsBlock;
    LoweredExpression right = lower(*binary.right);
    if (!right.succeeded)
        return fail();
    if (!right.value || !scalarTacType(right.value->type))
    {
        context_.report(
            "E_TAC_INVALID_EXPRESSION_INFO",
            "logical right operand is not a non-void scalar",
            binary.right->span);
        return fail();
    }

    BlockId resultBlock = 0;
    if (!createBlock(resultBlock, binary.span))
        return fail();

    const BlockId rightTrue =
        isAnd ? resultBlock : endBlock;
    const BlockId rightFalse =
        isAnd ? endBlock : resultBlock;
    if (!terminateBlock(
            currentBlock_,
            BranchInstruction{
                *right.value, rightTrue, rightFalse, binary.span},
            binary.span))
        return fail();

    const std::int64_t resultValue = isAnd ? 1 : 0;
    if (!appendInstructionTo(
            resultBlock,
            AssignInstruction{
                TacTarget{TacType::INT, TempRef{resultId}},
                TacOperand{
                    TacType::INT,
                    TacConstant{IntConstant{resultValue}}},
                binary.span},
            binary.span))
        return fail();
    if (!terminateBlock(
            resultBlock,
            JumpInstruction{endBlock, binary.span},
            binary.span))
        return fail();

    currentBlock_ = endBlock;
    return LoweredExpression{
        true, tempOperand(resultId, TacType::INT)};
}

}
