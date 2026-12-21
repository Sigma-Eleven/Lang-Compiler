#include "cfront/lexer.hpp"

#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>

namespace cfront
{

namespace
{

constexpr std::uint64_t kMaxIntegerLiteralMagnitude =
    std::uint64_t{1} << 63;

struct Utf8Decoded
{
    bool valid = false;
    std::uint32_t codePoint = 0;
    std::size_t length = 1;
};

bool isAsciiDigit(int value)
{
    return value >= '0' && value <= '9';
}

bool isAsciiAlpha(int value)
{
    return (value >= 'a' && value <= 'z') ||
           (value >= 'A' && value <= 'Z');
}

bool isIdentifierStart(int value)
{
    return isAsciiAlpha(value) || value == '_';
}

bool isIdentifierContinue(int value)
{
    return isIdentifierStart(value) || isAsciiDigit(value);
}

bool isOctalDigit(int value)
{
    return value >= '0' && value <= '7';
}

int hexDigitValue(int value)
{
    if (value >= '0' && value <= '9')
        return value - '0';
    if (value >= 'a' && value <= 'f')
        return value - 'a' + 10;
    if (value >= 'A' && value <= 'F')
        return value - 'A' + 10;
    return -1;
}

bool isContinuation(int value)
{
    return value >= 0x80 && value <= 0xBF;
}

Utf8Decoded decodeUtf8At(const std::string &source, std::size_t offset)
{
    if (offset >= source.size())
        return {};

    const int b0 = static_cast<unsigned char>(source[offset]);
    if (b0 <= 0x7F)
        return {true, static_cast<std::uint32_t>(b0), 1};

    auto byteAt = [&](std::size_t index) -> int
    {
        if (offset + index >= source.size())
            return -1;
        return static_cast<unsigned char>(source[offset + index]);
    };

    if (b0 >= 0xC2 && b0 <= 0xDF)
    {
        const int b1 = byteAt(1);
        if (!isContinuation(b1))
            return {};
        const std::uint32_t cp =
            (static_cast<std::uint32_t>(b0 & 0x1F) << 6) |
            static_cast<std::uint32_t>(b1 & 0x3F);
        return {true, cp, 2};
    }

    if (b0 >= 0xE0 && b0 <= 0xEF)
    {
        const int b1 = byteAt(1);
        const int b2 = byteAt(2);
        if (!isContinuation(b2))
            return {};

        bool validSecond = isContinuation(b1);
        if (b0 == 0xE0)
            validSecond = b1 >= 0xA0 && b1 <= 0xBF;
        else if (b0 == 0xED)
            validSecond = b1 >= 0x80 && b1 <= 0x9F;
        if (!validSecond)
            return {};

        const std::uint32_t cp =
            (static_cast<std::uint32_t>(b0 & 0x0F) << 12) |
            (static_cast<std::uint32_t>(b1 & 0x3F) << 6) |
            static_cast<std::uint32_t>(b2 & 0x3F);
        return {true, cp, 3};
    }

    if (b0 >= 0xF0 && b0 <= 0xF4)
    {
        const int b1 = byteAt(1);
        const int b2 = byteAt(2);
        const int b3 = byteAt(3);
        if (!isContinuation(b2) || !isContinuation(b3))
            return {};

        bool validSecond = isContinuation(b1);
        if (b0 == 0xF0)
            validSecond = b1 >= 0x90 && b1 <= 0xBF;
        else if (b0 == 0xF4)
            validSecond = b1 >= 0x80 && b1 <= 0x8F;
        if (!validSecond)
            return {};

        const std::uint32_t cp =
            (static_cast<std::uint32_t>(b0 & 0x07) << 18) |
            (static_cast<std::uint32_t>(b1 & 0x3F) << 12) |
            (static_cast<std::uint32_t>(b2 & 0x3F) << 6) |
            static_cast<std::uint32_t>(b3 & 0x3F);
        return {true, cp, 4};
    }

    return {};
}

TokenKind keywordKind(const std::string &text)
{
    static const std::unordered_map<std::string, TokenKind> keywords{
        {"int", TokenKind::KW_INT},
        {"float", TokenKind::KW_FLOAT},
        {"char", TokenKind::KW_CHAR},
        {"void", TokenKind::KW_VOID},
        {"if", TokenKind::KW_IF},
        {"else", TokenKind::KW_ELSE},
        {"while", TokenKind::KW_WHILE},
        {"do", TokenKind::KW_DO},
        {"for", TokenKind::KW_FOR},
        {"break", TokenKind::KW_BREAK},
        {"continue", TokenKind::KW_CONTINUE},
        {"return", TokenKind::KW_RETURN}
    };

    const auto it = keywords.find(text);
    return it == keywords.end() ? TokenKind::IDENTIFIER : it->second;
}

std::string invalidCharacterMessage(unsigned char value)
{
    std::ostringstream out;
    out << "invalid character ";
    if (value >= 0x20 && value <= 0x7E)
        out << "'" << static_cast<char>(value) << "'";
    else
        out << "0x" << std::uppercase << std::hex << std::setw(2)
            << std::setfill('0') << static_cast<unsigned int>(value);
    return out.str();
}

class LexerImpl
{
public:
    LexerImpl(const std::string &source, DiagnosticList &diagnostics)
        : source_(source), diagnostics_(diagnostics)
    {
    }

