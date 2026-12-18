#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_TYPE_PATHS_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_TYPE_PATHS_HPP

#include <algorithm>
#include <ranges>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

inline bool cpp_fundamental_type(std::string_view name) {
    return name == "void" || name == "bool" || name == "char" || name == "char8_t" ||
           name == "char16_t" || name == "char32_t" || name == "wchar_t" || name == "short" ||
           name == "int" || name == "long" || name == "signed" || name == "unsigned" ||
           name == "float" || name == "double" || name == "__int128";
}

/// The paths a type spells: `std::vector` and `app::X` of `std::vector<app::X>`.
inline std::vector<std::string_view> cpp_names_in(std::string_view type) {
    const auto part = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
               c == '_';
    };
    std::vector<std::string_view> out;
    for (std::size_t i = 0; i < type.size();) {
        if (type.substr(i).starts_with("/*") || type.substr(i).starts_with("//")) {
            const bool line = type[i + 1] == '/';
            const auto end = type.find(line ? "\n" : "*/", i + 2);
            if (end == std::string_view::npos) {
                break;
            }
            i = end + (line ? 1 : 2);
            continue;
        }
        auto end = i;
        if (type.substr(i).starts_with("::"))
            end += 2;
        while (end < type.size() && part(type[end])) {
            ++end;
        }
        if (end > i && (type[i] < '0' || type[i] > '9')) {
            for (;;) {
                auto next = end;
                const auto skip = [&] {
                    while (next < type.size()) {
                        if (type.substr(next).starts_with("/*") ||
                            type.substr(next).starts_with("//")) {
                            const bool line = type[next + 1] == '/';
                            const auto close = type.find(line ? "\n" : "*/", next + 2);
                            next = close == type.npos ? type.size() : close + (line ? 1 : 2);
                        } else if (std::string_view(" \t\r\n\f\v").find(type[next]) != type.npos) {
                            ++next;
                        } else
                            break;
                    }
                };
                skip();
                if (!type.substr(next).starts_with("::"))
                    break;
                next += 2;
                skip();
                const auto start = next;
                while (next < type.size() && part(type[next]))
                    ++next;
                if (next == start)
                    break;
                end = next;
            }
            out.push_back(type.substr(i, end - i));
        }
        i = std::max(end, i + 1);
    }
    return out;
}

inline std::string cpp_normalize_path(std::string_view path) {
    std::string out;
    for (std::size_t i = 0; i < path.size();) {
        if (path.substr(i).starts_with("/*") || path.substr(i).starts_with("//")) {
            const bool line = path[i + 1] == '/';
            const auto end = path.find(line ? "\n" : "*/", i + 2);
            i = end == path.npos ? path.size() : end + (line ? 1 : 2);
        } else if (std::string_view(" \t\r\n\f\v").find(path[i]) != path.npos) {
            ++i;
        } else
            out += path[i++];
    }
    return out;
}

/// The first name in a type after its elaborated-type and cv qualifiers.
inline std::string_view cpp_type_name(std::string_view text) {
    const auto names = cpp_names_in(text);
    const auto first = std::ranges::find_if(names, [](std::string_view word) {
        return word != "const" && word != "volatile" && word != "struct" && word != "class" &&
               word != "enum" && word != "union" && word != "typename";
    });
    return first == names.end() ? std::string_view{} : *first;
}

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_CPP_TYPE_PATHS_HPP
