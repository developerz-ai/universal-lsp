#include "analysis/parse/query_runner.hpp"
#include "engine/core/error.hpp"

#include <cctype>
#include <cstddef>
#include <string>
#include <string_view>

namespace ulsp::analysis::parse {
namespace {

// A Lua character class as a bracket-expression body (no brackets).
std::string_view class_body(char c) {
    switch (c) {
    case 'a':
        return "A-Za-z";
    case 'd':
        return "0-9";
    case 'l':
        return "a-z";
    case 'u':
        return "A-Z";
    case 'w':
        return "A-Za-z0-9";
    case 'x':
        return "0-9A-Fa-f";
    case 's':
        return R"(\s)";
    case 'p':
        return R"(!-/:-@\[-`{-~)";
    case 'c':
        return R"(\x00-\x1f\x7f)";
    default:
        return {};
    }
}

bool regex_special(char c) {
    return std::string_view(R"(\^$.|?*+()[]{}-)").find(c) != std::string_view::npos;
}

[[noreturn]] void unsupported(std::string_view pattern, std::string_view what) {
    throw core::ConfigError("parse::lua_pattern_to_regex",
                            "Lua pattern '" + std::string(pattern) + "' uses " + std::string(what) +
                                ", which has no regex equivalent here",
                            "rewrite the predicate as #match? with an ECMAScript regex");
}

} // namespace

std::string lua_pattern_to_regex(std::string_view pattern) {
    std::string out;
    bool in_set = false;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const char c = pattern[i];
        if (c == '%') {
            if (++i == pattern.size()) {
                unsupported(pattern, "a trailing '%'");
            }
            const char e = pattern[i];
            if (const auto body = class_body(e); !body.empty()) {
                out += in_set ? std::string(body) : "[" + std::string(body) + "]";
            } else if (e == 'b' || e == 'f' || (e >= '0' && e <= '9')) {
                unsupported(pattern, std::string("%") + e);
            } else if (std::isalpha(static_cast<unsigned char>(e)) != 0) {
                unsupported(pattern, std::string("the class %") + e);
            } else {
                // %<punct> is that character, literally.
                if (regex_special(e)) {
                    out += '\\';
                }
                out += e;
            }
        } else if (in_set) {
            if (c == ']') {
                in_set = false;
            } else if (c == '\\') {
                out += '\\';
            }
            out += c;
        } else if (c == '[') {
            in_set = true;
            out += c;
            if (i + 1 < pattern.size() && pattern[i + 1] == '^') {
                out += pattern[++i];
            }
        } else if (c == '-') {
            // A lazy `*` after an atom; a literal at the very start.
            out += out.empty() ? R"(\-)" : "*?";
        } else if (c == '|' || c == '{' || c == '}' || c == '\\') {
            out += '\\';
            out += c;
        } else {
            out += c; // ^ $ ( ) . * + ? and plain characters mean the same in both
        }
    }
    if (in_set) {
        unsupported(pattern, "an unclosed '['");
    }
    return out;
}

} // namespace ulsp::analysis::parse
