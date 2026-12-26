// `::` paths as text (cpp_lookup.cpp, cpp_declarations.cpp).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_PATHS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_PATHS_HPP

#include "analysis/extract/operator_names.hpp"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

inline std::string cpp_join(std::string_view scope, std::string_view name) {
    std::string out(scope);
    if (!out.empty()) {
        out += "::";
    }
    out += name;
    return out;
}

/// `a::b` -> `a`; `a` -> ""; `a::operator b::c` -> `a`.
inline std::string_view cpp_parent(std::string_view path) {
    path = path.substr(0, extract::operator_in(path));
    const auto cut = path.rfind("::");
    return cut == std::string_view::npos ? std::string_view{} : path.substr(0, cut);
}

/// `scope` is `path` or encloses it.
inline bool cpp_encloses(std::string_view scope, std::string_view path) {
    return scope.empty() || (path.starts_with(scope) &&
                             (path.size() == scope.size() || path.substr(scope.size(), 2) == "::"));
}

/// The innermost scope enclosing both.
inline std::string_view cpp_common(std::string_view a, std::string_view b) {
    while (!cpp_encloses(a, b)) {
        a = cpp_parent(a);
    }
    return a;
}

/// The paths a type spells: `std::vector` and `app::X` of `std::vector<app::X>`.
/// What `sizeof(...)`, `alignof(...)` and `noexcept(...)` hold is part of a
/// value (`Box<sizeof(N::T)>`): no type of the one spelled.
inline std::vector<std::string_view> cpp_names_in(std::string_view type) {
    const auto part = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_' || c == ':';
    };
    std::vector<std::string_view> out;
    for (std::size_t i = 0; i < type.size();) {
        auto end = i;
        while (end < type.size() && part(type[end])) {
            ++end;
        }
        const auto word = type.substr(i, end - i);
        if (word == "sizeof" || word == "alignof" || word == "noexcept") {
            end = std::min(type.find_first_not_of(" .", end), type.size()); // `sizeof...(Ts)`
            for (int depth = 0; end < type.size(); ++end) {
                depth += type[end] == '(' ? 1 : type[end] == ')' ? -1 : 0;
                if (depth <= 0) {
                    end += depth == 0 && type[end] == ')' ? 1U : 0U;
                    break;
                }
            }
        } else if (end > i && (type[i] < '0' || type[i] > '9')) {
            out.push_back(word);
        }
        i = std::max(end, i + 1);
    }
    return out;
}

/// `Box<T>::get` -> `Box::get`: a template's members are looked up by its name.
inline std::string cpp_untemplated(std::string_view path) {
    if (path.find('<') == std::string_view::npos) {
        return std::string(path);
    }
    std::string out;
    int depth = 0;
    int parentheses = 0; // `X<(a > b)>`: what is in them closes no list
    for (const char c : path) {
        parentheses += depth > 0 && c == '(' ? 1 : 0;
        depth += c == '<' && parentheses == 0 ? 1 : 0;
        if (depth == 0) {
            out += c;
        }
        depth -= c == '>' && depth > 0 && parentheses == 0 ? 1 : 0;
        parentheses -= parentheses > 0 && c == ')' ? 1 : 0;
    }
    return out;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_PATHS_HPP
