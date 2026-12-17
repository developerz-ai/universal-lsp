// Bounded steps over source text around an offset (lexical_hints.cpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_TEXT_SCAN_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_TEXT_SCAN_HPP

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract::detail {

// Bound on how far a hint looks: hints are about adjacent tokens, and an
// unbounded scan over a minified line would be quadratic in the line length.
inline constexpr std::uint32_t kReach = 96;

inline bool ident(char c) {
    const auto u = static_cast<unsigned char>(c);
    return (u >= 'a' && u <= 'z') || (u >= 'A' && u <= 'Z') || (u >= '0' && u <= '9') || c == '_' ||
           c == '$' || u >= 0x80;
}

inline bool space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

inline bool inline_space(char c) {
    return c == ' ' || c == '\t';
}

inline std::uint32_t skip_back(std::string_view s, std::uint32_t i, bool (*pred)(char)) {
    const std::uint32_t floor = i > kReach ? i - kReach : 0;
    while (i > floor && pred(s[i - 1])) {
        --i;
    }
    return i;
}

inline std::uint32_t skip_fwd(std::string_view s, std::uint32_t i, bool (*pred)(char)) {
    const auto limit = static_cast<std::uint32_t>(std::min<std::size_t>(s.size(), i + kReach));
    while (i < limit && pred(s[i])) {
        ++i;
    }
    return i;
}

/// Whether a comment may stand between `before`, where a skip back over space
/// from `at` stopped, and `at`: a `*/` ends there, or the skip crossed into a
/// line with `//` or `#` in it. The token in front is then not known.
inline bool comment_between(std::string_view s, std::uint32_t before, std::uint32_t at) {
    if (before >= 2 && s[before - 1] == '/' && s[before - 2] == '*') {
        return true;
    }
    if (s.substr(before, at - before).find('\n') == std::string_view::npos) {
        return false;
    }
    const auto line = s.substr(0, before);
    const auto text = line.substr(line.rfind('\n') + 1); // npos + 1: the first line
    return text.find("//") != std::string_view::npos || text.find('#') != std::string_view::npos;
}

// Identifier ending at `end`, `@`/`@@` sigils included (Ruby instance variables).
inline std::string_view ident_ending_at(std::string_view s, std::uint32_t end) {
    auto i = skip_back(s, end, ident);
    while (i > 0 && s[i - 1] == '@') {
        --i;
    }
    const auto text = s.substr(i, end - i);
    return text.empty() || (text.front() >= '0' && text.front() <= '9') ? std::string_view{} : text;
}

inline std::string_view ident_starting_at(std::string_view s, std::uint32_t begin) {
    const auto end = skip_fwd(s, begin, ident);
    const auto text = s.substr(begin, end - begin);
    return text.empty() || (text.front() >= '0' && text.front() <= '9') ? std::string_view{} : text;
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_TEXT_SCAN_HPP