    std::vector<Token> run()
    {
        while (true)
        {
            skipTrivia();
            if (atEnd())
            {
                SourcePosition eof = position();
                Token token;
                token.kind = TokenKind::END_OF_FILE;
                token.span = {eof, eof};
                tokens_.push_back(std::move(token));
                break;
            }

            const int current = peek();
            if (isIdentifierStart(current))
            {
                scanIdentifier();
            }
            else if (isAsciiDigit(current) ||
                     (current == '.' &&
                      (isAsciiDigit(peek(1)) ||
                       peek(1) == 'e' || peek(1) == 'E')))
            {
                scanNumber();
            }
            else if (current == '\'')
            {
                scanCharacterLiteral();
            }
            else if (current == '"')
            {
                scanUnsupportedString();
            }
            else
            {
                scanPunctuationOrInvalid();
            }
        }
        return std::move(tokens_);
    }

private:
    const std::string &source_;
    DiagnosticList &diagnostics_;
    std::vector<Token> tokens_;
    std::size_t offset_ = 0;
    std::size_t line_ = 1;
    std::size_t column_ = 1;

    bool atEnd() const
    {
        return offset_ >= source_.size();
    }

    int peek(std::size_t ahead = 0) const
    {
        const std::size_t index = offset_ + ahead;
        if (index >= source_.size())
            return -1;
        return static_cast<unsigned char>(source_[index]);
    }

    SourcePosition position() const
    {
        return {offset_, line_, column_};
    }

    unsigned char takeAscii()
    {
        const unsigned char value = static_cast<unsigned char>(source_[offset_]);
        if (value == '\r')
        {
            ++offset_;
            if (offset_ < source_.size() && source_[offset_] == '\n')
                ++offset_;
            ++line_;
            column_ = 1;
        }
        else if (value == '\n')
        {
            ++offset_;
            ++line_;
            column_ = 1;
        }
        else
        {
            ++offset_;
            ++column_;
        }
        return value;
    }

    void consumeInvalidByte()
    {
        ++offset_;
        ++column_;
    }

    void advanceDecoded(const Utf8Decoded &decoded)
    {
        if (!decoded.valid)
        {
            consumeInvalidByte();
            return;
        }
        if (decoded.length == 1)
        {
            (void)takeAscii();
            return;
        }
        offset_ += decoded.length;
        ++column_;
    }

    void emitDiagnostic(const char *code, std::string message,
                        SourcePosition start, SourcePosition end,
                        DiagnosticSeverity severity = DiagnosticSeverity::Error)
    {
        diagnosticListPush(code, std::move(message), {start, end}, severity);
    }

    void diagnosticListPush(const char *code, std::string message,
                            SourceSpan span, DiagnosticSeverity severity)
    {
        diagnostics_.push_back({code, std::move(message), span, severity});
    }

    void emitInvalidUtf8()
    {
        const SourcePosition start = position();
        consumeInvalidByte();
        emitDiagnostic("E_LEX_INVALID_UTF8", "invalid UTF-8 byte sequence",
                       start, position());
    }

