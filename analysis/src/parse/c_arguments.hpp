// What stands between the parentheses of C-family text (prefix_macros.cpp).
#ifndef ULSP_ANALYSIS_SRC_PARSE_C_ARGUMENTS_HPP
#define ULSP_ANALYSIS_SRC_PARSE_C_ARGUMENTS_HPP

#include "c_tokens.hpp"
#include "c_words.hpp"

#include <cstdint>
#include <vector>

namespace ulsp::analysis::parse {

/// `int a, T* b` or nothing, from `at` to the `)` that ends at `end`: what a function takes,
/// whatever its name is written in. So is `(int, T *)`, of `int f __P((int, T *));`.
inline bool parameters(const Tokens& tokens, std::uint32_t at, std::uint32_t end) {
    auto rest = tokens.from(at);
    auto t = rest.next();
    if (t.text == "(" || t.at.end == end) {
        return true;
    }
    for (bool type = false; t.at.end < end; t = rest.next()) { // a word before, `T` or `T*`
        if (t.word && (type || among(kStarts, t.text) || among(kNoType, t.text))) {
            return true;
        }
        type = t.word || (type && (t.text == "*" || t.text == "&"));
    }
    return false;
}

/// Of the arguments that open at `at`, those that name no type, each with a comma beside
/// it: a list of the others is left.
inline void untyped_arguments(const Tokens& tokens, std::uint32_t at, std::vector<MacroSpan>& out) {
    auto rest = tokens.from(at);
    auto separator = rest.next(); // the `(`, then each `,`
    bool comma = false;           // in front of the item, where the parser still sees it
    for (int depth = 1; depth > 0;) {
        const auto before = separator.at.begin;
        MacroSpan item{separator.at.end, separator.at.end, MacroSpan::Kind::text};
        bool type = true;
        int angles = 0;
        for (separator = rest.next(); !separator.text.empty(); separator = rest.next()) {
            const auto word = separator.text;
            depth += word == "(" ? 1 : word == ")" ? -1 : 0;
            if (depth == 0 || (word == "," && depth == 1 && angles <= 0)) {
                break;
            }
            angles += word == "<" ? 1 : word == ">" ? -1 : 0;
            type = type && (separator.word || angles > 0 || word == ">" || word == "::" ||
                            word == "*" || word == "&");
            item.end = separator.at.end;
        }
        const bool more = depth > 0;
        if (type) {
            comma = more;
            continue;
        }
        item.begin = comma ? before : item.begin;
        item.end = more && !comma ? separator.at.end : item.end;
        out.push_back(item);
        comma = comma && more;
    }
}

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_SRC_PARSE_C_ARGUMENTS_HPP
