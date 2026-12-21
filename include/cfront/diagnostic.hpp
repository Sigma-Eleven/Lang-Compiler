#pragma once

#include "cfront/source_location.hpp"

#include <string>
#include <vector>

namespace cfront
{

enum class DiagnosticSeverity
{
    Error,
    Warning,
    Note
};

const char *diagnosticSeverityName(DiagnosticSeverity severity) noexcept;

struct Diagnostic
{
    std::string code;
    std::string message;
    SourceSpan span;
    DiagnosticSeverity severity = DiagnosticSeverity::Error;
};

using DiagnosticList = std::vector<Diagnostic>;

}