    void emitInvalidNul(const char *message = "raw NUL byte is not allowed")
    {
        const SourcePosition start = position();
        consumeInvalidByte();
        emitDiagnostic("E_LEX_INVALID_CHAR", message, start, position());
    }

    void pushToken(TokenKind kind, SourcePosition start,
                   LiteralValue literalValue = std::monostate{})
    {
        const SourcePosition end = position();
        Token token;
        token.kind = kind;
        token.lexeme =
            source_.substr(start.byteOffset, end.byteOffset - start.byteOffset);
        token.literalValue = std::move(literalValue);
        token.span = {start, end};
        tokens_.push_back(std::move(token));
    }

    void skipTrivia()
    {
        while (!atEnd())
        {
            const int current = peek();
            if (current == ' ' || current == '\t' || current == '\r' ||
                current == '\n' || current == '\v' || current == '\f')
            {
                (void)takeAscii();
                continue;
            }
            if (current == '/' && peek(1) == '/')
            {
                skipLineComment();
                continue;
            }
            if (current == '/' && peek(1) == '*')
            {
                skipBlockComment();
                continue;
            }
            break;
        }
    }

    void skipLineComment()
    {
        (void)takeAscii();
        (void)takeAscii();
        while (!atEnd())
        {
            const int current = peek();
            if (current == '\r' || current == '\n')
                break;
            if (current == 0)
            {
                emitInvalidNul();
                continue;
            }
            if (current < 0x80)
            {
                (void)takeAscii();
                continue;
            }
            const Utf8Decoded decoded = decodeUtf8At(source_, offset_);
            if (!decoded.valid)
            {
                emitInvalidUtf8();
                continue;
            }
            advanceDecoded(decoded);
        }
    }

    void skipBlockComment()
    {
        const SourcePosition start = position();
        (void)takeAscii();
        (void)takeAscii();
        while (!atEnd())
        {
            const int current = peek();
            if (current == '*' && peek(1) == '/')
            {
                (void)takeAscii();
                (void)takeAscii();
                return;
            }
            if (current == 0)
            {
                emitInvalidNul();
                continue;
            }
            if (current < 0x80)
            {
                (void)takeAscii();
                continue;
            }
            const Utf8Decoded decoded = decodeUtf8At(source_, offset_);
            if (!decoded.valid)
            {
                emitInvalidUtf8();
                continue;
            }
            advanceDecoded(decoded);
        }
        emitDiagnostic("E_LEX_UNTERMINATED_COMMENT",
                       "unterminated block comment", start, position());
    }

    void scanIdentifier()
    {
        const SourcePosition start = position();
        while (isIdentifierContinue(peek()))
            (void)takeAscii();

        const std::size_t length = offset_ - start.byteOffset;
        const std::string name =
            source_.substr(start.byteOffset, length);
        pushToken(keywordKind(name), start);
    }

    void consumeInvalidNumericTail()
    {
        while (isIdentifierContinue(peek()) || peek() == '.')
            (void)takeAscii();
    }

