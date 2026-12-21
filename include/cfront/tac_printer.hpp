#pragma once

#include "cfront/ir_verifier.hpp"

#include <string>

namespace cfront
{

class TacPrinter
{
public:
    std::string print(const VerifiedTacProgram &program) const;
};

} // namespace cfront
