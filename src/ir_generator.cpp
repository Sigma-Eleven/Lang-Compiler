#include "ir_generator.h"
#include "nlohmann/json.hpp"
#include <iomanip>
#include <sstream>
#include <utility>

namespace lang
{

namespace
{
std::string joinField(const std::string &a, const std::string &b)
{
    return a + b;
}
}

std::string TacInstruction::toString() const
{
    switch (kind)
    {
    case TacKind::ASSIGN:
        return result + " = " + lhs;
    case TacKind::BINARY:
        return result + " = " + lhs + " " + op + " " + rhs;
    case TacKind::UNARY:
        return result + " = " + op + rhs;
    case TacKind::GOTO:
        return "GOTO " + target;
    case TacKind::IF_FALSE:
        return "IF_FALSE " + operand + " GOTO " + target;
    case TacKind::LABEL:
        return target + ":";
    case TacKind::EVAL:
        return "EVAL " + operand;
    case TacKind::LOOP_TEST:
        return result + " = LOOP_TEST " + args[0] + " " + args[1] + " " +
               args[2] + " " + args[3];
    case TacKind::LOOP_VALUE:
        return result + " = LOOP_VALUE " + args[0] + " " + args[1] + " " +
               args[2] + " " + args[3];
    }
    return "";
}

std::string IrProgram::toString() const
{
    std::ostringstream out;
    for (const auto &instruction : instructions)
        out << instruction.toString() << '\n';
    return out.str();
}

IrProgram IrGenerator::generate(const Program &root)
{
    program.instructions.clear();
    tempCounter = 0;
    labelCounter = 0;
    usedNames.clear();
    loops.clear();
    collectNames(root);

    for (const auto &stmt : root.stmts)
        emitStmt(stmt.get());
    return program;
}

void IrGenerator::collectNames(const Program &root)
{
    for (const auto &stmt : root.stmts)
        collectStmtNames(stmt.get());
}

void IrGenerator::collectExprNames(const Expr *expr)
{
    if (expr == nullptr)
        return;
    if (auto ident = dynamic_cast<const IdentExpr *>(expr))
    {
        usedNames.insert(ident->name);
        return;
    }
    if (auto unary = dynamic_cast<const UnaryExpr *>(expr))
    {
        collectExprNames(unary->rhs.get());
        return;
    }
    if (auto binary = dynamic_cast<const BinaryExpr *>(expr))
    {
        collectExprNames(binary->lhs.get());
        collectExprNames(binary->rhs.get());
        return;
    }
    if (auto call = dynamic_cast<const CallExpr *>(expr))
    {
        collectExprNames(call->callee.get());
        for (const auto &arg : call->args)
            collectExprNames(arg.get());
        return;
    }
    if (auto access = dynamic_cast<const AccessExpr *>(expr))
    {
        collectExprNames(access->target.get());
    }
}

void IrGenerator::collectStmtNames(const Stmt *stmt)
{
    if (stmt == nullptr)
        return;
    if (auto exprStmt = dynamic_cast<const ExprStmt *>(stmt))
    {
        collectExprNames(exprStmt->expr.get());
        return;
    }
    if (auto assign = dynamic_cast<const AssignStmt *>(stmt))
    {
        usedNames.insert(assign->name);
        collectExprNames(assign->expr.get());
        return;
    }
    if (auto decl = dynamic_cast<const DeclStmt *>(stmt))
    {
        usedNames.insert(decl->name);
        if (decl->init.has_value())
            collectExprNames(decl->init->get());
        for (const auto &child : decl->initBlock)
            collectStmtNames(child.get());
        return;
    }
    if (auto ifStmt = dynamic_cast<const IfStmt *>(stmt))
    {
        collectExprNames(ifStmt->cond.get());
        for (const auto &child : ifStmt->thenBody)
            collectStmtNames(child.get());
        for (const auto &branch : ifStmt->elifs)
        {
            collectExprNames(branch.first.get());
            for (const auto &child : branch.second)
                collectStmtNames(child.get());
        }
        for (const auto &child : ifStmt->elseBody)
            collectStmtNames(child.get());
        return;
    }
    if (auto forStmt = dynamic_cast<const ForStmt *>(stmt))
    {
        usedNames.insert(forStmt->iter);
        for (const auto &arg : forStmt->args)
            collectExprNames(arg.get());
        for (const auto &child : forStmt->body)
            collectStmtNames(child.get());
        return;
    }
    if (auto obj = dynamic_cast<const ObjStmt *>(stmt))
    {
        collectExprNames(obj->idExpr.get());
        for (const auto &child : obj->body)
            collectStmtNames(child.get());
        return;
    }
    if (auto breakStmt = dynamic_cast<const BreakStmt *>(stmt))
    {
        for (const auto &child : breakStmt->body)
            collectStmtNames(child.get());
        return;
    }
    if (auto continueStmt = dynamic_cast<const ContinueStmt *>(stmt))
    {
        for (const auto &child : continueStmt->body)
            collectStmtNames(child.get());
    }
}

std::string IrGenerator::newTemp()
{
    while (true)
    {
        ++tempCounter;
        std::string name = "t" + std::to_string(tempCounter);
        if (usedNames.insert(name).second)
            return name;
    }
}

std::string IrGenerator::newLabel()
{
    ++labelCounter;
    return "L" + std::to_string(labelCounter);
}

void IrGenerator::emitAssign(const std::string &result, const std::string &value, int line)
{
    TacInstruction instruction;
    instruction.kind = TacKind::ASSIGN;
    instruction.result = joinField(result, "");
    instruction.lhs = value;
    instruction.line = line;
    program.instructions.push_back(std::move(instruction));
}

void IrGenerator::emitBinary(const std::string &result, const std::string &lhs,
                             const std::string &op, const std::string &rhs, int line)
{
    TacInstruction instruction;
    instruction.kind = TacKind::BINARY;
    instruction.result = result;
    instruction.lhs = lhs;
    instruction.op = op;
    instruction.rhs = rhs;
    instruction.line = line;
    program.instructions.push_back(std::move(instruction));
}

void IrGenerator::emitUnary(const std::string &result, const std::string &op,
                            const std::string &rhs, int line)
{
    TacInstruction instruction;
    instruction.kind = TacKind::UNARY;
    instruction.result = result;
    instruction.op = op;
    instruction.rhs = rhs;
    instruction.line = line;
    program.instructions.push_back(std::move(instruction));
}

void IrGenerator::emitGoto(const std::string &target, int line)
{
    TacInstruction instruction;
    instruction.kind = TacKind::GOTO;
    instruction.target = target;
    instruction.line = line;
    program.instructions.push_back(std::move(instruction));
}

void IrGenerator::emitIfFalse(const std::string &operand, const std::string &target, int line)
{
    TacInstruction instruction;
    instruction.kind = TacKind::IF_FALSE;
    instruction.operand = operand;
    instruction.target = target;
    instruction.line = line;
    program.instructions.push_back(std::move(instruction));
}

void IrGenerator::emitLabel(const std::string &label, int line)
{
    TacInstruction instruction;
    instruction.kind = TacKind::LABEL;
    instruction.target = label;
    instruction.line = line;
    program.instructions.push_back(std::move(instruction));
}

void IrGenerator::emitEval(const std::string &operand, int line)
{
    TacInstruction instruction;
    instruction.kind = TacKind::EVAL;
    instruction.operand = operand;
    instruction.line = line;
    program.instructions.push_back(std::move(instruction));
}

void IrGenerator::emitLoopTest(const std::string &result, const std::string &start,
                               const std::string &end, const std::string &step,
                               const std::string &index, int line)
{
    TacInstruction instruction;
    instruction.kind = TacKind::LOOP_TEST;
    instruction.result = result;
    instruction.args = {start, end, step, index};
    instruction.line = line;
    program.instructions.push_back(std::move(instruction));
}

void IrGenerator::emitLoopValue(const std::string &result, const std::string &start,
                                const std::string &end, const std::string &step,
                                const std::string &index, int line)
{
    TacInstruction instruction;
    instruction.kind = TacKind::LOOP_VALUE;
    instruction.result = result;
    instruction.args = {start, end, step, index};
    instruction.line = line;
    program.instructions.push_back(std::move(instruction));
}

std::string IrGenerator::formatLiteral(const LiteralExpr *literal) const
{
    switch (literal->kind)
    {
    case LiteralExpr::Kind::INTEGER:
        return std::to_string(literal->ival);
    case LiteralExpr::Kind::FLOAT:
    {
        std::ostringstream out;
        out << std::setprecision(17) << literal->dval;
        std::string value = out.str();
        if (value.find_first_of(".eE") == std::string::npos)
            value += ".0";
        return value;
    }
    case LiteralExpr::Kind::STRING:
        return nlohmann::json(literal->sval).dump();
    case LiteralExpr::Kind::BOOL:
        return literal->bval ? "true" : "false";
    }
    return "0";
}

std::string IrGenerator::defaultValue(const std::string &type) const
{
    if (type == "num")
        return "0";
    if (type == "str")
        return "\"\"";
    if (type == "bool")
        return "false";
    return "0";
}

std::string IrGenerator::emitExpr(const Expr *expr)
{
    if (expr == nullptr)
        unsupported(1, "missing expression node");
    if (auto literal = dynamic_cast<const LiteralExpr *>(expr))
        return formatLiteral(literal);
    if (auto ident = dynamic_cast<const IdentExpr *>(expr))
        return ident->name;
    if (auto unary = dynamic_cast<const UnaryExpr *>(expr))
    {
        std::string operand = emitExpr(unary->rhs.get());
        std::string result = newTemp();
        emitUnary(result, unary->op, operand, unary->line);
        return result;
    }
    if (auto binary = dynamic_cast<const BinaryExpr *>(expr))
    {
        std::string left = emitExpr(binary->lhs.get());
        std::string right = emitExpr(binary->rhs.get());
        std::string result = newTemp();
        emitBinary(result, left, binary->op, right, binary->line);
        return result;
    }
    if (auto call = dynamic_cast<const CallExpr *>(expr))
        unsupported(call->line, "function calls are not supported by --emit-ir");
    if (auto access = dynamic_cast<const AccessExpr *>(expr))
        unsupported(access->line, "member access is not supported by --emit-ir");
    unsupported(expr->line, "unsupported expression node");
}

void IrGenerator::unsupported(int line, const std::string &message) const
{
    throw IrError("IR generation error (line " + std::to_string(line) + "): " + message);
}

void IrGenerator::emitStmt(const Stmt *stmt)
{
    if (auto exprStmt = dynamic_cast<const ExprStmt *>(stmt))
    {
        std::string value = emitExpr(exprStmt->expr.get());
        emitEval(value, exprStmt->line);
        return;
    }
    if (auto assign = dynamic_cast<const AssignStmt *>(stmt))
    {
        std::string value = emitExpr(assign->expr.get());
        emitAssign(assign->name, value, assign->line);
        return;
    }
    if (auto decl = dynamic_cast<const DeclStmt *>(stmt))
    {
        emitDecl(decl);
        return;
    }
    if (auto ifStmt = dynamic_cast<const IfStmt *>(stmt))
    {
        emitIf(ifStmt, "");
        return;
    }
    if (auto forStmt = dynamic_cast<const ForStmt *>(stmt))
    {
        emitFor(forStmt);
        return;
    }
    if (auto obj = dynamic_cast<const ObjStmt *>(stmt))
    {
        unsupported(obj->line,
                    "object construction is not supported by --emit-ir; use the default interpreter mode");
    }
    if (auto breakStmt = dynamic_cast<const BreakStmt *>(stmt))
    {
        if (loops.empty())
            unsupported(breakStmt->line, "break used outside a for loop");
        std::string target = loops.back().breakLabel;
        for (const auto &child : breakStmt->body)
            emitStmt(child.get());
        emitGoto(target, breakStmt->line);
        return;
    }
    if (auto continueStmt = dynamic_cast<const ContinueStmt *>(stmt))
    {
        if (loops.empty())
            unsupported(continueStmt->line, "continue used outside a for loop");
        std::string target = loops.back().continueLabel;
        for (const auto &child : continueStmt->body)
            emitStmt(child.get());
        emitGoto(target, continueStmt->line);
        return;
    }
    unsupported(stmt == nullptr ? 1 : stmt->line, "unsupported statement node");
}

void IrGenerator::emitBlock(const std::vector<StmtPtr> &body, const std::string &tailTarget,
                            bool declarationReturns)
{
    for (size_t i = 0; i < body.size(); ++i)
    {
        const Stmt *stmt = body[i].get();
        bool isLast = (i + 1 == body.size());
        if (!isLast || tailTarget.empty())
        {
            emitStmt(stmt);
            continue;
        }

        if (auto exprStmt = dynamic_cast<const ExprStmt *>(stmt))
        {
            std::string value = emitExpr(exprStmt->expr.get());
            emitAssign(tailTarget, value, exprStmt->line);
        }
        else if (auto ifStmt = dynamic_cast<const IfStmt *>(stmt))
        {
            emitReturningIf(ifStmt, tailTarget);
        }
        else if (auto decl = dynamic_cast<const DeclStmt *>(stmt))
        {
            if (declarationReturns)
            {
                emitDecl(decl);
                emitAssign(tailTarget, decl->name, decl->line);
            }
            else
            {
                emitStmt(stmt);
            }
        }
        else
        {
            emitStmt(stmt);
        }
    }
}

void IrGenerator::emitDecl(const DeclStmt *stmt)
{
    if (stmt->init.has_value())
    {
        std::string value = emitExpr(stmt->init->get());
        emitAssign(stmt->name, value, stmt->line);
        return;
    }
    if (!stmt->initBlock.empty())
    {
        emitAssign(stmt->name, defaultValue(stmt->type), stmt->line);
        emitBlock(stmt->initBlock, stmt->name, true);
        return;
    }
    emitAssign(stmt->name, defaultValue(stmt->type), stmt->line);
}

void IrGenerator::emitIf(const IfStmt *stmt, const std::string &tailTarget)
{
    std::string endLabel = newLabel();
    std::string nextLabel = newLabel();

    std::string condition = emitExpr(stmt->cond.get());
    emitIfFalse(condition, nextLabel, stmt->cond->line);
    emitBlock(stmt->thenBody, tailTarget);
    emitGoto(endLabel, stmt->line);
    emitLabel(nextLabel, stmt->line);

    for (const auto &branch : stmt->elifs)
    {
        nextLabel = newLabel();
        condition = emitExpr(branch.first.get());
        emitIfFalse(condition, nextLabel, branch.first->line);
        emitBlock(branch.second, tailTarget);
        emitGoto(endLabel, branch.first->line);
        emitLabel(nextLabel, branch.first->line);
    }

    if (!stmt->elseBody.empty())
        emitBlock(stmt->elseBody, tailTarget);
    emitLabel(endLabel, stmt->line);
}

void IrGenerator::emitReturningIf(const IfStmt *stmt, const std::string &tailTarget)
{
    emitAssign(tailTarget, "0", stmt->line);
    emitIf(stmt, tailTarget);
}

void IrGenerator::emitFor(const ForStmt *stmt)
{
    if (stmt->args.empty())
        unsupported(stmt->line, "for loop requires at least one argument");

    std::string startValue = "1";
    std::string endValue;
    std::string stepValue = "1";

    if (stmt->args.size() == 1)
    {
        endValue = emitExpr(stmt->args[0].get());
    }
    else
    {
        startValue = emitExpr(stmt->args[0].get());
        endValue = emitExpr(stmt->args[1].get());
        if (stmt->args.size() >= 3)
            stepValue = emitExpr(stmt->args[2].get());
    }

    std::string startTemp = newTemp();
    emitAssign(startTemp, startValue, stmt->line);
    std::string endTemp = newTemp();
    emitAssign(endTemp, endValue, stmt->line);
    std::string stepTemp = newTemp();
    emitAssign(stepTemp, stepValue, stmt->line);
    std::string indexTemp = newTemp();
    emitAssign(indexTemp, "0", stmt->line);

    std::string conditionLabel = newLabel();
    std::string continueLabel = newLabel();
    std::string endLabel = newLabel();

    emitLabel(conditionLabel, stmt->line);
    std::string testResult = newTemp();
    emitLoopTest(testResult, startTemp, endTemp, stepTemp, indexTemp, stmt->line);
    emitIfFalse(testResult, endLabel, stmt->line);
    std::string valueTemp = newTemp();
    emitLoopValue(valueTemp, startTemp, endTemp, stepTemp, indexTemp, stmt->line);
    emitAssign(stmt->iter, valueTemp, stmt->line);

    loops.push_back({endLabel, continueLabel});
    emitBlock(stmt->body, "");
    loops.pop_back();

    emitLabel(continueLabel, stmt->line);
    std::string notAtEnd = newTemp();
    emitBinary(notAtEnd, valueTemp, "!=", endTemp, stmt->line);
    emitIfFalse(notAtEnd, endLabel, stmt->line);
    emitBinary(indexTemp, indexTemp, "+", "1", stmt->line);
    emitGoto(conditionLabel, stmt->line);
    emitLabel(endLabel, stmt->line);
}

}
