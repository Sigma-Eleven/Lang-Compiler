#include "semantic_analyzer_internal.hpp"

#include <algorithm>
#include <cmath>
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

constexpr std::uint64_t kMinMagnitude =
    std::uint64_t{1} << 63;
constexpr double kInt64MinAsDouble = -9223372036854775808.0;
constexpr double kInt64UpperBoundAsDouble = 9223372036854775808.0;

bool isUnknown(const ConstantValue &value)
{
    return std::holds_alternative<std::monostate>(value);
}

bool constantTruth(const ConstantValue &value, SemanticType type)
{
    if (const auto *integer = std::get_if<std::int64_t>(&value))
        return *integer != 0;
    if (const auto *floating = std::get_if<double>(&value))
        return *floating != 0.0;
    if (const auto *character = std::get_if<std::uint8_t>(&value))
        return *character != 0;
    (void)type;
    return false;
}

std::optional<std::int64_t> checkedAdd(
    std::int64_t left, std::int64_t right)
{
    if ((right > 0 &&
         left > std::numeric_limits<std::int64_t>::max() - right) ||
        (right < 0 &&
         left < std::numeric_limits<std::int64_t>::min() - right))
        return std::nullopt;
    return left + right;
}

std::optional<std::int64_t> checkedSubtract(
    std::int64_t left, std::int64_t right)
{
    if ((right > 0 &&
         left < std::numeric_limits<std::int64_t>::min() + right) ||
        (right < 0 &&
         left > std::numeric_limits<std::int64_t>::max() + right))
        return std::nullopt;
    return left - right;
}

std::optional<std::int64_t> checkedMultiply(
    std::int64_t left, std::int64_t right)
{
    if (left == 0 || right == 0)
        return 0;
    if (left == -1)
    {
        if (right == std::numeric_limits<std::int64_t>::min())
            return std::nullopt;
        return -right;
    }
    if (right == -1)
    {
        if (left == std::numeric_limits<std::int64_t>::min())
            return std::nullopt;
        return -left;
    }
    if (left > 0)
    {
        if (right > 0)
        {
            if (left > std::numeric_limits<std::int64_t>::max() / right)
                return std::nullopt;
        }
        else if (right < std::numeric_limits<std::int64_t>::min() / left)
            return std::nullopt;
    }
    else if (right > 0)
    {
        if (left < std::numeric_limits<std::int64_t>::min() / right)
            return std::nullopt;
    }
    else if (left < std::numeric_limits<std::int64_t>::max() / right)
        return std::nullopt;
    return left * right;
}

double ieeeDivide(double left, double right)
{
    if (right != 0.0)
        return left / right;
    if (left == 0.0 || std::isnan(left))
        return std::numeric_limits<double>::quiet_NaN();
    const bool negative =
        std::signbit(left) != std::signbit(right);
    return negative ? -std::numeric_limits<double>::infinity()
                    : std::numeric_limits<double>::infinity();
}

bool truncateToInt64(double value, std::int64_t &result)
{
    if (!std::isfinite(value))
        return false;
    const double truncated = std::trunc(value);
    if (!(truncated >= kInt64MinAsDouble &&
          truncated < kInt64UpperBoundAsDouble))
        return false;
    result = static_cast<std::int64_t>(truncated);
    return true;
}

bool truncateToChar(double value, std::uint8_t &result)
{
    if (!std::isfinite(value))
        return false;
    const double truncated = std::trunc(value);
    if (!(truncated >= 0.0 && truncated <= 255.0))
        return false;
    result = static_cast<std::uint8_t>(truncated);
    return true;
}

}

void SemanticAnalysisContext::storeExpressionInfo(
    const Expression &expression, ExpressionInfo info)
{
    if (info.convertedType.kind == SemanticTypeKind::ERROR &&
        info.type.kind != SemanticTypeKind::ERROR)
    {
        info.convertedType = info.type;
    }
    model_.recordExpressionInfo(expression, std::move(info));
}

