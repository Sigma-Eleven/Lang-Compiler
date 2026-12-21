#pragma once

#include "cfront/ast.hpp"
#include "cfront/diagnostic.hpp"

#include <memory>
#include <string>

namespace cfront
{

struct ParseResult
{
    std::unique_ptr<TranslationUnit> translationUnit;
    DiagnosticList diagnostics;

    bool hasErrors() const noexcept;
};

class Parser
{
public:
    explicit Parser(std::string source);

    ParseResult parse() const;

private:
    std::string source_;
};

}
