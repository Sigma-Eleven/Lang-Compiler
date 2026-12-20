#pragma once

#include "ast.h"
#include <array>
#include <stdexcept>
#include <string>
#include <unordered_set>
#include <vector>

namespace lang
{

class IrError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

enum class TacKind
{
    ASSIGN,
    BINARY,
    UNARY,
    GOTO,
    IF_FALSE,
    LABEL,
    EVAL,
    LOOP_TEST,
    LOOP_VALUE
};

struct TacInstruction
{
    TacKind kind = TacKind::ASSIGN;
    std::string result;
    std::string lhs;
    std::string op;
    std::string rhs;
    std::string operand;
    std::string target;
    std::array<std::string, 4> args;
    int line = 1;

    std::string toString() const;
};

struct IrProgram
{
    std::vector<TacInstruction> instructions;
    std::string toString() const;
};

class IrGenerator
{
public:
    IrProgram generate(const Program &program);

private:
    struct LoopContext
    {
        std::string breakLabel;
        std::string continueLabel;
    };

    IrProgram program;
    int tempCounter = 0;
    int labelCounter = 0;
    std::unordered_set<std::string> usedNames;
    std::vector<LoopContext> loops;

    void collectNames(const Program &root);
    void collectExprNames(const Expr *expr);
    void collectStmtNames(const Stmt *stmt);

    std::string newTemp();
    std::string newLabel();

    void emitAssign(const std::string &result, const std::string &value, int line);
    void emitBinary(const std::string &result, const std::string &lhs,
                    const std::string &op, const std::string &rhs, int line);
    void emitUnary(const std::string &result, const std::string &op,
                   const std::string &rhs, int line);
    void emitGoto(const std::string &target, int line);
    void emitIfFalse(const std::string &operand, const std::string &target, int line);
    void emitLabel(const std::string &label, int line);
    void emitEval(const std::string &operand, int line);
    void emitLoopTest(const std::string &result, const std::string &start,
                      const std::string &end, const std::string &step,
                      const std::string &index, int line);
    void emitLoopValue(const std::string &result, const std::string &start,
                       const std::string &end, const std::string &step,
                       const std::string &index, int line);

    std::string emitExpr(const Expr *expr);
    std::string formatLiteral(const LiteralExpr *literal) const;
    std::string defaultValue(const std::string &type) const;

    void emitStmt(const Stmt *stmt);
    void emitBlock(const std::vector<StmtPtr> &body, const std::string &tailTarget,
                   bool declarationReturns = false);
    void emitDecl(const DeclStmt *stmt);
    void emitIf(const IfStmt *stmt, const std::string &tailTarget);
    void emitReturningIf(const IfStmt *stmt, const std::string &tailTarget);
    void emitFor(const ForStmt *stmt);

    [[noreturn]] void unsupported(int line, const std::string &message) const;
};

}