ConstantValue SemanticAnalysisContext::convertConstant(
    const ConstantValue &value, SemanticType source,
    SemanticType target) const
{
    if (isUnknown(value) || source == target)
        return value;
    if (source.kind == SemanticTypeKind::CHAR &&
        target.kind == SemanticTypeKind::INT)
    {
        if (const auto *character = std::get_if<std::uint8_t>(&value))
            return static_cast<std::int64_t>(*character);
    }
    if (source.kind == SemanticTypeKind::CHAR &&
        target.kind == SemanticTypeKind::FLOAT)
    {
        if (const auto *character = std::get_if<std::uint8_t>(&value))
            return static_cast<double>(*character);
    }
    if (source.kind == SemanticTypeKind::INT &&
        target.kind == SemanticTypeKind::FLOAT)
    {
        if (const auto *integer = std::get_if<std::int64_t>(&value))
            return static_cast<double>(*integer);
    }
    if (source.kind == SemanticTypeKind::INT &&
        target.kind == SemanticTypeKind::CHAR)
    {
        if (const auto *integer = std::get_if<std::int64_t>(&value))
        {
            return static_cast<std::uint8_t>(
                static_cast<std::uint64_t>(*integer) & 0xFFU);
        }
    }
    if (source.kind == SemanticTypeKind::FLOAT &&
        target.kind == SemanticTypeKind::INT)
    {
        if (const auto *floating = std::get_if<double>(&value))
        {
            std::int64_t converted = 0;
            if (truncateToInt64(*floating, converted))
                return converted;
        }
        return std::monostate{};
    }
    if (source.kind == SemanticTypeKind::FLOAT &&
        target.kind == SemanticTypeKind::CHAR)
    {
        if (const auto *floating = std::get_if<double>(&value))
        {
            std::uint8_t converted = 0;
            if (truncateToChar(*floating, converted))
                return converted;
        }
        return std::monostate{};
    }
    return value;
}

ConstantValue SemanticAnalysisContext::evaluateUnaryConstant(
    UnaryOperator op, const ConstantValue &operand,
    SemanticType operandType, SemanticType resultType) const
{
    if (isUnknown(operand))
        return std::monostate{};

    if (op == UnaryOperator::LOGICAL_NOT)
        return std::int64_t{constantTruth(operand, operandType) ? 0 : 1};

    if (resultType.kind == SemanticTypeKind::FLOAT)
    {
        if (const auto *floating = std::get_if<double>(&operand))
        {
            if (op == UnaryOperator::NEGATE)
                return -*floating;
            return *floating;
        }
        return std::monostate{};
    }

    if (resultType.kind == SemanticTypeKind::INT)
    {
        if (const auto *integer = std::get_if<std::int64_t>(&operand))
        {
            if (op == UnaryOperator::PLUS)
                return *integer;
            if (*integer == std::numeric_limits<std::int64_t>::min())
                return std::monostate{};
            return -*integer;
        }
    }
    return std::monostate{};
}

ConstantValue SemanticAnalysisContext::evaluateBinaryConstant(
    BinaryOperator op, const ConstantValue &left,
    const ConstantValue &right, SemanticType operandType,
    SemanticType resultType) const
{
    if (isUnknown(left) || isUnknown(right))
        return std::monostate{};

    const bool comparison =
        op == BinaryOperator::LESS || op == BinaryOperator::LESS_EQUAL ||
        op == BinaryOperator::GREATER ||
        op == BinaryOperator::GREATER_EQUAL ||
        op == BinaryOperator::EQUAL || op == BinaryOperator::NOT_EQUAL;

    if (operandType.kind == SemanticTypeKind::INT)
    {
        const auto *lhs = std::get_if<std::int64_t>(&left);
        const auto *rhs = std::get_if<std::int64_t>(&right);
        if (lhs == nullptr || rhs == nullptr)
            return std::monostate{};

        bool boolean = false;
        switch (op)
        {
        case BinaryOperator::LESS: boolean = *lhs < *rhs; break;
        case BinaryOperator::LESS_EQUAL: boolean = *lhs <= *rhs; break;
        case BinaryOperator::GREATER: boolean = *lhs > *rhs; break;
        case BinaryOperator::GREATER_EQUAL: boolean = *lhs >= *rhs; break;
        case BinaryOperator::EQUAL: boolean = *lhs == *rhs; break;
        case BinaryOperator::NOT_EQUAL: boolean = *lhs != *rhs; break;
        default: break;
        }
        if (comparison)
            return std::int64_t{boolean ? 1 : 0};

        if (op == BinaryOperator::ADD)
        {
            const auto result = checkedAdd(*lhs, *rhs);
            return result ? ConstantValue{*result} : ConstantValue{};
        }
        if (op == BinaryOperator::SUBTRACT)
        {
            const auto result = checkedSubtract(*lhs, *rhs);
            return result ? ConstantValue{*result} : ConstantValue{};
        }
        if (op == BinaryOperator::MULTIPLY)
        {
            const auto result = checkedMultiply(*lhs, *rhs);
            return result ? ConstantValue{*result} : ConstantValue{};
        }
        if (op == BinaryOperator::DIVIDE)
        {
            if (*rhs == 0 || (*lhs == std::numeric_limits<std::int64_t>::min() &&
                             *rhs == -1))
                return std::monostate{};
            return *lhs / *rhs;
        }
        if (op == BinaryOperator::MODULO)
        {
            if (*rhs == 0 || (*lhs == std::numeric_limits<std::int64_t>::min() &&
                             *rhs == -1))
                return std::monostate{};
            return *lhs % *rhs;
        }
        (void)resultType;
        return std::monostate{};
    }

    if (operandType.kind == SemanticTypeKind::FLOAT)
    {
        const auto *lhs = std::get_if<double>(&left);
        const auto *rhs = std::get_if<double>(&right);
        if (lhs == nullptr || rhs == nullptr)
            return std::monostate{};

        if (comparison)
        {
            bool boolean = false;
            switch (op)
            {
            case BinaryOperator::LESS: boolean = *lhs < *rhs; break;
            case BinaryOperator::LESS_EQUAL: boolean = *lhs <= *rhs; break;
            case BinaryOperator::GREATER: boolean = *lhs > *rhs; break;
            case BinaryOperator::GREATER_EQUAL: boolean = *lhs >= *rhs; break;
            case BinaryOperator::EQUAL: boolean = *lhs == *rhs; break;
            case BinaryOperator::NOT_EQUAL: boolean = *lhs != *rhs; break;
            default: break;
            }
            return std::int64_t{boolean ? 1 : 0};
        }
        if (op == BinaryOperator::ADD)
            return *lhs + *rhs;
        if (op == BinaryOperator::SUBTRACT)
            return *lhs - *rhs;
        if (op == BinaryOperator::MULTIPLY)
            return *lhs * *rhs;
        if (op == BinaryOperator::DIVIDE)
            return ieeeDivide(*lhs, *rhs);
        return std::monostate{};
    }
    return std::monostate{};
}

