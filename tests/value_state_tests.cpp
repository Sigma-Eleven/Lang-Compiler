#include "interpreter.h"

#include <iostream>
#include <limits>
#include <string>
#include <utility>

namespace
{
using lang::Value;

bool expect(bool condition, const std::string &label)
{
    if (!condition)
        std::cerr << "FAIL value state: " << label << '\n';
    return condition;
}

bool expectState(const Value &value, const std::string &label,
                 Value::Type type, lang::ll ival, double nval,
                 bool isInteger, const std::string &sval, bool bval)
{
    bool ok = true;
    ok &= expect(value.type == type, label + ".type");
    ok &= expect(value.ival == ival, label + ".ival");
    ok &= expect(value.nval == nval, label + ".nval");
    ok &= expect(value.isInteger == isInteger, label + ".isInteger");
    ok &= expect(value.sval == sval, label + ".sval");
    ok &= expect(value.bval == bval, label + ".bval");
    return ok;
}
}

int main()
{
    bool ok = true;
    const Value defaultValue{};
    ok &= expectState(defaultValue, "default", Value::Type::NUM,
                      0, 0.0, false, "", false);

    const lang::ll minimum = std::numeric_limits<lang::ll>::min();
    const lang::ll maximum = std::numeric_limits<lang::ll>::max();
    const Value integerMin = Value::makeInt(minimum);
    const Value integerMax = Value::makeInt(maximum);
    const Value number = Value::makeNum(1.5);
    const Value text = Value::makeStr("value");
    const Value boolean = Value::makeBool(true);

    ok &= expectState(integerMin, "makeInt(min)", Value::Type::NUM,
                      minimum, static_cast<double>(minimum), true, "", false);
    ok &= expectState(integerMax, "makeInt(max)", Value::Type::NUM,
                      maximum, static_cast<double>(maximum), true, "", false);
    ok &= expectState(number, "makeNum", Value::Type::NUM,
                      0, 1.5, false, "", false);
    ok &= expectState(text, "makeStr", Value::Type::STR,
                      0, 0.0, false, "value", false);
    ok &= expectState(boolean, "makeBool", Value::Type::BOOL,
                      0, 0.0, false, "", true);

    const Value copied(integerMin);
    ok &= expectState(copied, "copy constructor", Value::Type::NUM,
                      minimum, static_cast<double>(minimum), true, "", false);
    Value copyAssigned{};
    copyAssigned = text;
    ok &= expectState(copyAssigned, "copy assignment", Value::Type::STR,
                      0, 0.0, false, "value", false);

    Value moveSource = Value::makeStr("moved");
    const Value moved(std::move(moveSource));
    ok &= expectState(moved, "move constructor", Value::Type::STR,
                      0, 0.0, false, "moved", false);
    Value moveTarget = Value::makeBool(false);
    Value moveAssignedSource = Value::makeNum(2.25);
    moveTarget = std::move(moveAssignedSource);
    ok &= expectState(moveTarget, "move assignment", Value::Type::NUM,
                      0, 2.25, false, "", false);

    return ok ? 0 : 1;
}
