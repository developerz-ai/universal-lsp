// For the programs that write C++ while the build runs.
#ifndef ULSP_ANALYSIS_SRC_GRAMMARS_SOURCE_LITERAL_HPP
#define ULSP_ANALYSIS_SRC_GRAMMARS_SOURCE_LITERAL_HPP

#include <cstddef>
#include <string>
#include <string_view>

namespace ulsp::analysis {

/// `text` as adjacent C string literals of at most 80 bytes each: MSVC refuses one
/// literal past 16 KiB.
inline std::string source_literal(std::string_view text) {
    constexpr std::size_t piece = 80;
    std::string out = "\"";
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (i > 0 && i % piece == 0) {
            out += "\"\n        \"";
        }
        const auto c = static_cast<unsigned char>(text[i]);
        if (c == '"' || c == '\\' || c == '?') { // PHP's `??=` would read as a trigraph
            out += '\\';
            out += text[i];
        } else if (c >= 0x20 && c < 0x7f) {
            out += text[i];
        } else { // three octal digits: never runs into the character after it
            out += '\\';
            out += static_cast<char>('0' + (c >> 6U));
            out += static_cast<char>('0' + ((c >> 3U) & 7U));
            out += static_cast<char>('0' + (c & 7U));
        }
    }
    return out + "\"";
}

} // namespace ulsp::analysis

#endif // ULSP_ANALYSIS_SRC_GRAMMARS_SOURCE_LITERAL_HPP
