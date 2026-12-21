#include "cfront/semantic_types.hpp"

namespace cfront
{

SemanticType semanticTypeFromSpecifier(TypeSpecifierKind kind)
{
    switch (kind)
    {
    case TypeSpecifierKind::INT:
        return SemanticType::intType();
    case TypeSpecifierKind::FLOAT:
        return SemanticType::floatType();
    case TypeSpecifierKind::CHAR:
        return SemanticType::charType();
    case TypeSpecifierKind::VOID:
        return SemanticType::voidType();
    }
    return SemanticType::errorType();
}

const char *semanticTypeKindName(SemanticTypeKind kind) noexcept
{
    switch (kind)
    {
    case SemanticTypeKind::INT: return "int";
    case SemanticTypeKind::FLOAT: return "float";
    case SemanticTypeKind::CHAR: return "char";
    case SemanticTypeKind::VOID: return "void";
    case SemanticTypeKind::ERROR: return "<error>";
    }
    return "<error>";
}

const char *implicitConversionKindName(
    ImplicitConversionKind kind) noexcept
{
    switch (kind)
    {
    case ImplicitConversionKind::NONE: return "none";
    case ImplicitConversionKind::CHAR_TO_INT: return "char-to-int";
    case ImplicitConversionKind::CHAR_TO_FLOAT: return "char-to-float";
    case ImplicitConversionKind::INT_TO_FLOAT: return "int-to-float";
    }
    return "none";
}

bool isScalarNumeric(SemanticType type)
{
    return type.kind == SemanticTypeKind::INT ||
           type.kind == SemanticTypeKind::FLOAT ||
           type.kind == SemanticTypeKind::CHAR;
}

bool isIntegerLike(SemanticType type)
{
    return type.kind == SemanticTypeKind::INT ||
           type.kind == SemanticTypeKind::CHAR;
}

bool isVoid(SemanticType type)
{
    return type.kind == SemanticTypeKind::VOID;
}

bool isErrorType(SemanticType type)
{
    return type.kind == SemanticTypeKind::ERROR;
}

SemanticType commonArithmeticType(SemanticType left, SemanticType right)
{
    if (!isScalarNumeric(left) || !isScalarNumeric(right))
        return SemanticType::errorType();
    if (left.kind == SemanticTypeKind::FLOAT ||
        right.kind == SemanticTypeKind::FLOAT)
        return SemanticType::floatType();
    return SemanticType::intType();
}

std::optional<ImplicitConversionKind> findImplicitConversion(
    SemanticType source, SemanticType target)
{
    if (source.kind == SemanticTypeKind::ERROR ||
        target.kind == SemanticTypeKind::ERROR)
        return ImplicitConversionKind::NONE;
    if (source == target)
        return ImplicitConversionKind::NONE;
    if (source.kind == SemanticTypeKind::CHAR &&
        target.kind == SemanticTypeKind::INT)
        return ImplicitConversionKind::CHAR_TO_INT;
    if (source.kind == SemanticTypeKind::CHAR &&
        target.kind == SemanticTypeKind::FLOAT)
        return ImplicitConversionKind::CHAR_TO_FLOAT;
    if (source.kind == SemanticTypeKind::INT &&
        target.kind == SemanticTypeKind::FLOAT)
        return ImplicitConversionKind::INT_TO_FLOAT;
    return std::nullopt;
}

}