    void scanNumber()
    {
        const SourcePosition start = position();

        if (peek() == '0' && (peek(1) == 'x' || peek(1) == 'X'))
        {
            scanHexInteger(start);
            return;
        }

        bool isFloat = false;
        bool nonZeroMantissaDigit = false;
        bool invalidExponent = false;
        std::size_t integerDigitCount = 0;

        if (peek() == '.')
        {
            isFloat = true;
            (void)takeAscii();
            while (isAsciiDigit(peek()))
            {
                if (peek() != '0')
                    nonZeroMantissaDigit = true;
                (void)takeAscii();
            }
        }
        else
        {
            while (isAsciiDigit(peek()))
            {
                if (peek() != '0')
                    nonZeroMantissaDigit = true;
                ++integerDigitCount;
                (void)takeAscii();
            }

            if (peek() == '.')
            {
                isFloat = true;
                (void)takeAscii();
                while (isAsciiDigit(peek()))
                {
                    if (peek() != '0')
                        nonZeroMantissaDigit = true;
                    (void)takeAscii();
                }
            }

        }

        if (peek() == 'e' || peek() == 'E')
        {
            isFloat = true;
            (void)takeAscii();
            if (peek() == '+' || peek() == '-')
                (void)takeAscii();
            const std::size_t exponentStart = offset_;
            while (isAsciiDigit(peek()))
                (void)takeAscii();
            invalidExponent = offset_ == exponentStart;
        }

        if (isFloat)
        {
            bool invalidTail = false;
            if (isIdentifierContinue(peek()) || peek() == '.')
            {
                invalidTail = true;
                consumeInvalidNumericTail();
            }

            if (invalidExponent || invalidTail)
            {
                const std::string message =
                    invalidExponent
                        ? "floating-point exponent requires at least one digit"
                        : "invalid floating-point literal";
                emitDiagnostic("E_LEX_INVALID_FLOAT", message,
                               start, position());
                return;
            }
            finishFloatLiteral(start, nonZeroMantissaDigit);
            return;
        }

        if (isIdentifierContinue(peek()) || peek() == '.')
        {
            consumeInvalidNumericTail();
            emitDiagnostic("E_LEX_INVALID_NUMBER",
                           "invalid integer literal suffix", start, position());
            return;
        }

        bool invalidOctal = false;
        if (integerDigitCount > 1 && source_[start.byteOffset] == '0')
        {
            for (std::size_t index = 0; index < integerDigitCount; ++index)
            {
                const int digit =
                    static_cast<unsigned char>(
                        source_[start.byteOffset + index]);
                if (!isOctalDigit(digit))
                {
                    invalidOctal = true;
                    break;
                }
            }
        }

        if (invalidOctal)
        {
            emitDiagnostic("E_LEX_INVALID_NUMBER",
                           "invalid digit in octal integer literal",
                           start, position());
            return;
        }

        const int base =
            (integerDigitCount > 1 && source_[start.byteOffset] == '0')
                ? 8
                : 10;
        std::uint64_t value = 0;
        bool overflow = false;

        for (std::size_t index = 0; index < integerDigitCount; ++index)
        {
            const int digit =
                static_cast<unsigned char>(
                    source_[start.byteOffset + index]) - '0';
            if (!overflow)
            {
                if (value >
                    (kMaxIntegerLiteralMagnitude -
                     static_cast<std::uint64_t>(digit)) /
                        static_cast<std::uint64_t>(base))
                    overflow = true;
                else
                    value = value * static_cast<std::uint64_t>(base) +
                            static_cast<std::uint64_t>(digit);
            }
        }

        if (overflow)
        {
            emitDiagnostic("E_LEX_INTEGER_OVERFLOW",
                           "integer literal is outside signed 64-bit range",
                           start, position());
            return;
        }

        pushToken(TokenKind::INT_LITERAL, start,
                  IntegerLiteralValue{value});
    }

    void scanHexInteger(SourcePosition start)
    {
        (void)takeAscii();
        (void)takeAscii();
        const std::size_t digitsStart = offset_;
        std::uint64_t value = 0;
        bool overflow = false;

        while (hexDigitValue(peek()) >= 0)
        {
            const unsigned int digit =
                static_cast<unsigned int>(hexDigitValue(peek()));
            if (!overflow)
            {
                if (value > (kMaxIntegerLiteralMagnitude - digit) / 16U)
                    overflow = true;
                else
                    value = value * 16U + digit;
            }
            (void)takeAscii();
        }

        bool invalid = offset_ == digitsStart;
        if (isIdentifierContinue(peek()) || peek() == '.')
        {
            invalid = true;
            consumeInvalidNumericTail();
        }

        if (invalid)
        {
            emitDiagnostic("E_LEX_INVALID_NUMBER",
                           "invalid hexadecimal integer literal",
                           start, position());
            return;
        }
        if (overflow)
        {
            emitDiagnostic("E_LEX_INTEGER_OVERFLOW",
                           "integer literal is outside signed 64-bit range",
                           start, position());
            return;
        }

        pushToken(TokenKind::INT_LITERAL, start,
                  IntegerLiteralValue{value});
    }