ConstantValue SemanticAnalysisContext::evaluateCastConstant(
    const ConstantValue &operand, SemanticType source,
    SemanticType target, bool &valid) const
{
    valid = true;
    if (isUnknown(operand))
        return std::monostate{};
    if (source == target)
        return operand;

    if (target.kind == SemanticTypeKind::INT ||
        target.kind == SemanticTypeKind::FLOAT ||
        target.kind == SemanticTypeKind::CHAR)
    {
        if (source.kind == SemanticTypeKind::FLOAT &&
            (target.kind == SemanticTypeKind::INT ||
             target.kind == SemanticTypeKind::CHAR))
        {
            const auto *floating = std::get_if<double>(&operand);
            if (floating == nullptr)
                return std::monostate{};
            if (target.kind == SemanticTypeKind::INT)
            {
                std::int64_t converted = 0;
                if (!truncateToInt64(*floating, converted))
                {
                    valid = false;
                    return std::monostate{};
                }
                return converted;
            }
            std::uint8_t converted = 0;
            if (!truncateToChar(*floating, converted))
            {
                valid = false;
                return std::monostate{};
            }
            return converted;
        }
        return convertConstant(operand, source, target);
    }
    valid = false;
    return std::monostate{};
}

SemanticType SemanticAnalysisContext::analyzeExpression(
    const Expression &expression)
{
    if (dynamic_cast<const IntegerLiteralExpression *>(&expression) ||
        dynamic_cast<const FloatLiteralExpression *>(&expression) ||
        dynamic_cast<const CharacterLiteralExpression *>(&expression))
        return analyzeLiteral(expression);
    if (const auto *identifier =
            dynamic_cast<const IdentifierExpression *>(&expression))
        return analyzeIdentifier(*identifier);
    if (const auto *unary = dynamic_cast<const UnaryExpression *>(&expression))
        return analyzeUnary(*unary);
    if (const auto *binary =
            dynamic_cast<const BinaryExpression *>(&expression))
        return analyzeBinary(*binary);
    if (const auto *assignment =
            dynamic_cast<const AssignmentExpression *>(&expression))
        return analyzeAssignment(*assignment);
    if (const auto *cast = dynamic_cast<const CastExpression *>(&expression))
        return analyzeCast(*cast);
    if (const auto *call = dynamic_cast<const CallExpression *>(&expression))
        return analyzeCall(*call);
    if (const auto *subscript =
            dynamic_cast<const SubscriptExpression *>(&expression))
        return analyzeSubscript(*subscript);

    if (dynamic_cast<const ErrorExpression *>(&expression) != nullptr)
    {
        report("E_SEM_INVALID_AST",
               "cannot analyze a parser error placeholder",
               expression.span);
    }
    else
    {
        report("E_SEM_INVALID_AST",
               "unsupported expression node",
               expression.span);
    }
    ExpressionInfo info;
    info.type = SemanticType::errorType();
    storeExpressionInfo(expression, std::move(info));
    return SemanticType::errorType();
}

