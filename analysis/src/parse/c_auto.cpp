#include "analysis/parse/c_auto.hpp"

#include "c_tokens.hpp"

namespace ulsp::analysis::parse {
namespace {

/// What may stand between `auto` and the name.
bool in_between(Text word) {
    return word == "*" || word == "const" || word == "constexpr" || word == "static" ||
           word == "volatile";
}

/// The token behind the `[...]` that `t` may open: `it [[maybe_unused]] =`. One that nobody shuts
/// ends with its statement.
Token past_brackets(Token t, Tokens& tokens) {
    for (int open = 0; !t.text.empty() && t.text != ";" && t.text != "{"; t = tokens.next()) {
        open += t.text == "[" ? 1 : 0;
        if (open == 0) {
            break;
        }
        open -= t.text == "]" ? 1 : 0;
    }
    return t;
}

} // namespace

std::vector<MacroSpan> c_autos(std::string_view source) {
    std::vector<MacroSpan> out;
    if (source.find("auto") == Text::npos) {
        return out; // nearly every file, and it is asked at each parse
    }
    Tokens tokens(source);
    for (auto t = tokens.next(); !t.text.empty();) {
        if (t.text != "auto") {
            t = tokens.next();
            continue;
        }
        const auto at = t.at;
        do {
            t = tokens.next();
        } while (in_between(t.text));
        if (!t.word) {
            continue;
        }
        t = past_brackets(tokens.next(), tokens);
        if (t.text == "=" || t.text == ";" || t.text == ",") {
            out.push_back({at.begin, at.end, MacroSpan::Kind::char_});
        }
    }
    return out;
}

} // namespace ulsp::analysis::parse
