#pragma once

#include "cfront/ast.hpp"

#include <optional>

namespace cfront
{

enum class SemanticTypeKind
{
    INT,
    FLOAT,
    CHAR,
    VOID,
    ERROR
};

struct SemanticType
{
    SemanticTypeKind kind = SemanticTypeKind::ERROR;

    static constexpr SemanticType intType()
    {
        return {SemanticTypeKind::INT};
    }

    static constexpr SemanticType floatType()
    {
        return {SemanticTypeKind::FLOAT};
    }

    static constexpr SemanticType charType()
    {
        return {SemanticTypeKind::CHAR};
    }

    static constexpr SemanticType voidType()
    {
        return {SemanticTypeKind::VOID};
    }

    static constexpr SemanticType errorType()
    {
        return {SemanticTypeKind::ERROR};
    }

    constexpr bool operator==(const SemanticType &other) const
    {
        return kind == other.kind;
    }

    constexpr bool operator!=(const SemanticType &other) const
    {
        return !(*this == other);
    }
};

enum class ImplicitConversionKind
{
    NONE,
    CHAR_TO_INT,
    CHAR_TO_FLOAT,
    INT_TO_FLOAT
};

SemanticType semanticTypeFromSpecifier(TypeSpecifierKind kind);
const char *semanticTypeKindName(SemanticTypeKind kind) noexcept;
const char *implicitConversionKindName(ImplicitConversionKind kind) noexcept;

bool isScalarNumeric(SemanticType type);
bool isIntegerLike(SemanticType type);
bool isVoid(SemanticType type);
bool isErrorType(SemanticType type);

SemanticType commonArithmeticType(SemanticType left, SemanticType right);
std::optional<ImplicitConversionKind> findImplicitConversion(
    SemanticType source, SemanticType target);

}