    void finishFloatLiteral(SourcePosition start,
                            bool nonZeroMantissaDigit)
    {
        const std::string lexeme =
            source_.substr(start.byteOffset, offset_ - start.byteOffset);
        errno = 0;
        char *end = nullptr;
        const double value = std::strtod(lexeme.c_str(), &end);
        const bool consumedAll =
            end == lexeme.c_str() + lexeme.size();
        const bool rangeError = errno == ERANGE;

        if (!consumedAll || std::isnan(value))
        {
            emitDiagnostic("E_LEX_INVALID_FLOAT",
                           "invalid floating-point literal",
                           start, position());
            return;
        }
        if (!std::isfinite(value))
        {
            emitDiagnostic("E_LEX_FLOAT_OVERFLOW",
                           "floating-point literal overflows binary64",
                           start, position());
            return;
        }
        if (value == 0.0 && nonZeroMantissaDigit)
        {
            emitDiagnostic("E_LEX_FLOAT_UNDERFLOW",
                           "non-zero floating-point literal underflows to zero",
                           start, position());
            return;
        }
        if (rangeError && value == 0.0 && nonZeroMantissaDigit)
        {
            emitDiagnostic("E_LEX_FLOAT_UNDERFLOW",
                           "non-zero floating-point literal underflows to zero",
                           start, position());
            return;
        }

        pushToken(TokenKind::FLOAT_LITERAL, start, value);
    }

    SourceSpan validCodePointSpanAtCurrent() const
    {
        const Utf8Decoded decoded = decodeUtf8At(source_, offset_);
        const std::size_t length = decoded.valid ? decoded.length : 1;
        return {
            {offset_, line_, column_},
            {offset_ + length, line_, column_ + 1}
        };
    }

    void scanCharacterLiteral()
    {
        const SourcePosition start = position();
        (void)takeAscii();

        if (atEnd())
        {
            emitDiagnostic("E_LEX_UNTERMINATED_CHAR",
                           "unterminated character literal", start, position());
            return;
        }
        if (peek() == '\'')
        {
            (void)takeAscii();
            emitDiagnostic("E_LEX_INVALID_CHAR_LITERAL",
                           "empty character literal", start, position());
            return;
        }
        if (peek() == '\r' || peek() == '\n')
        {
            emitDiagnostic("E_LEX_UNTERMINATED_CHAR",
                           "unterminated character literal", start, position());
            return;
        }

        bool valid = true;
        std::uint8_t decodedValue = 0;

        if (peek() == '\\')
        {
            parseCharacterEscape(decodedValue, valid, start);
            if (!valid &&
                (atEnd() || peek() == '\r' || peek() == '\n'))
                return;
        }
        else if (peek() == 0)
        {
            valid = false;
            emitInvalidNul("raw NUL byte is not allowed in a character literal");
        }
        else if (peek() >= 0x80)
        {
            const Utf8Decoded decoded = decodeUtf8At(source_, offset_);
            if (!decoded.valid)
            {
                valid = false;
                emitInvalidUtf8();
            }
            else if (decoded.codePoint > 255U)
            {
                valid = false;
                const SourceSpan span = validCodePointSpanAtCurrent();
                advanceDecoded(decoded);
                emitDiagnostic("E_LEX_INVALID_CHAR_LITERAL",
                               "character value is outside 0..255",
                               span.start, span.end);
            }
            else
            {
                decodedValue = static_cast<std::uint8_t>(decoded.codePoint);
                advanceDecoded(decoded);
            }
        }
        else
        {
            decodedValue = static_cast<std::uint8_t>(takeAscii());
        }

        if (peek() == '\'')
        {
            (void)takeAscii();
            if (valid)
                pushToken(TokenKind::CHAR_LITERAL, start, decodedValue);
            return;
        }

        bool closed = false;
        while (!atEnd())
        {
            const int current = peek();
            if (current == '\'')
            {
                (void)takeAscii();
                closed = true;
                break;
            }
            if (current == '\r' || current == '\n')
                break;
            if (current == 0)
            {
                emitInvalidNul("raw NUL byte is not allowed in a character literal");
                continue;
            }
            if (current >= 0x80)
            {
                const Utf8Decoded decoded = decodeUtf8At(source_, offset_);
                if (!decoded.valid)
                {
                    emitInvalidUtf8();
                    continue;
                }
                advanceDecoded(decoded);
                continue;
            }
            (void)takeAscii();
        }

        if (!closed)
        {
            emitDiagnostic("E_LEX_UNTERMINATED_CHAR",
                           "unterminated character literal", start, position());
        }
        else if (valid)
        {
            emitDiagnostic("E_LEX_INVALID_CHAR_LITERAL",
                           "character literal must contain exactly one character",
                           start, position());
        }
    }

