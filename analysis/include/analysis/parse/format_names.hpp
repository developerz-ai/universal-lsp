// The names a Rust format string reads: `LIMIT` and `width` of `"{LIMIT:>width$}"`. A grammar
// keeps the string as one token.
#ifndef ULSP_ANALYSIS_PARSE_FORMAT_NAMES_HPP
#define ULSP_ANALYSIS_PARSE_FORMAT_NAMES_HPP

#include <cstdint>
#include <string_view>
#include <vector>

namespace ulsp::analysis::parse {

struct FormatName {
    std::string_view name;
    std::uint32_t begin = 0; // in the text asked about

    friend bool operator==(const FormatName&, const FormatName&) = default;
};

/// In order. `{{` is a brace, and `{0}` counts the arguments.
std::vector<FormatName> format_names(std::string_view text);

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_PARSE_FORMAT_NAMES_HPP
