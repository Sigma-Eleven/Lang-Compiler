#pragma once

#include "cfront/diagnostic.hpp"
#include "cfront/source_location.hpp"
#include "cfront/symbol_table.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace cfront
{

using TempId = std::uint32_t;
using BlockId = std::uint32_t;
using TempCount = std::uint64_t;

enum class TacType
{
    INT,
    FLOAT,
    CHAR,
    VOID
};

struct IntConstant
{
    std::int64_t value = 0;
};

struct FloatConstant
{
    std::uint64_t binary64Bits = 0;
};

struct CharConstant
{
    std::uint8_t value = 0;
};

using TacConstant = std::variant<IntConstant, FloatConstant, CharConstant>;

FloatConstant floatConstantFromDouble(double value) noexcept;
double floatConstantToDouble(FloatConstant value) noexcept;

struct ArrayZeroInitializer
{
};

using TacGlobalInitializer =
    std::variant<TacConstant, ArrayZeroInitializer>;

struct SymbolRef
{
    SymbolId id = 0;
};

struct TempRef
{
    TempId id = 0;
};

using OperandStorage = std::variant<TacConstant, SymbolRef, TempRef>;

struct TacOperand
{
    TacType type = TacType::INT;
    OperandStorage storage = IntConstant{};
};

using TargetStorage = std::variant<SymbolRef, TempRef>;

struct TacTarget
{
    TacType type = TacType::INT;
    TargetStorage storage = SymbolRef{};
};

struct TacGlobal
{
    SymbolId symbol = 0;
    TacGlobalInitializer initializer = TacConstant{IntConstant{}};
};

struct TacSymbolInfo
{
    SymbolId id = 0;
    std::string sourceName;
    SymbolKind kind = SymbolKind::GLOBAL_VARIABLE;
    TacType type = TacType::INT;
    std::optional<SymbolId> ownerFunction;
    std::vector<TacType> parameterTypes;
    bool hasDefinition = false;
    std::optional<std::uint32_t> arrayLength;
};

struct TacParameter
{
    SymbolId symbol = 0;
    TacType type = TacType::INT;
    std::string sourceName;
};

struct TacLocal
{
    SymbolId symbol = 0;
    TacType type = TacType::INT;
    std::string sourceName;
};

enum class UnaryOp
{
    NEGATE,
    LOGICAL_NOT
};

enum class BinaryOp
{
    ADD,
    SUBTRACT,
    MULTIPLY,
    DIVIDE,
    MODULO
};

enum class CompareOp
{
    EQUAL,
    NOT_EQUAL,
    LESS,
    LESS_EQUAL,
    GREATER,
    GREATER_EQUAL
};

enum class CastKind
{
    CHAR_TO_INT,
    CHAR_TO_FLOAT,
    INT_TO_FLOAT,
    INT_TO_CHAR,
    FLOAT_TO_INT,
    FLOAT_TO_CHAR
};

TacType castSourceType(CastKind kind) noexcept;
TacType castTargetType(CastKind kind) noexcept;

struct AssignInstruction
{
    TacTarget target;
    TacOperand source;
    SourceSpan span;
};

struct UnaryInstruction
{
    TempId result = 0;
    TacType resultType = TacType::INT;
    UnaryOp op = UnaryOp::NEGATE;
    TacOperand operand;
    SourceSpan span;
};

struct BinaryInstruction
{
    TempId result = 0;
    TacType resultType = TacType::INT;
    BinaryOp op = BinaryOp::ADD;
    TacOperand left;
    TacOperand right;
    SourceSpan span;
};

struct CompareInstruction
{
    TempId result = 0;
    CompareOp op = CompareOp::EQUAL;
    TacType operandType = TacType::INT;
    TacOperand left;
    TacOperand right;
    SourceSpan span;
};

struct CastInstruction
{
    TempId result = 0;
    TacType resultType = TacType::INT;
    CastKind kind = CastKind::CHAR_TO_INT;
    TacOperand operand;
    SourceSpan span;
};

struct CallInstruction
{
    std::optional<TempId> result;
    TacType resultType = TacType::VOID;
    SymbolId targetFunction = 0;
    std::vector<TempRef> arguments;
    SourceSpan span;
};

struct JumpInstruction
{
    BlockId target = 0;
    SourceSpan span;
};

struct BranchInstruction
{
    TacOperand condition;
    BlockId trueBlock = 0;
    BlockId falseBlock = 0;
    SourceSpan span;
};

struct ReturnInstruction
{
    std::optional<TacOperand> value;
    SourceSpan span;
};

struct ArrayZeroInstruction
{
    SymbolId array = 0;
    SourceSpan span;
};

struct ArrayLoadInstruction
{
    TempId result = 0;
    TacType resultType = TacType::INT;
    SymbolId array = 0;
    TacOperand index;
    SourceSpan span;
};

struct ArrayStoreInstruction
{
    SymbolId array = 0;
    TacOperand index;
    TacOperand value;
    SourceSpan span;
};

using TacInstruction = std::variant<
    AssignInstruction,
    UnaryInstruction,
    BinaryInstruction,
    CompareInstruction,
    CastInstruction,
    CallInstruction,
    JumpInstruction,
    BranchInstruction,
    ReturnInstruction,
    ArrayZeroInstruction,
    ArrayLoadInstruction,
    ArrayStoreInstruction>;

bool isTerminator(const TacInstruction &instruction) noexcept;

struct TacBlock
{
    BlockId id = 0;
    std::vector<TacInstruction> instructions;
};

struct TacFunction
{
    SymbolId symbol = 0;
    std::string sourceName;
    TacType returnType = TacType::VOID;
    std::vector<TacParameter> parameters;
    std::vector<TacLocal> locals;
    BlockId entryBlock = 0;
    TempCount tempCount = 0;
    std::vector<TacBlock> blocks;
};

struct TacProgram
{
    std::vector<TacSymbolInfo> symbols;
    std::vector<TacGlobal> globals;
    std::vector<TacFunction> functions;
};

// A failed result never carries a TacProgram. Construction is restricted to
// the success/failure factories so partial programs cannot be exposed.
class TacGenerationResult
{
public:
    static TacGenerationResult success(TacProgram program);
    static TacGenerationResult failure(DiagnosticList diagnostics);

    TacGenerationResult(const TacGenerationResult &) = delete;
    TacGenerationResult &operator=(const TacGenerationResult &) = delete;
    TacGenerationResult(TacGenerationResult &&other) noexcept;
    TacGenerationResult &operator=(TacGenerationResult &&other) noexcept;

    bool succeeded() const noexcept;
    explicit operator bool() const noexcept;
    const DiagnosticList &diagnostics() const noexcept;
    const TacProgram *program() const noexcept;
    std::unique_ptr<TacProgram> takeProgram() noexcept;

private:
    TacGenerationResult(bool success, TacProgram program);
    explicit TacGenerationResult(DiagnosticList diagnostics);

    bool success_ = false;
    DiagnosticList diagnostics_;
    std::unique_ptr<TacProgram> program_;
};

const char *tacTypeName(TacType type) noexcept;
const char *unaryOpName(UnaryOp op) noexcept;
const char *binaryOpName(BinaryOp op) noexcept;
const char *compareOpName(CompareOp op) noexcept;
const char *castKindName(CastKind kind) noexcept;

}