    void parseCharacterEscape(std::uint8_t &decodedValue,
                              bool &valid,
                              SourcePosition literalStart)
    {
        const SourcePosition escapeStart = position();
        (void)takeAscii();

        if (atEnd())
        {
            valid = false;
            emitDiagnostic("E_LEX_UNTERMINATED_CHAR",
                           "unterminated character escape",
                           literalStart, position());
            return;
        }
        if (peek() == '\r' || peek() == '\n')
        {
            valid = false;
            emitDiagnostic("E_LEX_UNTERMINATED_CHAR",
                           "unterminated character escape",
                           literalStart, position());
            return;
        }
        if (peek() == 0)
        {
            valid = false;
            emitInvalidNul("raw NUL byte is not allowed in an escape sequence");
            return;
        }

        const int escaped = peek();
        if (escaped == 'n') { (void)takeAscii(); decodedValue = '\n'; return; }
        if (escaped == 't') { (void)takeAscii(); decodedValue = '\t'; return; }
        if (escaped == 'r') { (void)takeAscii(); decodedValue = '\r'; return; }
        if (escaped == '0') { (void)takeAscii(); decodedValue = 0; return; }
        if (escaped == '\\') { (void)takeAscii(); decodedValue = '\\'; return; }
        if (escaped == '\'') { (void)takeAscii(); decodedValue = '\''; return; }

        if (escaped == 'x')
        {
            (void)takeAscii();
            unsigned int value = 0;
            int digits = 0;
            while (digits < 2)
            {
                const int digit = hexDigitValue(peek());
                if (digit < 0)
                    break;
                value = value * 16U + static_cast<unsigned int>(digit);
                ++digits;
                (void)takeAscii();
            }
            if (digits != 2)
            {
                valid = false;
                emitDiagnostic("E_LEX_INVALID_ESCAPE",
                               "hex escape requires exactly two hexadecimal digits",
                               escapeStart, position());
                return;
            }
            decodedValue = static_cast<std::uint8_t>(value);
            return;
        }

        valid = false;
        if (escaped >= 0x80)
        {
            const Utf8Decoded decoded = decodeUtf8At(source_, offset_);
            if (!decoded.valid)
            {
                emitInvalidUtf8();
            }
            else
            {
                const SourceSpan span = validCodePointSpanAtCurrent();
                advanceDecoded(decoded);
                emitDiagnostic("E_LEX_INVALID_ESCAPE",
                               "unsupported escape sequence",
                               escapeStart, span.end);
            }
        }
        else
        {
            (void)takeAscii();
            emitDiagnostic("E_LEX_INVALID_ESCAPE",
                           "unsupported escape sequence",
                           escapeStart, position());
        }
    }

    void scanUnsupportedString()
    {
        const SourcePosition start = position();
        (void)takeAscii();
        bool closed = false;

        while (!atEnd())
        {
            const int current = peek();
            if (current == '"')
            {
                (void)takeAscii();
                closed = true;
                break;
            }
            if (current == '\r' || current == '\n')
                break;
            if (current == '\\')
            {
                (void)takeAscii();
                if (atEnd() || peek() == '\r' || peek() == '\n')
                    break;
                if (peek() == 0)
                {
                    emitInvalidNul("raw NUL byte is not allowed in a string");
                    continue;
                }
                if (peek() >= 0x80)
                {
                    const Utf8Decoded decoded = decodeUtf8At(source_, offset_);
                    if (!decoded.valid)
                        emitInvalidUtf8();
                    else
                        advanceDecoded(decoded);
                }
                else
                {
                    (void)takeAscii();
                }
                continue;
            }
            if (current == 0)
            {
                emitInvalidNul("raw NUL byte is not allowed in a string");
                continue;
            }
            if (current >= 0x80)
            {
                const Utf8Decoded decoded = decodeUtf8At(source_, offset_);
                if (!decoded.valid)
                    emitInvalidUtf8();
                else
                    advanceDecoded(decoded);
                continue;
            }
            (void)takeAscii();
        }

        emitDiagnostic("E_LEX_UNSUPPORTED_STRING",
                       closed
                           ? "string literals are not supported by v1.0 Core"
                           : "unsupported unterminated string literal",
                       start, position());
    }

