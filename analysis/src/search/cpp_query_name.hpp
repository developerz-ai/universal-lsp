#ifndef ULSP_ANALYSIS_SRC_SEARCH_CPP_QUERY_NAME_HPP
#define ULSP_ANALYSIS_SRC_SEARCH_CPP_QUERY_NAME_HPP

#include "../parse/c_tokens.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <string_view>

namespace ulsp::analysis::search::cpp_query {

inline std::string_view cpp_word(std::string_view text) {
    if (text.empty() || !parse::word_char(text.front()) ||
        (text.front() >= '0' && text.front() <= '9')) {
        return {};
    }
    const auto end = std::ranges::find_if_not(text, parse::word_char);
    return text.substr(0, static_cast<std::size_t>(end - text.begin()));
}

inline bool special_boundary(std::string_view tail) {
    constexpr std::string_view separators = " \t\r\n,?\"`')]}";
    return tail.empty() || separators.find(tail.front()) != std::string_view::npos ||
           ((tail.front() == '.' || tail.front() == '!') &&
            (tail.size() == 1 || separators.find(tail[1]) != std::string_view::npos));
}

inline std::string_view without_space(std::string_view text) {
    return text.substr(std::min(text.find_first_not_of(" \t"), text.size()));
}

// Consume a conversion type, including its template arguments, without eating prose.
inline std::size_t conversion_end(std::string_view text) {
    constexpr std::string_view builtins[] = {"unsigned", "signed", "long",  "short",
                                             "int",      "char",   "double"};
    const auto cv = [](std::string_view word) { return word == "const" || word == "volatile"; };
    auto rest = without_space(text);
    for (auto cv_word = cpp_word(rest); cv(cv_word); cv_word = cpp_word(rest)) {
        rest = without_space(rest.substr(cv_word.size()));
    }
    const bool global = rest.starts_with("::");
    rest.remove_prefix(global ? 2 : 0);
    auto word = cpp_word(rest);
    if (word.empty()) {
        return 0;
    }
    const bool builtin = !global && std::ranges::find(builtins, word) != std::end(builtins);
    do {
        rest.remove_prefix(word.size());
        if (!builtin && rest.starts_with('<')) {
            parse::Tokens tokens(rest);
            std::size_t depth = 0;
            for (auto token = tokens.next();; token = tokens.next()) {
                if (token.text.empty()) {
                    return 0;
                }
                depth += token.text == "<" ? 1U : 0U;
                depth -= token.text == ">" ? 1U : 0U;
                if (depth == 0) {
                    rest.remove_prefix(token.at.end);
                    break;
                }
            }
        }
        word = !builtin && rest.starts_with("::") ? cpp_word(rest.substr(2)) : std::string_view{};
        rest.remove_prefix(word.empty() ? 0 : 2);
    } while (!word.empty());
    for (auto next = without_space(rest); !next.empty(); next = without_space(rest)) {
        word = cpp_word(next);
        if (next.starts_with('*') || next.starts_with('&')) {
            rest = next.substr(next.starts_with("&&") ? 2 : 1);
        } else if (cv(word) ||
                   (builtin && std::ranges::find(builtins, word) != std::end(builtins))) {
            rest = next.substr(word.size());
        } else {
            break;
        }
    }
    return text.size() - rest.size();
}

inline std::size_t special_leaf_end(std::string_view leaf) {
    if (leaf.starts_with('~')) {
        const auto name = cpp_word(leaf.substr(1));
        return name.empty() ? 0 : 1 + name.size();
    }
    constexpr std::string_view keyword = "operator";
    if (!leaf.starts_with(keyword)) {
        return 0;
    }
    const auto tail = leaf.substr(keyword.size());
    // Test longer spellings before any operator that is their prefix.
    constexpr std::string_view signs[] = {
        "<=>", "<<=", ">>=", "->*", "[]", "()", "->", "++", "--", "<<", ">>", "<=", ">=",
        "==",  "!=",  "&&",  "||",  "+=", "-=", "*=", "/=", "%=", "^=", "&=", "|=", "+",
        "-",   "*",   "/",   "%",   "^",  "&",  "|",  "~",  "!",  "=",  "<",  ">",  ","};
    for (const auto sign : signs) {
        if (tail.starts_with(sign)) {
            return keyword.size() + sign.size();
        }
    }
    const auto word = without_space(tail);
    if (word.size() == tail.size()) {
        return 0;
    }
    for (const auto allocation : {std::string_view("new[]"), std::string_view("delete[]")}) {
        if (word.starts_with(allocation)) {
            return leaf.size() - word.size() + allocation.size();
        }
    }
    const auto end = conversion_end(tail);
    return end == 0 ? 0 : keyword.size() + end;
}

} // namespace ulsp::analysis::search::cpp_query

#endif // ULSP_ANALYSIS_SRC_SEARCH_CPP_QUERY_NAME_HPP
