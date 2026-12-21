#pragma once

#include "cfront/diagnostic.hpp"
#include "cfront/token.hpp"

#include <string>
#include <vector>

namespace cfront
{

struct LexResult
{
    std::vector<Token> tokens;
    DiagnosticList diagnostics;

    bool hasErrors() const noexcept
    {
        for (const Diagnostic &diagnostic : diagnostics)
        {
            if (diagnostic.severity == DiagnosticSeverity::Error)
                return true;
        }
        return false;
    }
};

class Lexer
{
public:
    explicit Lexer(std::string source);

    LexResult tokenize() const;

private:
    std::string source_;
};

}
