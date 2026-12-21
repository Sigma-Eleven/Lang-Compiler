#include "cfront/tac_types.hpp"

#include <cstring>
#include <limits>
#include <type_traits>

namespace cfront
{

namespace
{

static_assert(sizeof(double) == sizeof(std::uint64_t),
              "TAC FloatConstant requires 64-bit double");
static_assert(std::numeric_limits<double>::is_iec559,
              "TAC FloatConstant requires IEEE 754 double");

}

FloatConstant floatConstantFromDouble(double value) noexcept
{
    FloatConstant result;
    std::memcpy(&result.binary64Bits, &value, sizeof(result.binary64Bits));
    return result;
}

double floatConstantToDouble(FloatConstant value) noexcept
{
    double result = 0.0;
    std::memcpy(&result, &value.binary64Bits, sizeof(result));
    return result;
}

TacType castSourceType(CastKind kind) noexcept
{
    switch (kind)
    {
    case CastKind::CHAR_TO_INT:
    case CastKind::CHAR_TO_FLOAT:
        return TacType::CHAR;
    case CastKind::INT_TO_FLOAT:
    case CastKind::INT_TO_CHAR:
        return TacType::INT;
    case CastKind::FLOAT_TO_INT:
    case CastKind::FLOAT_TO_CHAR:
        return TacType::FLOAT;
    }
    return TacType::VOID;
}

TacType castTargetType(CastKind kind) noexcept
{
    switch (kind)
    {
    case CastKind::CHAR_TO_INT:
    case CastKind::FLOAT_TO_INT:
        return TacType::INT;
    case CastKind::CHAR_TO_FLOAT:
    case CastKind::INT_TO_FLOAT:
        return TacType::FLOAT;
    case CastKind::INT_TO_CHAR:
    case CastKind::FLOAT_TO_CHAR:
        return TacType::CHAR;
    }
    return TacType::VOID;
}

bool isTerminator(const TacInstruction &instruction) noexcept
{
    return std::holds_alternative<JumpInstruction>(instruction) ||
           std::holds_alternative<BranchInstruction>(instruction) ||
           std::holds_alternative<ReturnInstruction>(instruction);
}

TacGenerationResult TacGenerationResult::success(TacProgram program)
{
    return TacGenerationResult(true, std::move(program));
}

TacGenerationResult TacGenerationResult::failure(
    DiagnosticList diagnostics)
{
    return TacGenerationResult(std::move(diagnostics));
}

TacGenerationResult::TacGenerationResult(
    TacGenerationResult &&other) noexcept
    : success_(other.success_),
      diagnostics_(std::move(other.diagnostics_)),
      program_(std::move(other.program_))
{
    other.success_ = false;
    other.diagnostics_.clear();
    other.program_.reset();
}

TacGenerationResult &TacGenerationResult::operator=(
    TacGenerationResult &&other) noexcept
{
    if (this == &other)
        return *this;

    success_ = other.success_;
    diagnostics_ = std::move(other.diagnostics_);
    program_ = std::move(other.program_);
    other.success_ = false;
    other.diagnostics_.clear();
    other.program_.reset();
    return *this;
}

TacGenerationResult::TacGenerationResult(
    bool success, TacProgram program)
    : success_(success),
      program_(std::make_unique<TacProgram>(std::move(program)))
{
}

TacGenerationResult::TacGenerationResult(DiagnosticList diagnostics)
    : success_(false), diagnostics_(std::move(diagnostics)), program_(nullptr)
{
}

bool TacGenerationResult::succeeded() const noexcept
{
    return success_;
}

TacGenerationResult::operator bool() const noexcept
{
    return success_;
}

const DiagnosticList &TacGenerationResult::diagnostics() const noexcept
{
    return diagnostics_;
}

const TacProgram *TacGenerationResult::program() const noexcept
{
    return success_ ? program_.get() : nullptr;
}

std::unique_ptr<TacProgram> TacGenerationResult::takeProgram() noexcept
{
    if (!success_ || !program_)
        return nullptr;

    std::unique_ptr<TacProgram> result = std::move(program_);
    success_ = false;
    diagnostics_.clear();
    return result;
}

const char *tacTypeName(TacType type) noexcept
{
    switch (type)
    {
    case TacType::INT: return "int";
    case TacType::FLOAT: return "float";
    case TacType::CHAR: return "char";
    case TacType::VOID: return "void";
    }
    return "void";
}

const char *unaryOpName(UnaryOp op) noexcept
{
    switch (op)
    {
    case UnaryOp::NEGATE: return "NEG";
    case UnaryOp::LOGICAL_NOT: return "NOT";
    }
    return "UNKNOWN";
}

const char *binaryOpName(BinaryOp op) noexcept
{
    switch (op)
    {
    case BinaryOp::ADD: return "ADD";
    case BinaryOp::SUBTRACT: return "SUB";
    case BinaryOp::MULTIPLY: return "MUL";
    case BinaryOp::DIVIDE: return "DIV";
    case BinaryOp::MODULO: return "MOD";
    }
    return "UNKNOWN";
}

const char *compareOpName(CompareOp op) noexcept
{
    switch (op)
    {
    case CompareOp::EQUAL: return "EQ";
    case CompareOp::NOT_EQUAL: return "NE";
    case CompareOp::LESS: return "LT";
    case CompareOp::LESS_EQUAL: return "LE";
    case CompareOp::GREATER: return "GT";
    case CompareOp::GREATER_EQUAL: return "GE";
    }
    return "UNKNOWN";
}

const char *castKindName(CastKind kind) noexcept
{
    switch (kind)
    {
    case CastKind::CHAR_TO_INT: return "CHAR_TO_INT";
    case CastKind::CHAR_TO_FLOAT: return "CHAR_TO_FLOAT";
    case CastKind::INT_TO_FLOAT: return "INT_TO_FLOAT";
    case CastKind::INT_TO_CHAR: return "INT_TO_CHAR";
    case CastKind::FLOAT_TO_INT: return "FLOAT_TO_INT";
    case CastKind::FLOAT_TO_CHAR: return "FLOAT_TO_CHAR";
    }
    return "UNKNOWN";
}

}
