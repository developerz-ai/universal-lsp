// Recognition of Foundation's enum macros using token offsets, so whitespace and
// comments do not change the spelling recognized. The rewrite is done at the
// parser seam (parser_pool.cpp); every byte keeps its offset.
#ifndef ULSP_ANALYSIS_SRC_PARSE_C_TOKENS_ENUM_MACRO_HPP
#define ULSP_ANALYSIS_SRC_PARSE_C_TOKENS_ENUM_MACRO_HPP

#include "c_tokens.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

namespace ulsp::analysis::parse {

/// Foundation spells an enum `typedef NAME(type, name) { ... }`, with no `enum` the
/// grammar can read. These are recognized only in Objective-C, by their preceding
/// `typedef`. The name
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
    auto rest = Tokens(source).from(t.at.end);
    if (rest.next().text != "(") {
        return {};
    }
    std::vector<Text> closes{")"};
    int braces = 0;
    bool type = false;
    for (auto arg = rest.next();; arg = rest.next()) {
        if (arg.text.empty() || arg.first || arg.text == "typedef" ||
            (arg.text == ";" && braces == 0)) {
            return {}; // never search the next declaration for a missing comma
        }
        if (arg.text == "," && closes.size() == 1) {
            break;
        }
        if (arg.text == "(" || arg.text == "[" || arg.text == "{") {
            if (arg.text == "{" && closes.size() == 1) {
                return {}; // an enum body before the name is not a type argument
            }
            closes.push_back(arg.text == "(" ? ")" : arg.text == "[" ? "]" : "}");
            braces += arg.text == "{" ? 1 : 0;
        } else if (arg.text == ")" || arg.text == "]" || arg.text == "}") {
            if (arg.text != closes.back() || closes.size() == 1) {
                return {}; // mismatched delimiters, or a call with no name argument
            }
            closes.pop_back();
            braces -= arg.text == "}" ? 1 : 0;
        }
        type = true;
    }
    const auto name = rest.next();
    const auto close = rest.next();
    if (!type || !name.word || name.first || close.first || close.text != ")" ||
        rest.next().text != "{") {
        return {};
    }
    return {.begin = t.at.begin,
            .end = close.at.end,
            .kind = MacroSpan::Kind::enum_macro,
            .name_begin = name.at.begin,
            .name_end = name.at.end};
}

/// Objective-C does not use the C/C++ generic prefix heuristics: a capitalized word
/// before a directive may be a return type, not a standalone macro.
inline std::vector<MacroSpan> foundation_enums(Text source) {
    std::vector<MacroSpan> out;
    Tokens tokens(source);
    Text previous;
    for (auto t = tokens.next(); !t.text.empty(); t = tokens.next()) {
        if (!t.first && previous == "typedef" && t.word) {
            const auto span = enum_macro(t, source);
            if (span.kind == MacroSpan::Kind::enum_macro) {
                out.push_back(span);
                tokens = tokens.from(span.end);
                previous = {};
                continue;
            }
        }
        previous = t.text;
    }
    return out;
}

} // namespace ulsp::analysis::parse

#endif // ULSP_ANALYSIS_SRC_PARSE_C_TOKENS_ENUM_MACRO_HPP
