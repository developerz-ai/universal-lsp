// `::` paths as text (cpp_lookup.cpp, cpp_declarations.cpp).
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_PATHS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_PATHS_HPP

#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {

inline std::string cpp_join(std::string_view scope, std::string_view name) {
    std::string out(scope);
    if (!out.empty()) {
        out += "::";
    }
    out += name;
    return out;
}

/// `a::b` -> `a`; `a` -> "".
inline std::string_view cpp_parent(std::string_view path) {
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
