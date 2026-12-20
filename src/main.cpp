#include "parser.h"
#include "interpreter.h"
#include "ast_printer.h"
#include "ir_generator.h"
#include "nlohmann/json.hpp"
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace lang
{

namespace
{
enum class Mode
{
    INTERPRET,
    TOKENS,
    AST,
    IR
};

struct Options
{
    Mode mode = Mode::INTERPRET;
    bool modeSpecified = false;
    bool pretty = false;
    bool help = false;
    std::string input;
    std::string output;
};

class ArgumentError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

void printUsage(std::ostream &out, const char *program)
{
    out << "Usage: " << program << " [options] <script.gen>\n\n"
        << "Execution modes (mutually exclusive):\n"
        << "  (default)       Parse and execute with the interpreter, then print JSON\n"
        << "  --tokens        Run lexical analysis and print the token stream\n"
        << "  --ast           Run lexical/syntax analysis and print the AST\n"
        << "  --emit-ir       Compile the AST to three-address code (TAC)\n\n"
        << "Options:\n"
        << "  -p, --pretty          Pretty-print JSON in interpreter mode\n"
        << "  -o, --output <file>   Write mode output to a file\n"
        << "      --output=<file>   Same as --output <file>\n"
        << "  -h, --help            Show this help message\n";
}

void selectMode(Options &options, Mode mode)
{
    if (options.modeSpecified)
        throw ArgumentError("execution modes --tokens, --ast and --emit-ir are mutually exclusive");
    options.mode = mode;
    options.modeSpecified = true;
}

Options parseArguments(int argc, char **argv)
{
    Options options;
    for (int i = 1; i < argc; ++i)
    {
        std::string arg = argv[i];
        if (arg == "-h" || arg == "--help")
        {
            options.help = true;
        }
        else if (arg == "--tokens")
        {
            selectMode(options, Mode::TOKENS);
        }
        else if (arg == "--ast")
        {
            selectMode(options, Mode::AST);
        }
        else if (arg == "--emit-ir")
        {
            selectMode(options, Mode::IR);
        }
        else if (arg == "--pretty" || arg == "-p")
        {
            options.pretty = true;
        }
        else if (arg == "--output" || arg == "-o")
        {
            if (i + 1 >= argc)
                throw ArgumentError(arg + " requires a file path");
            options.output = argv[++i];
            if (options.output.empty())
                throw ArgumentError(arg + " requires a non-empty file path");
        }
        else if (arg.rfind("--output=", 0) == 0)
        {
            options.output = arg.substr(9);
            if (options.output.empty())
                throw ArgumentError("--output requires a non-empty file path");
        }
        else if (!arg.empty() && arg[0] == '-')
        {
            throw ArgumentError("unknown option: " + arg);
        }
        else
        {
            if (!options.input.empty())
                throw ArgumentError("multiple input files were provided");
            options.input = arg;
        }
    }

    if (options.help)
        return options;
    if (options.input.empty())
        throw ArgumentError("missing input script file");
    if (options.mode != Mode::INTERPRET && options.pretty)
        throw ArgumentError("--pretty is only valid in interpreter mode");
    return options;
}

int writeResult(const std::string &text, const Options &options)
{
    if (options.output.empty())
    {
        std::cout << text;
        if (text.empty() || text.back() != '\n')
            std::cout << '\n';
        return 0;
    }

    std::ofstream output(options.output, std::ios::binary);
    if (!output)
    {
        std::cerr << "Error: cannot write to " << options.output << '\n';
        return 3;
    }
    output << text;
    if (text.empty() || text.back() != '\n')
        output << '\n';
    if (!output)
    {
        std::cerr << "Error: failed while writing to " << options.output << '\n';
        return 3;
    }
    std::cout << "Output saved to " << options.output << '\n';
    return 0;
}

std::string formatToken(const Token &token)
{
    std::ostringstream out;
    out << "LINE " << token.line << "  "
        << std::left << std::setw(13) << tokenKindName(token.kind) << "  "
        << nlohmann::json(token.text).dump();
    return out.str();
}

int runTokens(const std::string &source, const Options &options)
{
    std::ostringstream out;
    std::string lexicalError;
    Lexer lexer(source);
    while (true)
    {
        Token token = lexer.nextToken();
        out << formatToken(token) << '\n';
        if (token.kind == TokenKind::UNKNOWN)
        {
            lexicalError = "Lexical error (line " + std::to_string(token.line) + "): " +
                           (token.message.empty() ? "invalid token" : token.message);
            break;
        }
        if (token.kind == TokenKind::END)
            break;
    }

    if (!lexicalError.empty())
    {
        if (options.output.empty())
            std::cout << out.str();
        std::cerr << "Error: " << lexicalError << '\n';
        return 1;
    }
    return writeResult(out.str(), options);
}

int runAst(const std::string &source, const Options &options)
{
    Parser parser(source);
    auto program = parser.parseProgram();
    return writeResult(printAst(*program), options);
}

int runIr(const std::string &source, const Options &options)
{
    Parser parser(source);
    auto program = parser.parseProgram();
    IrGenerator generator;
    IrProgram ir = generator.generate(*program);
    return writeResult(ir.toString(), options);
}

int runInterpreter(const std::string &source, const Options &options)
{
    Parser parser(source);
    auto program = parser.parseProgram();
    Interpreter interpreter;
    interpreter.execute(program.get());
    return writeResult(interpreter.getOutput(options.pretty), options);
}
}
}

int main(int argc, char **argv)
{
    using namespace lang;

    Options options;
    try
    {
        options = parseArguments(argc, argv);
    }
    catch (const ArgumentError &ex)
    {
        std::cerr << "Argument error: " << ex.what() << "\n\n";
        printUsage(std::cerr, argv[0]);
        return 2;
    }

    if (options.help)
    {
        printUsage(std::cout, argv[0]);
        return 0;
    }

    std::ifstream input(options.input, std::ios::binary);
    if (!input)
    {
        std::cerr << "Cannot open " << options.input << '\n';
        return 2;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    if (input.bad())
    {
        std::cerr << "Failed while reading " << options.input << '\n';
        return 2;
    }
    std::string source = buffer.str();

    try
    {
        switch (options.mode)
        {
        case Mode::TOKENS:
            return runTokens(source, options);
        case Mode::AST:
            return runAst(source, options);
        case Mode::IR:
            return runIr(source, options);
        case Mode::INTERPRET:
            return runInterpreter(source, options);
        }
    }
    catch (const std::exception &ex)
    {
        std::cerr << "Error: " << ex.what() << '\n';
        return 1;
    }
    return 1;
}
