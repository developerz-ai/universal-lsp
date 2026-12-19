#ifndef ULSP_ANALYSIS_CPP_ARITY_DIRECTIVES_HPP
#define ULSP_ANALYSIS_CPP_ARITY_DIRECTIVES_HPP

#include <cstddef>
#include <string>
#include <string_view>

namespace ulsp::analysis::extract::detail {

/// Where a directive's `#` is, from `from` on: the first character of its line.
inline std::size_t directive(std::string_view text, std::size_t from = 0) {
    for (std::size_t at = 0; at < text.size();) {
        if (text.substr(at).starts_with("//")) {
            const auto end = text.find('\n', at + 2);
            at = end == std::string_view::npos ? text.size() : end + 1;
            continue;
        }
        if (text.substr(at).starts_with("/*")) {
            const auto end = text.find("*/", at + 2);
            at = end == std::string_view::npos ? text.size() : end + 2;
            continue;
        }
        if (text[at] == '"' || text[at] == '\'') {
            const char quote = text[at++];
            while (at < text.size()) {
                if (text[at] == '\\' && at + 1 < text.size())
                    at += 2;
                else if (text[at++] == quote)
                    break;
            }
            continue;
        }
        if (text.substr(at).starts_with("R\"")) {
            const auto open = text.find('(', at + 2);
            if (open != std::string_view::npos && open - at <= 18) {
                const auto close = ")" + std::string(text.substr(at + 2, open - at - 2)) + "\"";
                const auto end = text.find(close, open + 1);
                at = end == std::string_view::npos ? text.size() : end + close.size();
                continue;
            }
        }
        if (at >= from && text[at] == '#') {
            const auto before = text.substr(0, at).find_last_not_of(" \t");
            if (before == std::string_view::npos || text[before] == '\n') {
                return at;
            }
        }
        ++at;
    }
    return std::string_view::npos;
}

} // namespace ulsp::analysis::extract::detail

#endif
