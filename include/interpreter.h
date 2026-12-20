#pragma once

#include "ast.h"
#include "nlohmann/json.hpp"
#include <unordered_map>
#include <unordered_set>
#include <optional>
#include <vector>

namespace lang
{

using json = nlohmann::json;

// Loop control exceptions
struct BreakException : std::exception
{
    const char *what() const noexcept override { return "break used outside a for loop"; }
};
struct ContinueException : std::exception
{
    const char *what() const noexcept override { return "continue used outside a for loop"; }
};

// Value type for runtime values
struct Value
{
    enum class Type
    {
        NUM,
        STR,
        BOOL
    } type = Type::NUM;
    
    ll ival = 0;          // Exact signed 64-bit value when isInteger is true
    double nval = 0.0;    // Numeric value converted to binary64
    bool isInteger = false;
    std::string sval;
    bool bval = false;
    
    static Value makeInt(ll i);
    static Value makeNum(double n);
    static Value makeStr(std::string s);
    static Value makeBool(bool b);
    
    std::string toStr() const;
    double toNum() const;
    ll toInt() const;
    bool toBool() const;
    bool isInt() const; // Check if this numeric value should be treated as integer
};

json valueToJson(const Value &v);

// Runtime environment
struct Env
{
    // Variable stack
    std::vector<std::unordered_map<std::string, Value>> stack;
    // Current object being built (if any)
    std::optional<json> current_object;
    // Set of declared object fields
    std::unordered_set<std::string> declared_fields;
    // Output array
    json output = json::array();
    
    void pushScope();
    void popScope();
    void setVar(const std::string &k, const Value &v);
    std::optional<Value> getVar(const std::string &k);
};

// Interpreter class
class Interpreter
{
private:
    Env env;
    
    // Expression evaluation
    Value evalExpr(Expr *e);
    Value evalLiteral(LiteralExpr *lit);
    Value evalIdent(IdentExpr *id);
    Value evalUnary(UnaryExpr *u);
    Value evalBinary(BinaryExpr *b);
    Value evalCall(CallExpr *c);
    Value evalAccess(AccessExpr *a);
    
    // Statement execution
    void execStmt(Stmt *s);
    void execBlock(const std::vector<StmtPtr> &body);
    
    // Helper functions for return values
    Value execIfWithReturn(IfStmt *is);
    Value execBlockWithReturn(const std::vector<StmtPtr> &body);
    
public:
    Interpreter() = default;
    
    void execute(Program *program);
    std::string getOutput(bool pretty = false) const;
};

}
