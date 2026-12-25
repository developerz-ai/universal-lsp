// Recognition of Foundation's enum macros, whose rewrite needs the bytes of their
// arguments (c_tokens.hpp), not just the tokens: a token includes the whitespace it
// follows, so `(NSInteger` arrives as one token. The rewrite itself is done at the
// parser seam (parser_pool.cpp); every byte keeps its offset.
#ifndef ULSP_ANALYSIS_SRC_PARSE_C_TOKENS_ENUM_MACRO_HPP
#define ULSP_ANALYSIS_SRC_PARSE_C_TOKENS_ENUM_MACRO_HPP

#include "c_tokens.hpp"

#include <algorithm>
#include <array>
#include <cstdint>

namespace ulsp::analysis::parse {

/// Foundation spells an enum `typedef NAME(type, name) { ... }`, with no `enum` the
/// grammar can read. `NAME` is a call, but `Scan::top` clears `at_start_` after
/// `typedef`, so these are recognized by their preceding `typedef` instead. The name
/// argument is kept by the rewrite, so the grammar sees `typedef enum name { ... }`.
constexpr auto kEnumMacros =
    std::to_array<Text>({"NS_CLOSED_ENUM", "NS_ENUM", "NS_ERROR_ENUM", "NS_OPTIONS"});
static_assert(std::ranges::is_sorted(kEnumMacros), "searched by halves");

/// The two-argument macro at `t`, when it follows `typedef` and defines an enum: its
/// name argument. No result when the call is malformed or the name is not a word.
inline MacroSpan enum_macro(const Token& t, Text source) {
    if (!std::ranges::binary_search(kEnumMacros, t.text)) {
        return {};
    }
    const auto open = source.find('(', t.at.begin);
    const auto comma = source.find(',', open);
    const auto close = source.find(')', comma);
    if (open == Text::npos || comma == Text::npos || close == Text::npos || open != t.at.end ||
        close >= source.size()) {
        return {};
    }
    auto name_begin = comma + 1;
    auto name_end = close;
    while (name_begin < name_end && (source[name_begin] == ' ' || source[name_begin] == '\t')) {
        ++name_begin;
    }
    while (name_end > name_begin && (source[name_end - 1] == ' ' || source[name_end - 1] == '\t')) {
        --name_end;
    }
    if (name_begin == name_end ||
        !std::ranges::all_of(source.substr(name_begin, name_end - name_begin), word_char)) {
        return {};
    }
    return {.begin = t.at.begin,
            .end = static_cast<std::uint32_t>(close + 1),
            .kind = MacroSpan::Kind::enum_macro,
            .name_begin = static_cast<std::uint32_t>(name_begin),
            .name_end = static_cast<std::uint32_t>(name_end)};
}

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_SRC_PARSE_C_TOKENS_ENUM_MACRO_HPP
