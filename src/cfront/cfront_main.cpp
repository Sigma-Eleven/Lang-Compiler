#include "cfront/ir_verifier.hpp"
#include "cfront/lexer.hpp"
#include "cfront/parser.hpp"
#include "cfront/semantic_analyzer.hpp"
#include "cfront/tac_generator.hpp"
#include "cfront/tac_printer.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

namespace
{

using namespace cfront;

class ArgumentError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

struct Options
{
    bool help = false;
    std::string input;
    std::optional<std::string> output;
};

void printUsage(std::ostream &out)
{
    out << "cfront - TAC compiler for the CFront C subset\n\n"
        << "Usage:\n"
        << "  cfront <input.c>\n"
        << "  cfront <input.c> -o <output.tac>\n"
        << "  cfront --help\n\n"
        << "Options:\n"
        << "  -o, --output <file>   Write canonical TAC to a file\n"
        << "      --output=<file>   Same as --output <file>\n"
        << "  -h, --help            Show this help message\n\n"
        << "Output:\n"
        << "  TAC is written to standard output unless -o is specified.\n"
        << "  Diagnostics are written to standard error.\n\n"
        << "Supported C subset:\n"
        << "  int, float, char and void; globals; functions and parameters;\n"
        << "  local declarations; expressions, casts and calls; if/else;\n"
        << "  while, do-while and for; break, continue and return;\n"
        << "  short-circuit && and ||.\n\n"
        << "Not supported:\n"
        << "  Full ISO C, preprocessor/includes, pointers, arrays, structs,\n"
        << "  unions, enums, strings, standard library linking, machine code,\n"
        << "  TAC execution, and optimization.\n\n"
        << "Exit status:\n"
        << "  0  Success or --help\n"
        << "  1  Lexical, syntax, semantic, TAC generation, or verification error\n"
        << "  2  Invalid arguments, input read error, or aliased input/output path\n"
        << "  3  Output write error\n";
}

void setOutput(Options &options, const std::string &path)
{
    if (options.output)
        throw ArgumentError("output path was specified more than once");
    if (path.empty())
        throw ArgumentError("output path must not be empty");
    options.output = path;
}

Options parseArguments(int argc, char **argv)
{
    Options options;
    bool optionsEnded = false;
    for (int index = 1; index < argc; ++index)
    {
        const std::string argument = argv[index];
        if (!optionsEnded && argument == "--")
        {
            optionsEnded = true;
            continue;
        }
        if (!optionsEnded &&
            (argument == "-h" || argument == "--help"))
        {
            options.help = true;
            continue;
        }
        if (!optionsEnded &&
            (argument == "-o" || argument == "--output"))
        {
            if (index + 1 >= argc)
                throw ArgumentError(argument + " requires a file path");
            setOutput(options, argv[++index]);
            continue;
        }
        if (!optionsEnded &&
            argument.rfind("--output=", 0) == 0)
        {
            setOutput(options, argument.substr(9));
            continue;
        }
        if (!optionsEnded &&
            !argument.empty() && argument[0] == '-')
        {
            throw ArgumentError("unknown option: " + argument);
        }
        if (!options.input.empty())
            throw ArgumentError("multiple input files were provided");
        options.input = argument;
    }

    if (options.help)
        return options;
    if (options.input.empty())
        throw ArgumentError("missing input source file");
    return options;
}

std::filesystem::path normalizedAbsolute(
    const std::string &path)
{
    std::error_code error;
    std::filesystem::path absolute =
        std::filesystem::absolute(
            std::filesystem::path(path), error);
    if (error)
        return std::filesystem::path(path).lexically_normal();
    return absolute.lexically_normal();
}

bool pathsAlias(
    const std::string &input, const std::string &output)
{
    if (normalizedAbsolute(input) ==
        normalizedAbsolute(output))
        return true;

    std::error_code error;
    const bool outputExists =
        std::filesystem::exists(output, error);
    if (error || !outputExists)
        return false;
    error.clear();
    const bool equivalent =
        std::filesystem::equivalent(input, output, error);
    return !error && equivalent;
}

bool hasErrors(const DiagnosticList &diagnostics)
{
    for (const Diagnostic &diagnostic : diagnostics)
    {
        if (diagnostic.severity == DiagnosticSeverity::Error)
            return true;
    }
    return false;
}

void printDiagnostics(
    const std::string &inputFile,
    const DiagnosticList &diagnostics, std::ostream &out)
{
    for (const Diagnostic &diagnostic : diagnostics)
    {
        out << inputFile << ':'
            << diagnostic.span.start.line << ':'
            << diagnostic.span.start.column << ": "
            << diagnosticSeverityName(diagnostic.severity)
            << '[' << diagnostic.code << "]: "
            << diagnostic.message << '\n';
    }
}

bool readSourceFile(
    const std::string &path, std::string &source)
{
    std::ifstream input(path, std::ios::binary);
    if (!input)
    {
        std::cerr << "cfront: error: cannot open input file '"
                  << path << "'\n";
        return false;
    }

    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (input.bad())
    {
        std::cerr << "cfront: error: failed while reading input file '"
                  << path << "'\n";
        return false;
    }
    source = buffer.str();
    return true;
}

int compileSource(
    const std::string &inputFile,
    const std::string &source,
    std::string &tac)
{
    Lexer lexer(source);
    LexResult lexed = lexer.tokenize();
    printDiagnostics(inputFile, lexed.diagnostics, std::cerr);
    if (lexed.hasErrors())
        return 1;

    Parser parser(source);
    ParseResult parsed = parser.parse();
    printDiagnostics(inputFile, parsed.diagnostics, std::cerr);
    if (parsed.hasErrors() || !parsed.translationUnit)
    {
        if (!parsed.hasErrors())
        {
            std::cerr << "cfront: error: parser returned no translation unit\n";
        }
        return 1;
    }

    SemanticAnalyzer analyzer;
    SemanticResult semantic =
        analyzer.analyze(*parsed.translationUnit);
    printDiagnostics(inputFile, semantic.diagnostics, std::cerr);
    if (!semantic.success || semantic.hasErrors() || !semantic.model)
    {
        if (!semantic.hasErrors())
        {
            std::cerr << "cfront: error: semantic analysis failed without diagnostics\n";
        }
        return 1;
    }

    TacGenerator generator;
    TacGenerationResult generated = generator.generate(
        *parsed.translationUnit, *semantic.model);
    printDiagnostics(inputFile, generated.diagnostics(), std::cerr);
    if (!generated.succeeded() || generated.program() == nullptr)
    {
        if (generated.diagnostics().empty())
        {
            std::cerr << "cfront: error: TAC generation failed without diagnostics\n";
        }
        return 1;
    }

    IrVerifier verifier;
    IrVerificationResult verification =
        verifier.verify(*generated.program());
    printDiagnostics(
        inputFile, verification.diagnostics(), std::cerr);
    if (!verification.succeeded() ||
        verification.verifiedProgram() == nullptr)
    {
        if (verification.diagnostics().empty())
        {
            std::cerr << "cfront: error: IR verification failed without diagnostics\n";
        }
        return 1;
    }

    TacPrinter printer;
    tac = printer.print(*verification.verifiedProgram());
    return 0;
}

int writeOutput(
    const std::string &text,
    const std::optional<std::string> &outputPath)
{
    if (!outputPath)
    {
        std::cout.write(
            text.data(),
            static_cast<std::streamsize>(text.size()));
        std::cout.flush();
        if (!std::cout)
        {
            std::cerr << "cfront: error: failed to write standard output\n";
            return 3;
        }
        return 0;
    }

    std::ofstream output(
        *outputPath,
        std::ios::binary | std::ios::trunc);
    if (!output)
    {
        std::cerr << "cfront: error: cannot write output file '"
                  << *outputPath << "'\n";
        return 3;
    }
    output.write(
        text.data(),
        static_cast<std::streamsize>(text.size()));
    output.flush();
    if (!output)
    {
        std::cerr << "cfront: error: failed while writing output file '"
                  << *outputPath << "'\n";
        return 3;
    }
    output.close();
    if (output.fail())
    {
        std::cerr << "cfront: error: failed to close output file '"
                  << *outputPath << "'\n";
        return 3;
    }
    return 0;
}

} // namespace

int main(int argc, char **argv)
{
#ifdef _WIN32
    (void)_setmode(_fileno(stdout), _O_BINARY);
#endif

    Options options;
    try
    {
        options = parseArguments(argc, argv);
    }
    catch (const ArgumentError &error)
    {
        std::cerr << "cfront: error: " << error.what()
                  << "\n\n";
        printUsage(std::cerr);
        return 2;
    }

    if (options.help)
    {
        printUsage(std::cout);
        return 0;
    }

    if (options.output &&
        pathsAlias(options.input, *options.output))
    {
        std::cerr << "cfront: error: input and output paths refer "
                     "to the same file\n";
        return 2;
    }

    std::string source;
    if (!readSourceFile(options.input, source))
        return 2;

    std::string tac;
    const int compileStatus =
        compileSource(options.input, source, tac);
    if (compileStatus != 0)
        return compileStatus;
    return writeOutput(tac, options.output);
}
