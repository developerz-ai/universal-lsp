// What the parser is not shown of a text, and the text as it is given it.
#include "analysis/grammars.hpp"
#include "analysis/parse/enum_macros.hpp"
#include "analysis/parse/go_new.hpp"
#include "analysis/parse/prefix_macros.hpp"

#include <algorithm>
#include <iterator>

namespace ulsp::analysis::parse {

std::vector<MacroSpan> unseen_macros(const TSLanguage* language, std::string_view source) {
    const auto is = [&](std::string_view id) {
        const auto* grammar = find_grammar(id);
        return grammar != nullptr && grammar->language == language;
    };
    if (is("go")) {
        return go_new_of_values(source);
    }
    const bool c = is("c") || is("cpp");
    if (!c && !is("objc")) {
        return {};
    }
    auto enums = enum_macros(source);
    if (!c) {
        return enums;
    }
    if (enums.empty()) {
        return prefix_macros(source, is("c"));
    }
    // Read with the enums in place: the names in a body that no `enum` opens are statements.
    const auto prefixes = prefix_macros(without_macros(source, enums), is("c"));
    std::vector<MacroSpan> out;
    out.reserve(enums.size() + prefixes.size());
    std::ranges::merge(enums, prefixes, std::back_inserter(out), {}, &MacroSpan::begin,
                       &MacroSpan::begin);
    return out;
}

std::string without_macros(std::string_view source, std::span<const MacroSpan> macros) {
    constexpr std::string_view key = "enum";
    std::string out(source);
    for (const auto at : macros) {
        std::replace_if(
            out.begin() + at.begin, out.begin() + at.end, [](char c) { return c != '\n'; },
            ' '); // a call may take several lines
        if (at.kind == MacroSpan::Kind::enum_) {
            out.replace(at.begin, key.size(), key); // over a word that is longer
        }
    }
    return out;
}

} // namespace ulsp::analysis::parse