    void scanPunctuationOrInvalid()
    {
        const SourcePosition start = position();
        const int current = peek();

        switch (current)
        {
        case '(': (void)takeAscii(); pushToken(TokenKind::LEFT_PAREN, start); return;
        case ')': (void)takeAscii(); pushToken(TokenKind::RIGHT_PAREN, start); return;
        case '{': (void)takeAscii(); pushToken(TokenKind::LEFT_BRACE, start); return;
        case '}': (void)takeAscii(); pushToken(TokenKind::RIGHT_BRACE, start); return;
        case '[': (void)takeAscii(); pushToken(TokenKind::LEFT_BRACKET, start); return;
        case ']': (void)takeAscii(); pushToken(TokenKind::RIGHT_BRACKET, start); return;
        case ';': (void)takeAscii(); pushToken(TokenKind::SEMICOLON, start); return;
        case ',': (void)takeAscii(); pushToken(TokenKind::COMMA, start); return;
        case '+': (void)takeAscii(); pushToken(TokenKind::PLUS, start); return;
        case '-': (void)takeAscii(); pushToken(TokenKind::MINUS, start); return;
        case '*': (void)takeAscii(); pushToken(TokenKind::STAR, start); return;
        case '/': (void)takeAscii(); pushToken(TokenKind::SLASH, start); return;
        case '%': (void)takeAscii(); pushToken(TokenKind::PERCENT, start); return;
        case '=':
            (void)takeAscii();
            if (peek() == '=')
            {
                (void)takeAscii();
                pushToken(TokenKind::EQUAL, start);
            }
            else
                pushToken(TokenKind::ASSIGN, start);
            return;
        case '!':
            (void)takeAscii();
            if (peek() == '=')
            {
                (void)takeAscii();
                pushToken(TokenKind::NOT_EQUAL, start);
            }
            else
                pushToken(TokenKind::BANG, start);
            return;
        case '<':
            (void)takeAscii();
            if (peek() == '=')
            {
                (void)takeAscii();
                pushToken(TokenKind::LESS_EQUAL, start);
            }
            else
                pushToken(TokenKind::LESS, start);
            return;
        case '>':
            (void)takeAscii();
            if (peek() == '=')
            {
                (void)takeAscii();
                pushToken(TokenKind::GREATER_EQUAL, start);
            }
            else
                pushToken(TokenKind::GREATER, start);
            return;
        case '&':
            if (peek(1) == '&')
            {
                (void)takeAscii();
                (void)takeAscii();
                pushToken(TokenKind::LOGICAL_AND, start);
                return;
            }
            (void)takeAscii();
            emitDiagnostic("E_LEX_INVALID_CHAR",
                           "single '&' is not a v1.0 Core token",
                           start, position());
            return;
        case '|':
            if (peek(1) == '|')
            {
                (void)takeAscii();
                (void)takeAscii();
                pushToken(TokenKind::LOGICAL_OR, start);
                return;
            }
            (void)takeAscii();
            emitDiagnostic("E_LEX_INVALID_CHAR",
                           "single '|' is not a v1.0 Core token",
                           start, position());
            return;
        default:
            break;
        }

        if (current == 0)
        {
            emitInvalidNul();
            return;
        }
        if (current >= 0x80)
        {
            const Utf8Decoded decoded = decodeUtf8At(source_, offset_);
            if (!decoded.valid)
            {
                emitInvalidUtf8();
                return;
            }
            const SourceSpan span = validCodePointSpanAtCurrent();
            advanceDecoded(decoded);
            std::ostringstream message;
            message << "non-ASCII character U+"
                    << std::uppercase << std::hex << std::setw(4)
                    << std::setfill('0') << decoded.codePoint
                    << " is not allowed outside comments or character literals";
            emitDiagnostic("E_LEX_INVALID_CHAR", message.str(),
                           span.start, span.end);
            return;
        }

        const unsigned char value = takeAscii();
        emitDiagnostic("E_LEX_INVALID_CHAR",
                       invalidCharacterMessage(value), start, position());
    }
};

}

Lexer::Lexer(std::string source) : source_(std::move(source)) {}

LexResult Lexer::tokenize() const
{
    LexResult result;
    LexerImpl implementation(source_, result.diagnostics);
    result.tokens = implementation.run();
    return result;
}

}
