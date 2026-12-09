#ifndef ULSP_ENGINE_SRC_INDEX_TRACE_LOCATION_HPP
#define ULSP_ENGINE_SRC_INDEX_TRACE_LOCATION_HPP

#include "engine/index/trace.hpp"

namespace ulsp::indexer::trace_detail {

inline bool digit(char c) {
    return c >= '0' && c <= '9';
}

/// Characters a path token may hold: anything but whitespace, quotes and
/// the brackets traces wrap frames in.
inline bool path_char(char c) {
    constexpr std::string_view stop = " \t\"'()<>[]{},;`";
    return stop.find(c) == std::string_view::npos;
}

// Compiler and sanitizer locations delimit the whole path, including spaces
// and common route directory decorations.
inline bool location_path_char(char c) {
    return c == ' ' || c == '\'' || c == '(' || c == ')' || c == '[' || c == ']' ||
           (c != ':' && path_char(c));
}

std::optional<std::uint32_t> number(std::string_view text, bool allow_zero = false);
bool has_extension(std::string_view path);
std::optional<TraceFrame> location_frame(std::string_view line);

} // namespace ulsp::indexer::trace_detail

#endif // ULSP_ENGINE_SRC_INDEX_TRACE_LOCATION_HPP
