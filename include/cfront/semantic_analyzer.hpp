#pragma once

#include "cfront/ast.hpp"
#include "cfront/diagnostic.hpp"
#include "cfront/semantic_model.hpp"

#include <memory>

namespace cfront
{

struct SemanticResult
{
    bool success = false;
    DiagnosticList diagnostics;
    std::unique_ptr<SemanticModel> model;

    bool hasErrors() const noexcept;
};

class SemanticAnalyzer
{
public:
    SemanticResult analyze(const TranslationUnit &unit) const;
};

}