SemanticType SemanticAnalysisContext::analyzeLiteral(
    const Expression &expression)
{
    ExpressionInfo info;
    if (const auto *integer =
            dynamic_cast<const IntegerLiteralExpression *>(&expression))
    {
        if (integer->value.magnitude <=
            static_cast<std::uint64_t>(
                std::numeric_limits<std::int64_t>::max()))
        {
            info.type = SemanticType::intType();
            info.constantValue =
                static_cast<std::int64_t>(integer->value.magnitude);
        }
        else
        {
            report("E_SEM_INTEGER_MAGNITUDE_RANGE",
                   "integer magnitude 2^63 is only valid as the direct "
                   "operand of unary '-'",
                   expression.span);
            info.type = SemanticType::errorType();
        }
    }
    else if (const auto *floating =
                 dynamic_cast<const FloatLiteralExpression *>(&expression))
    {
        info.type = SemanticType::floatType();
        info.constantValue = floating->value;
    }
    else if (const auto *character =
                 dynamic_cast<const CharacterLiteralExpression *>(&expression))
    {
        info.type = SemanticType::charType();
        info.constantValue = character->value;
    }
    storeExpressionInfo(expression, std::move(info));
    return isErrorType(info.type) ? SemanticType::errorType() : info.type;
}

SemanticType SemanticAnalysisContext::analyzeIdentifier(
    const IdentifierExpression &identifier)
{
    ExpressionInfo info;
    const std::optional<SymbolId> symbolId =
        model_.symbolTable().lookup(identifier.name);
    if (!symbolId)
    {
        report("E_SEM_UNDECLARED_IDENTIFIER",
               "use of undeclared identifier '" + identifier.name + "'",
               identifier.span);
        info.type = SemanticType::errorType();
        storeExpressionInfo(identifier, std::move(info));
        return info.type;
    }

    const Symbol &symbol = model_.symbolTable().symbol(*symbolId);
    info.referencedSymbol = *symbolId;
    if (symbol.kind == SymbolKind::FUNCTION)
    {
        report("E_SEM_FUNCTION_USED_AS_VALUE",
               "function '" + identifier.name +
                   "' can only be used as a call target",
               identifier.span);
        info.type = SemanticType::errorType();
    }
    else
    {
        info.type = symbol.type;
        if (isArrayType(symbol.type))
        {
            report("E_SEM_ARRAY_AS_SCALAR",
                   "array '" + identifier.name +
                       "' cannot be used as a scalar expression",
                   identifier.span);
            info.type = SemanticType::errorType();
            info.isLValue = false;
            storeExpressionInfo(identifier, std::move(info));
            return SemanticType::errorType();
        }
        info.isLValue = !isErrorType(symbol.type);
    }
    storeExpressionInfo(identifier, std::move(info));
    return info.type;
}

