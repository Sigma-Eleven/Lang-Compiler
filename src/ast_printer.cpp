#include "ast_printer.h"
#include <iomanip>
#include <sstream>
#include <utility>

namespace lang
{

namespace
{
std::string escapeText(const std::string &text)
{
    std::ostringstream oss;
    oss << '"';
    for (unsigned char c : text)
    {
        switch (c)
        {
        case '\\': oss << "\\\\"; break;
        case '"': oss << "\\\""; break;
        case '\n': oss << "\\n"; break;
        case '\r': oss << "\\r"; break;
        case '\t': oss << "\\t"; break;
        default:
            if (c < 0x20)
                oss << "\\x" << std::hex << std::uppercase << std::setw(2)
                    << std::setfill('0') << static_cast<int>(c) << std::dec;
            else
                oss << static_cast<char>(c);
            break;
        }
    }
    oss << '"';
    return oss.str();
}

class AstPrinter
{
public:
    std::string run(const Program &program)
    {
        out.str("");
        out.clear();
        line("Program");
        block(program.stmts);
        return out.str();
    }

private:
    std::ostringstream out;
    int depth = 0;

    void indent()
    {
        out << std::string(static_cast<size_t>(depth) * 2, ' ');
    }

    void line(const std::string &text)
    {
        indent();
        out << text << '\n';
    }

    void label(const std::string &text)
    {
        line(text + ":");
        depth++;
    }

    void endLabel()
    {
        depth--;
    }

    void block(const std::vector<StmtPtr> &stmts)
    {
        depth++;
        for (const auto &stmt : stmts)
            stmtNode(stmt.get());
        depth--;
    }

    void stmtNode(const Stmt *stmt)
    {
        if (auto s = dynamic_cast<const ExprStmt *>(stmt))
        {
            line("ExprStmt line=" + std::to_string(s->line));
            exprNode(s->expr.get());
            return;
        }
        if (auto s = dynamic_cast<const AssignStmt *>(stmt))
        {
            line("AssignStmt name=" + s->name + " line=" + std::to_string(s->line));
            exprNode(s->expr.get());
            return;
        }
        if (auto s = dynamic_cast<const DeclStmt *>(stmt))
        {
            line("DeclStmt type=" + s->type + " name=" + s->name +
                 " line=" + std::to_string(s->line));
            if (s->init.has_value())
            {
                label("Init");
                exprNode(s->init->get());
                endLabel();
            }
            else if (!s->initBlock.empty())
            {
                label("InitBlock");
                block(s->initBlock);
                endLabel();
            }
            else
            {
                line("DefaultInit");
            }
            return;
        }
        if (auto s = dynamic_cast<const IfStmt *>(stmt))
        {
            line("IfStmt line=" + std::to_string(s->line));
            label("Condition");
            exprNode(s->cond.get());
            endLabel();
            label("Then");
            block(s->thenBody);
            endLabel();
            for (size_t i = 0; i < s->elifs.size(); ++i)
            {
                label("Elif #" + std::to_string(i + 1));
                label("Condition");
                exprNode(s->elifs[i].first.get());
                endLabel();
                label("Body");
                block(s->elifs[i].second);
                endLabel();
                endLabel();
            }
            if (!s->elseBody.empty())
            {
                label("Else");
                block(s->elseBody);
                endLabel();
            }
            return;
        }
        if (auto s = dynamic_cast<const ForStmt *>(stmt))
        {
            line("ForStmt iterator=" + s->iter + " line=" + std::to_string(s->line));
            for (size_t i = 0; i < s->args.size(); ++i)
            {
                label("Arg #" + std::to_string(i + 1));
                exprNode(s->args[i].get());
                endLabel();
            }
            label("Body");
            block(s->body);
            endLabel();
            return;
        }
        if (auto s = dynamic_cast<const ObjStmt *>(stmt))
        {
            line("ObjStmt class=" + escapeText(s->className) +
                 " line=" + std::to_string(s->line));
            label("Id");
            exprNode(s->idExpr.get());
            endLabel();
            label("Body");
            block(s->body);
            endLabel();
            return;
        }
        if (auto s = dynamic_cast<const BreakStmt *>(stmt))
        {
            line("BreakStmt line=" + std::to_string(s->line));
            if (!s->body.empty())
            {
                label("Body");
                block(s->body);
                endLabel();
            }
            return;
        }
        if (auto s = dynamic_cast<const ContinueStmt *>(stmt))
        {
            line("ContinueStmt line=" + std::to_string(s->line));
            if (!s->body.empty())
            {
                label("Body");
                block(s->body);
                endLabel();
            }
            return;
        }
        line("UnknownStmt line=" + std::to_string(stmt == nullptr ? 0 : stmt->line));
    }

    void exprNode(const Expr *expr)
    {
        if (expr == nullptr)
        {
            line("NullExpr");
            return;
        }
        if (auto e = dynamic_cast<const LiteralExpr *>(expr))
        {
            switch (e->kind)
            {
            case LiteralExpr::Kind::INTEGER:
                line("LiteralExpr kind=INTEGER value=" + std::to_string(e->ival) +
                     " line=" + std::to_string(e->line));
                break;
            case LiteralExpr::Kind::FLOAT:
            {
                std::ostringstream value;
                value << std::setprecision(17) << e->dval;
                line("LiteralExpr kind=FLOAT value=" + value.str() +
                     " line=" + std::to_string(e->line));
                break;
            }
            case LiteralExpr::Kind::STRING:
                line("LiteralExpr kind=STRING value=" + escapeText(e->sval) +
                     " line=" + std::to_string(e->line));
                break;
            case LiteralExpr::Kind::BOOL:
                line("LiteralExpr kind=BOOL value=" +
                     std::string(e->bval ? "true" : "false") +
                     " line=" + std::to_string(e->line));
                break;
            }
            return;
        }
        if (auto e = dynamic_cast<const IdentExpr *>(expr))
        {
            line("IdentExpr name=" + e->name + " line=" + std::to_string(e->line));
            return;
        }
        if (auto e = dynamic_cast<const UnaryExpr *>(expr))
        {
            line("UnaryExpr op=" + e->op + " line=" + std::to_string(e->line));
            exprNode(e->rhs.get());
            return;
        }
        if (auto e = dynamic_cast<const BinaryExpr *>(expr))
        {
            line("BinaryExpr op=" + e->op + " line=" + std::to_string(e->line));
            exprNode(e->lhs.get());
            exprNode(e->rhs.get());
            return;
        }
        if (auto e = dynamic_cast<const CallExpr *>(expr))
        {
            line("CallExpr line=" + std::to_string(e->line));
            label("Callee");
            exprNode(e->callee.get());
            endLabel();
            for (size_t i = 0; i < e->args.size(); ++i)
            {
                label("Arg #" + std::to_string(i + 1));
                exprNode(e->args[i].get());
                endLabel();
            }
            return;
        }
        if (auto e = dynamic_cast<const AccessExpr *>(expr))
        {
            line("AccessExpr member=" + e->member + " line=" + std::to_string(e->line));
            exprNode(e->target.get());
            return;
        }
        line("UnknownExpr line=" + std::to_string(expr->line));
    }
};
}

std::string printAst(const Program &program)
{
    AstPrinter printer;
    return printer.run(program);
}

}
