#pragma once

#include <cstddef>

namespace cfront
{

// Lines and columns are 1-based character positions. byteOffset is a
// 0-based offset into the original UTF-8 source byte sequence.
struct SourcePosition
{
    std::size_t byteOffset = 0;
    std::size_t line = 1;
    std::size_t column = 1;
};

// Source spans use an exclusive end position.
struct SourceSpan
{
    SourcePosition start;
    SourcePosition end;
};

}
