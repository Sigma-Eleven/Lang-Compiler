#include "interpreter.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <utility>

namespace lang
{

namespace
{
class ScopeGuard
{
public:
    explicit ScopeGuard(Env &env) : env_(env) {}

    ScopeGuard(const ScopeGuard &) = delete;
    ScopeGuard &operator=(const ScopeGuard &) = delete;

    ~ScopeGuard()
    {
        env_.popScope();
    }

private:
    Env &env_;
};

class ObjectContextGuard
{
public:
    explicit ObjectContextGuard(Env &env)
        : env_(env),
          previous_object_(std::move(env.current_object)),
          previous_fields_(std::move(env.declared_fields))
    {
        env_.current_object = json::object();
        env_.declared_fields.clear();
    }

    ObjectContextGuard(const ObjectContextGuard &) = delete;
    ObjectContextGuard &operator=(const ObjectContextGuard &) = delete;

    ~ObjectContextGuard()
    {
        env_.current_object = std::move(previous_object_);
        env_.declared_fields = std::move(previous_fields_);
    }

private:
    Env &env_;
    std::optional<json> previous_object_;
    std::unordered_set<std::string> previous_fields_;
};

constexpr std::uint64_t kMaxLoopIterations = 100000;
constexpr ll kMinSafeLoopInteger = -9007199254740992LL;
constexpr ll kMaxSafeLoopInteger = 9007199254740991LL;

struct LoopPlan
{
    bool floating = false;
    ll intStart = 0;
    ll intEnd = 0;
    ll intStep = 1;
    double start = 0.0;
    double end = 0.0;
    double step = 1.0;
};

[[noreturn]] void throwLoopError(const char *message)
{
    throw std::runtime_error(message);
}

void requireNumeric(const Value &value)
{
    if (value.type != Value::Type::NUM)
        throwLoopError("Loop parameters must be numeric");
    if (!std::isfinite(value.nval))
        throwLoopError("Loop parameters must be finite numbers");
}

ll requireSafeInteger(const Value &value)
{
    requireNumeric(value);
    if (!value.isInteger || value.ival < kMinSafeLoopInteger ||
        value.ival > kMaxSafeLoopInteger)
    {
        throwLoopError("Loop integer parameter is out of range");
    }
    return value.ival;
}

LoopPlan makeLoopPlan(const Value &startValue, const Value &endValue, const Value &stepValue)
{
    requireNumeric(startValue);
    requireNumeric(endValue);
    requireNumeric(stepValue);

    LoopPlan plan;
    if (startValue.isInteger && endValue.isInteger && stepValue.isInteger)
    {
        plan.intStart = requireSafeInteger(startValue);
        plan.intEnd = requireSafeInteger(endValue);
        plan.intStep = requireSafeInteger(stepValue);
        if (plan.intStep == 0)
            throwLoopError("Loop step must not be zero");
        return plan;
    }

    plan.floating = true;
    plan.start = startValue.nval;
    plan.end = endValue.nval;
    plan.step = stepValue.nval;
    if (plan.step == 0.0)
        throwLoopError("Loop step must not be zero");

    return plan;
}

double loopCandidate(const LoopPlan &plan, std::uint64_t index)
{
    double candidate = std::fma(static_cast<double>(index), plan.step, plan.start);
    if (!std::isfinite(candidate))
        throwLoopError("Loop iteration value is not finite");
    return candidate;
}

bool loopHasNext(const LoopPlan &plan, std::uint64_t index)
{
    double candidate = loopCandidate(plan, index);
    if (index > 0)
    {
        double previous = loopCandidate(plan, index - 1);
        if ((plan.step > 0.0 && candidate <= previous) ||
            (plan.step < 0.0 && candidate >= previous))
            throwLoopError("Loop iteration made no progress");
    }

    bool inside = plan.step > 0.0 ? candidate <= plan.end : candidate >= plan.end;

    if (inside && index >= kMaxLoopIterations)
        throwLoopError("Loop iteration limit exceeded");
    return inside;
}
}

void Interpreter::execStmt(Stmt *s)
{
    if (auto es = dynamic_cast<ExprStmt *>(s))
    {
        // Evaluate and ignore
        try
        {
            evalExpr(es->expr.get());
        }
        catch (const std::exception &ex)
        {
            throw std::runtime_error(std::string("Runtime error (line ") + std::to_string(es->line) + "): " + ex.what());
        }
        return;
    }
    
    if (auto as = dynamic_cast<AssignStmt *>(s))
    {
        Value v = evalExpr(as->expr.get());

        // Inside an object, fields take precedence over outer globals. Iteration
        // variables and other non-global stack entries still remain assignable.
        if (env.current_object.has_value())
        {
            for (int i = int(env.stack.size()) - 1; i >= 1; --i)
            {
                auto it = env.stack[i].find(as->name);
                if (it != env.stack[i].end())
                {
                    env.stack[i][as->name] = v;
                    return;
                }
            }
            env.current_object->operator[](as->name) = valueToJson(v);
            env.declared_fields.insert(as->name);
            return;
        }

        // Outside an object, assignment updates an existing variable or creates
        // a variable in the current scope.
        bool found = false;
        for (int i = int(env.stack.size()) - 1; i >= 0; --i)
        {
            auto it = env.stack[i].find(as->name);
            if (it != env.stack[i].end())
            {
                env.stack[i][as->name] = v;
                found = true;
                break;
            }
        }
        if (!found)
            env.setVar(as->name, v);
        return;
    }
    
    if (auto ds = dynamic_cast<DeclStmt *>(s))
    {
        Value v{};
        if (!ds->initBlock.empty())
        {
            // Create new scope for the initialization block
            env.pushScope();
            ScopeGuard scopeGuard(env);
            
            // Keep object context active so fields can be accessed in initialization blocks
            // This is required by SYNTAX.md specification
            
            // Execute statements in the block and track the last expression value
            Value lastExprValue{};
            bool hasLastExpr = false;
            std::string lastVar;
            
            for (size_t i = 0; i < ds->initBlock.size(); ++i)
            {
                auto& stmt = ds->initBlock[i];
                bool isLastStmt = (i == ds->initBlock.size() - 1);
                
                // Check if this is an expression statement (the last expression should be returned)
                if (auto exprStmt = dynamic_cast<ExprStmt*>(stmt.get()))
                {
                    lastExprValue = evalExpr(exprStmt->expr.get());
                    hasLastExpr = true;
                }
                // Special handling for if statements that can return values
                else if (isLastStmt)
                {
                    if (auto ifStmt = dynamic_cast<IfStmt*>(stmt.get()))
                    {
                        // For if statements as the last statement, we need to capture their return value
                        lastExprValue = execIfWithReturn(ifStmt);
                        hasLastExpr = true;
                    }
                    else
                    {
                        execStmt(stmt.get());
                        // Only a declaration that directly terminates the block
                        // participates in the existing declaration-value rule.
                        if (auto innerDecl = dynamic_cast<DeclStmt*>(stmt.get()))
                        {
                            lastVar = innerDecl->name;
                        }
                    }
                }
                else
                {
                    execStmt(stmt.get());
                }
            }
            
            // Get the final value: prefer last expression, then last declared variable
            Value blockResult{};
            bool hasResult = false;
            
            if (hasLastExpr)
            {
                blockResult = lastExprValue;
                hasResult = true;
            }
            else if (!lastVar.empty())
            {
                auto varValue = env.getVar(lastVar);
                if (varValue.has_value())
                {
                    blockResult = varValue.value();
                    hasResult = true;
                }
            }
            
            // Set the final value
            if (hasResult)
            {
                v = blockResult;
            }
            else
            {
                // No valid result, use default
                if (ds->type == "num")
                    v = Value::makeInt(0);
                else if (ds->type == "str")
                    v = Value::makeStr("");
                else if (ds->type == "bool")
                    v = Value::makeBool(false);
            }
        }
        else if (ds->init.has_value())
        {
            v = evalExpr(ds->init->get());
        }
        else
        {
            // Default values
            if (ds->type == "num")
                v = Value::makeInt(0);
            else if (ds->type == "str")
                v = Value::makeStr("");
            else if (ds->type == "bool")
                v = Value::makeBool(false);
        }
        
        // If inside object, write to object field, else to var
        if (env.current_object.has_value())
        {
            env.current_object->operator[](ds->name) = valueToJson(v);
            env.declared_fields.insert(ds->name);
        }
        else
        {
            env.setVar(ds->name, v);
        }
        return;
    }
    
    if (auto is = dynamic_cast<IfStmt *>(s))
    {
        Value cond = evalExpr(is->cond.get());
        if (cond.toBool())
        {
            execBlock(is->thenBody);
        }
        else
        {
            // Check elif conditions
            bool executed = false;
            for (auto &elif : is->elifs)
            {
                Value elifCond = evalExpr(elif.first.get());
                if (elifCond.toBool())
                {
                    execBlock(elif.second);
                    executed = true;
                    break;
                }
            }
            
            // Execute else block if no elif was executed
            if (!executed && !is->elseBody.empty())
            {
                execBlock(is->elseBody);
            }
        }
        return;
    }
    
    if (auto fs = dynamic_cast<ForStmt *>(s))
    {
        Value startValue = Value::makeInt(1);
        Value endValue = Value::makeInt(1);
        Value stepValue = Value::makeInt(1);

        if (fs->args.size() == 1)
        {
            endValue = evalExpr(fs->args[0].get());
        }
        else if (fs->args.size() == 2)
        {
            startValue = evalExpr(fs->args[0].get());
            endValue = evalExpr(fs->args[1].get());
        }
        else if (fs->args.size() == 3)
        {
            startValue = evalExpr(fs->args[0].get());
            endValue = evalExpr(fs->args[1].get());
            stepValue = evalExpr(fs->args[2].get());
        }

        LoopPlan plan = makeLoopPlan(startValue, endValue, stepValue);
        env.pushScope();
        ScopeGuard scopeGuard(env);

        std::uint64_t iterations = 0;
        if (!plan.floating)
        {
            ll it = plan.intStart;
            while ((plan.intStep > 0) ? (it <= plan.intEnd) : (it >= plan.intEnd))
            {
                if (iterations >= kMaxLoopIterations)
                    throwLoopError("Loop iteration limit exceeded");
                env.setVar(fs->iter, Value::makeInt(it));
                bool shouldBreak = false;
                try
                {
                    for (auto &st : fs->body)
                        execStmt(st.get());
                }
                catch (const BreakException&)
                {
                    shouldBreak = true;
                }
                catch (const ContinueException&)
                {
                }
                if (shouldBreak)
                    break;

                ++iterations;
                if ((plan.intStep > 0 && it > std::numeric_limits<ll>::max() - plan.intStep) ||
                    (plan.intStep < 0 && it < std::numeric_limits<ll>::min() - plan.intStep))
                {
                    break;
                }
                it += plan.intStep;
            }
        }
        else
        {
            std::uint64_t index = 0;
            while (loopHasNext(plan, index))
            {
                double value = loopCandidate(plan, index);
                env.setVar(fs->iter, Value::makeNum(value));
                bool shouldBreak = false;
                try
                {
                    for (auto &st : fs->body)
                        execStmt(st.get());
                }
                catch (const BreakException&)
                {
                    shouldBreak = true;
                }
                catch (const ContinueException&)
                {
                }
                if (shouldBreak)
                    break;
                if (value == plan.end)
                    break;
                ++iterations;
                ++index;
            }
        }
        return;
    }
    
    if (auto os = dynamic_cast<ObjStmt *>(s))
    {
        ObjectContextGuard objectContextGuard(env);
        env.current_object->operator[]("class") = os->className;
        env.declared_fields.insert("class");
        
        Value idv = evalExpr(os->idExpr.get());
        // ID as int if int, num if num, else string
        if (idv.type == Value::Type::NUM)
        {
            if (idv.isInteger)
            {
                env.current_object->operator[]("id") = idv.ival;
            }
            else
            {
                if (!std::isfinite(idv.nval))
                    throw std::runtime_error("Cannot serialize non-finite number");
                env.current_object->operator[]("id") = idv.nval;
            }
        }
        else
        {
            env.current_object->operator[]("id") = idv.toStr();
        }
        env.declared_fields.insert("id");
        
        // Execute body with object context and an exception-safe body scope.
        env.pushScope();
        ScopeGuard scopeGuard(env);
        for (auto &st : os->body)
        {
            execStmt(st.get());
        }
        
        // Push to output
        env.output.push_back(*env.current_object);
        return;
    }
    
    if (auto bs = dynamic_cast<BreakStmt *>(s))
    {
        // 执行break语句块中的语句
        for (const auto &stmt : bs->body)
        {
            execStmt(stmt.get());
        }
        throw BreakException();
    }
    
    if (auto cs = dynamic_cast<ContinueStmt *>(s))
    {
        // 执行continue语句块中的语句
        for (const auto &stmt : cs->body)
        {
            execStmt(stmt.get());
        }
        throw ContinueException();
    }
    
    throw std::runtime_error("Unknown statement node");
}

// Helper function to execute if statement and return its value
Value Interpreter::execIfWithReturn(IfStmt *is)
{
    Value cond = evalExpr(is->cond.get());
    if (cond.toBool())
    {
        return execBlockWithReturn(is->thenBody);
    }
    else
    {
        // Check elif conditions
        for (auto &elif : is->elifs)
        {
            Value elifCond = evalExpr(elif.first.get());
            if (elifCond.toBool())
            {
                return execBlockWithReturn(elif.second);
            }
        }
        
        // Execute else block if available
        if (!is->elseBody.empty())
        {
            return execBlockWithReturn(is->elseBody);
        }
    }
    
    // No matching condition, return default value
    return Value::makeInt(0);
}

// Helper function to execute block and return the last expression value
Value Interpreter::execBlockWithReturn(const std::vector<StmtPtr> &body)
{
    env.pushScope();
    ScopeGuard scopeGuard(env);
    
    Value lastValue = Value::makeInt(0);
    bool hasValue = false;
    
    for (size_t i = 0; i < body.size(); ++i)
    {
        auto& stmt = body[i];
        bool isLastStmt = (i == body.size() - 1);
        
        if (isLastStmt)
        {
            if (auto exprStmt = dynamic_cast<ExprStmt*>(stmt.get()))
            {
                // Last statement is an expression, return its value
                lastValue = evalExpr(exprStmt->expr.get());
                hasValue = true;
            }
            else if (auto ifStmt = dynamic_cast<IfStmt*>(stmt.get()))
            {
                lastValue = execIfWithReturn(ifStmt);
                hasValue = true;
            }
            else
            {
                execStmt(stmt.get());
            }
        }
        else
        {
            execStmt(stmt.get());
        }
    }
    
    return hasValue ? lastValue : Value::makeInt(0);
}

void Interpreter::execBlock(const std::vector<StmtPtr> &body)
{
    env.pushScope();
    ScopeGuard scopeGuard(env);
    for (auto &st : body)
        execStmt(st.get());
}

}