SemanticType SemanticAnalysisContext::analyzeSubscript(
    const SubscriptExpression &subscript)
{
    ExpressionInfo result;
    std::optional<SymbolId> arrayId;
    SemanticType elementType = SemanticType::errorType();

    if (!subscript.base || !subscript.index)
    {
        report("E_SEM_INVALID_AST",
               "subscript expression has a null child",
               subscript.span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(subscript, std::move(result));
        return result.type;
    }

    if (const auto *identifier =
            dynamic_cast<const IdentifierExpression *>(subscript.base.get()))
    {
        const std::optional<SymbolId> symbolId =
            model_.symbolTable().lookup(identifier->name);
        ExpressionInfo baseInfo;
        if (!symbolId)
        {
            report("E_SEM_UNDECLARED_IDENTIFIER",
                   "use of undeclared identifier '" +
                       identifier->name + "'",
                   identifier->span);
            baseInfo.type = SemanticType::errorType();
        }
        else
        {
            const Symbol &symbol =
                model_.symbolTable().symbol(*symbolId);
            baseInfo.referencedSymbol = *symbolId;
            baseInfo.type = symbol.type;
            baseInfo.isLValue = false;
            if (isArrayType(symbol.type))
            {
                arrayId = *symbolId;
                elementType = arrayElementType(symbol.type);
            }
            else if (!isErrorType(symbol.type))
            {
                report("E_SEM_ARRAY_BASE_NOT_ARRAY",
                       "subscript base must be an array variable",
                       subscript.base->span);
            }
        }
        storeExpressionInfo(*subscript.base, std::move(baseInfo));
    }
    else
    {
        (void)analyzeExpression(*subscript.base);
        report("E_SEM_ARRAY_BASE_NOT_ARRAY",
               "subscript base must be an array variable",
               subscript.base->span);
    }

    SemanticType indexType = SemanticType::errorType();
    if (const auto *identifier =
            dynamic_cast<const IdentifierExpression *>(subscript.index.get()))
    {
        const std::optional<SymbolId> symbolId =
            model_.symbolTable().lookup(identifier->name);
        if (symbolId &&
            isArrayType(model_.symbolTable().symbol(*symbolId).type))
        {
            ExpressionInfo indexInfo;
            indexInfo.referencedSymbol = *symbolId;
            indexInfo.type =
                model_.symbolTable().symbol(*symbolId).type;
            indexInfo.isLValue = false;
            indexType = indexInfo.type;
            storeExpressionInfo(*subscript.index, std::move(indexInfo));
        }
        else
        {
            indexType = analyzeExpression(*subscript.index);
        }
    }
    else
    {
        indexType = analyzeExpression(*subscript.index);
    }

    bool indexValid = false;
    if (!isErrorType(indexType))
    {
        if (indexType.kind != SemanticTypeKind::INT &&
            indexType.kind != SemanticTypeKind::CHAR)
        {
            report("E_SEM_ARRAY_INDEX_NOT_INTEGER",
                   "array subscript must have integer type",
                   subscript.index->span);
        }
        else
        {
            indexValid = applyImplicitConversion(
                *subscript.index, SemanticType::intType(),
                "E_SEM_ARRAY_INDEX_NOT_INTEGER",
                subscript.index->span, false);
        }
    }

    if (arrayId && indexValid)
    {
        result.type = elementType;
        result.isLValue = true;
        result.arrayAccess = ArrayAccessInfo{*arrayId};

        const ExpressionInfo &indexInfo =
            model_.expressionInfo(*subscript.index);
        const ConstantValue converted = convertConstant(
            indexInfo.constantValue, indexInfo.type,
            SemanticType::intType());
        if (const auto *constant =
                std::get_if<std::int64_t>(&converted))
        {
            const Symbol &array = model_.symbolTable().symbol(*arrayId);
            const std::uint64_t length = arrayLength(array.type);
            if (*constant < 0 ||
                static_cast<std::uint64_t>(*constant) >= length)
            {
                report("E_SEM_ARRAY_INDEX_OUT_OF_BOUNDS",
                       "constant array subscript is out of bounds",
                       subscript.index->span);
            }
        }
    }
    else
    {
        result.type = SemanticType::errorType();
    }

    storeExpressionInfo(subscript, std::move(result));
    return model_.expressionInfo(subscript).type;
}

SemanticType SemanticAnalysisContext::analyzeUnary(
    const UnaryExpression &unary)
{
    ExpressionInfo result;
    if (unary.op == UnaryOperator::NEGATE)
    {
        const auto *literal =
            dynamic_cast<const IntegerLiteralExpression *>(unary.operand.get());
        if (literal != nullptr &&
            literal->value.magnitude == kMinMagnitude)
        {
            ExpressionInfo literalInfo;
            literalInfo.type = SemanticType::intType();
            storeExpressionInfo(*unary.operand, std::move(literalInfo));

            result.type = SemanticType::intType();
            result.constantValue =
                std::numeric_limits<std::int64_t>::min();
            storeExpressionInfo(unary, std::move(result));
            return SemanticType::intType();
        }
    }

    SemanticType operandType = analyzeExpression(*unary.operand);
    if (isErrorType(operandType))
    {
        result.type = SemanticType::errorType();
        storeExpressionInfo(unary, std::move(result));
        return result.type;
    }
    if (isVoid(operandType))
    {
        report("E_SEM_VOID_VALUE",
               "unary operator requires an expression with a value",
               unary.operand->span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(unary, std::move(result));
        return result.type;
    }

    if (unary.op == UnaryOperator::LOGICAL_NOT)
    {
        const ExpressionInfo &operandInfo =
            model_.expressionInfo(*unary.operand);
        result.type = SemanticType::intType();
        result.constantValue = evaluateUnaryConstant(
            unary.op, operandInfo.constantValue,
            operandType, result.type);
        storeExpressionInfo(unary, std::move(result));
        return result.type;
    }

    SemanticType resultType = operandType;
    if (operandType.kind == SemanticTypeKind::CHAR)
    {
        if (!applyImplicitConversion(
                *unary.operand, SemanticType::intType(),
                "E_SEM_INVALID_UNARY_OPERATOR", unary.span, true))
        {
            result.type = SemanticType::errorType();
            storeExpressionInfo(unary, std::move(result));
            return result.type;
        }
        resultType = SemanticType::intType();
    }
    else if (operandType.kind != SemanticTypeKind::INT &&
             operandType.kind != SemanticTypeKind::FLOAT)
    {
        report("E_SEM_INVALID_UNARY_OPERATOR",
               "invalid operand type for unary operator",
               unary.span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(unary, std::move(result));
        return result.type;
    }

    const ExpressionInfo &operandInfo =
        model_.expressionInfo(*unary.operand);
    ConstantValue operandConstant = operandInfo.constantValue;
    if (operandType.kind == SemanticTypeKind::CHAR)
    {
        operandConstant = convertConstant(
            operandConstant, operandType, resultType);
    }

    if (unary.op == UnaryOperator::NEGATE &&
        resultType.kind == SemanticTypeKind::INT)
    {
        const auto *integer =
            std::get_if<std::int64_t>(&operandConstant);
        if (integer != nullptr &&
            *integer == std::numeric_limits<std::int64_t>::min())
        {
            report("E_SEM_INTEGER_OVERFLOW",
                   "negating INT64_MIN overflows signed 64-bit integer",
                   unary.span);
            result.type = resultType;
            storeExpressionInfo(unary, std::move(result));
            return resultType;
        }
    }

    result.type = resultType;
    result.constantValue = evaluateUnaryConstant(
        unary.op, operandConstant, resultType, resultType);
    storeExpressionInfo(unary, std::move(result));
    return resultType;
}

SemanticType SemanticAnalysisContext::analyzeBinary(
    const BinaryExpression &binary)
{
    const SemanticType leftType = analyzeExpression(*binary.left);
    const SemanticType rightType = analyzeExpression(*binary.right);
    ExpressionInfo result;
    if (isErrorType(leftType) || isErrorType(rightType))
    {
        result.type = SemanticType::errorType();
        storeExpressionInfo(binary, std::move(result));
        return result.type;
    }
    if (isVoid(leftType) || isVoid(rightType))
    {
        report("E_SEM_VOID_VALUE",
               "binary operator requires expressions with values",
               binary.span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(binary, std::move(result));
        return result.type;
    }

    const bool logical =
        binary.op == BinaryOperator::LOGICAL_AND ||
        binary.op == BinaryOperator::LOGICAL_OR;
    if (logical)
    {
        if (!isScalarNumeric(leftType) || !isScalarNumeric(rightType))
        {
            report("E_SEM_INVALID_BINARY_OPERATOR",
                   "logical operators require scalar numeric operands",
                   binary.span);
            result.type = SemanticType::errorType();
            storeExpressionInfo(binary, std::move(result));
            return result.type;
        }

        result.type = SemanticType::intType();
        result.shortCircuit = true;
        const ExpressionInfo &leftInfo =
            model_.expressionInfo(*binary.left);
        const ExpressionInfo &rightInfo =
            model_.expressionInfo(*binary.right);
        const bool leftKnown = !isUnknown(leftInfo.constantValue);
        const bool rightKnown = !isUnknown(rightInfo.constantValue);
        const bool leftTruth =
            leftKnown && constantTruth(leftInfo.constantValue, leftType);
        const bool rightTruth =
            rightKnown && constantTruth(rightInfo.constantValue, rightType);
        if (binary.op == BinaryOperator::LOGICAL_AND)
        {
            if ((leftKnown && !leftTruth) ||
                (leftKnown && leftTruth && rightKnown))
                result.constantValue =
                    std::int64_t{(leftTruth && rightTruth) ? 1 : 0};
        }
        else
        {
            if ((leftKnown && leftTruth) ||
                (leftKnown && !leftTruth && rightKnown))
                result.constantValue =
                    std::int64_t{(leftTruth || rightTruth) ? 1 : 0};
        }
        storeExpressionInfo(binary, std::move(result));
        return result.type;
    }

    const SemanticType common =
        commonArithmeticType(leftType, rightType);
    if (isErrorType(common))
    {
        report("E_SEM_INVALID_BINARY_OPERATOR",
               "invalid operand types for binary operator",
               binary.span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(binary, std::move(result));
        return result.type;
    }

    if (binary.op == BinaryOperator::MODULO &&
        !isIntegerLike(leftType) && !isIntegerLike(rightType))
    {
        report("E_SEM_INVALID_BINARY_OPERATOR",
               "'%' requires integer operands",
               binary.span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(binary, std::move(result));
        return result.type;
    }
    if (binary.op == BinaryOperator::MODULO &&
        (leftType.kind == SemanticTypeKind::FLOAT ||
         rightType.kind == SemanticTypeKind::FLOAT))
    {
        report("E_SEM_INVALID_BINARY_OPERATOR",
               "'%' does not accept floating-point operands",
               binary.span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(binary, std::move(result));
        return result.type;
    }

    const SemanticType operandType =
        binary.op == BinaryOperator::MODULO
            ? SemanticType::intType()
            : common;
    if (!applyImplicitConversion(
            *binary.left, operandType, "E_SEM_INVALID_BINARY_OPERATOR",
            binary.left->span, true) ||
        !applyImplicitConversion(
            *binary.right, operandType, "E_SEM_INVALID_BINARY_OPERATOR",
            binary.right->span, true))
    {
        result.type = SemanticType::errorType();
        storeExpressionInfo(binary, std::move(result));
        return result.type;
    }

    const bool comparison =
        binary.op == BinaryOperator::LESS ||
        binary.op == BinaryOperator::LESS_EQUAL ||
        binary.op == BinaryOperator::GREATER ||
        binary.op == BinaryOperator::GREATER_EQUAL ||
        binary.op == BinaryOperator::EQUAL ||
        binary.op == BinaryOperator::NOT_EQUAL;
    result.type = comparison ? SemanticType::intType() : operandType;

    const ExpressionInfo &leftInfo = model_.expressionInfo(*binary.left);
    const ExpressionInfo &rightInfo = model_.expressionInfo(*binary.right);
    const ConstantValue leftConstant = convertConstant(
        leftInfo.constantValue, leftType, operandType);
    const ConstantValue rightConstant = convertConstant(
        rightInfo.constantValue, rightType, operandType);
    result.constantValue = evaluateBinaryConstant(
        binary.op, leftConstant, rightConstant,
        operandType, result.type);
    storeExpressionInfo(binary, std::move(result));
    return model_.expressionInfo(binary).type;
}

SemanticType SemanticAnalysisContext::analyzeAssignment(
    const AssignmentExpression &assignment)
{
    if (!assignment.target || !assignment.value)
    {
        report("E_SEM_INVALID_AST",
               "assignment expression has a null child",
               assignment.span);
        ExpressionInfo result;
        result.type = SemanticType::errorType();
        storeExpressionInfo(assignment, std::move(result));
        return result.type;
    }

    bool wholeArrayTarget = false;
    SemanticType targetType = SemanticType::errorType();
    if (const auto *identifier =
            dynamic_cast<const IdentifierExpression *>(assignment.target.get()))
    {
        const std::optional<SymbolId> symbolId =
            model_.symbolTable().lookup(identifier->name);
        if (symbolId)
        {
            const Symbol &symbol =
                model_.symbolTable().symbol(*symbolId);
            if (isArrayType(symbol.type))
            {
                ExpressionInfo targetInfo;
                targetInfo.referencedSymbol = *symbolId;
                targetInfo.type = symbol.type;
                targetInfo.isLValue = false;
                storeExpressionInfo(*assignment.target, std::move(targetInfo));
                targetType = symbol.type;
                wholeArrayTarget = true;
                report("E_SEM_ARRAY_WHOLE_ASSIGNMENT",
                       "arrays cannot be assigned as whole objects",
                       assignment.target->span);
            }
        }
    }
    if (!wholeArrayTarget)
        targetType = analyzeExpression(*assignment.target);
    const SemanticType valueType = analyzeExpression(*assignment.value);
    ExpressionInfo result;

    if (wholeArrayTarget)
    {
        result.type = SemanticType::errorType();
        storeExpressionInfo(assignment, std::move(result));
        return result.type;
    }

    const ExpressionInfo &targetInfo =
        model_.expressionInfo(*assignment.target);
    if (!isErrorType(targetType) && !targetInfo.isLValue)
    {
        report("E_SEM_NOT_LVALUE",
               "left side of assignment is not a modifiable lvalue",
               assignment.target->span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(assignment, std::move(result));
        return result.type;
    }
    if (isErrorType(targetType) || isErrorType(valueType))
    {
        result.type = SemanticType::errorType();
        storeExpressionInfo(assignment, std::move(result));
        return result.type;
    }
    if (isVoid(targetType) || isVoid(valueType))
    {
        report("E_SEM_VOID_VALUE",
               "assignment requires expressions with values",
               assignment.span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(assignment, std::move(result));
        return result.type;
    }

    if (!applyImplicitConversion(
            *assignment.value, targetType,
            "E_SEM_INCOMPATIBLE_ASSIGNMENT",
            assignment.span, true))
    {
        result.type = SemanticType::errorType();
        storeExpressionInfo(assignment, std::move(result));
        return result.type;
    }

    const ExpressionInfo &valueInfo =
        model_.expressionInfo(*assignment.value);
    result.type = targetType;
    result.constantValue = convertConstant(
        valueInfo.constantValue, valueType, targetType);
    storeExpressionInfo(assignment, std::move(result));
    return targetType;
}

SemanticType SemanticAnalysisContext::analyzeCast(
    const CastExpression &cast)
{
    const SemanticType target =
        semanticTypeFromSpecifier(cast.targetType.kind);
    const SemanticType source = analyzeExpression(*cast.operand);
    ExpressionInfo result;
    result.explicitCastTarget = target;

    if (target.kind == SemanticTypeKind::VOID ||
        !isScalarNumeric(target))
    {
        report("E_SEM_INVALID_EXPLICIT_CAST",
               "explicit cast target must be int, float, or char",
               cast.targetType.span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(cast, std::move(result));
        return result.type;
    }
    if (isErrorType(source))
    {
        result.type = target;
        storeExpressionInfo(cast, std::move(result));
        return target;
    }
    if (isVoid(source))
    {
        report("E_SEM_INVALID_EXPLICIT_CAST",
               "a void expression cannot be explicitly cast",
               cast.span);
        result.type = SemanticType::errorType();
        storeExpressionInfo(cast, std::move(result));
        return result.type;
    }

    result.type = target;
    const ExpressionInfo &operandInfo =
        model_.expressionInfo(*cast.operand);
    bool valid = true;
    result.constantValue = evaluateCastConstant(
        operandInfo.constantValue, source, target, valid);
    if (!valid)
    {
        const char *code =
            target.kind == SemanticTypeKind::INT
                ? "E_SEM_FLOAT_TO_INT_RANGE"
                : "E_SEM_FLOAT_TO_CHAR_RANGE";
        report(code,
               target.kind == SemanticTypeKind::INT
                   ? "floating-point value is outside int64 range or not finite"
                   : "floating-point value is outside char range or not finite",
               cast.span);
    }
    storeExpressionInfo(cast, std::move(result));
    return target;
}

SemanticType SemanticAnalysisContext::analyzeCall(
    const CallExpression &call)
{
    std::optional<SymbolId> functionId;
    const auto *identifier =
        dynamic_cast<const IdentifierExpression *>(call.callee.get());
    if (identifier == nullptr)
    {
        (void)analyzeExpression(*call.callee);
        report("E_SEM_INVALID_CALL_TARGET",
               "function call target must be a function identifier",
               call.callee->span);
    }
    else
    {
        const std::optional<SymbolId> found =
            model_.symbolTable().lookup(identifier->name);
        ExpressionInfo calleeInfo;
        if (!found)
        {
            report("E_SEM_UNDECLARED_FUNCTION",
                   "call to undeclared function '" + identifier->name + "'",
                   identifier->span);
            calleeInfo.type = SemanticType::errorType();
        }
        else
        {
            const Symbol &symbol = model_.symbolTable().symbol(*found);
            calleeInfo.referencedSymbol = *found;
            if (symbol.kind != SymbolKind::FUNCTION)
            {
                report("E_SEM_CALL_NON_FUNCTION",
                       "'" + identifier->name + "' is not a function",
                       identifier->span);
                calleeInfo.type = SemanticType::errorType();
            }
            else
            {
                functionId = *found;
                calleeInfo.type = SemanticType::voidType();
            }
        }
        storeExpressionInfo(*identifier, std::move(calleeInfo));
    }

    std::vector<SemanticType> argumentTypes;
    argumentTypes.reserve(call.arguments.size());
    for (const ExpressionPtr &argument : call.arguments)
        argumentTypes.push_back(analyzeExpression(*argument));

    SemanticType resultType = SemanticType::errorType();
    ExpressionInfo result;
    if (functionId)
    {
        const Symbol &function = model_.symbolTable().symbol(*functionId);
        result.callTarget = *functionId;
        resultType = function.type;
        callSites_[*functionId].push_back(call.span);

        if (argumentTypes.size() != function.parameterTypes.size())
        {
            report("E_SEM_ARGUMENT_COUNT",
                   "function '" + function.name + "' expects " +
                       std::to_string(function.parameterTypes.size()) +
                       " argument(s), got " +
                       std::to_string(argumentTypes.size()),
                   call.span);
        }

        const std::size_t checked = std::min(
            argumentTypes.size(), function.parameterTypes.size());
        for (std::size_t i = 0; i < checked; ++i)
        {
            if (isErrorType(argumentTypes[i]))
                continue;
            if (isVoid(argumentTypes[i]))
            {
                report("E_SEM_ARGUMENT_TYPE",
                       "argument " + std::to_string(i + 1) +
                           " has no value",
                       call.arguments[i]->span);
                continue;
            }
            (void)applyImplicitConversion(
                *call.arguments[i], function.parameterTypes[i],
                "E_SEM_ARGUMENT_TYPE", call.arguments[i]->span, true);
        }
    }

    result.type = resultType;
    storeExpressionInfo(call, std::move(result));
    return resultType;
}

std::optional<SemanticType> SemanticAnalysisContext::analyzeCondition(
    const Expression &expression, const char *context)
{
    const SemanticType type = analyzeExpression(expression);
    if (isErrorType(type))
        return std::nullopt;
    if (!isScalarNumeric(type))
    {
        report("E_SEM_INVALID_CONDITION",
               std::string(context) +
                   " condition must be a scalar numeric expression",
               expression.span);
        return std::nullopt;
    }
    return type;
}

bool SemanticAnalysisContext::applyImplicitConversion(
    const Expression &expression, SemanticType target,
    const char *diagnosticCode, const SourceSpan &diagnosticSpan,
    bool reportVoidAsValue)
{
    ExpressionInfo info = model_.expressionInfo(expression);
    if (isErrorType(info.type) || isErrorType(target))
        return true;
    if (isVoid(info.type))
    {
        report(reportVoidAsValue ? "E_SEM_VOID_VALUE" : diagnosticCode,
               reportVoidAsValue
                   ? "void expression has no value"
                   : "cannot implicitly convert void",
               diagnosticSpan);
        return false;
    }

    const std::optional<ImplicitConversionKind> conversion =
        findImplicitConversion(info.type, target);
    if (!conversion)
    {
        report(diagnosticCode,
               std::string("cannot implicitly convert ") +
                   semanticTypeKindName(info.type.kind) + " to " +
                   semanticTypeKindName(target.kind),
               diagnosticSpan);
        return false;
    }

    info.implicitConversion = *conversion;
    info.convertedType = target;
    storeExpressionInfo(expression, std::move(info));
    return true;
}

}
