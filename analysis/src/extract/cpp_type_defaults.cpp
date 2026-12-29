#include "cpp_type_defaults.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "cpp_declarators.hpp"
#include "cpp_types.hpp"
#include "text_scan.hpp"

#include <algorithm>
#include <array>
#include <string>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

/// `type` without the names in `parameters`: what those are, the use says.
std::string without(std::string_view type, const std::vector<std::string_view>& parameters) {
    std::string out;
    for (std::uint32_t i = 0; i < type.size();) {
        const auto word = type.substr(i, skip_fwd(type, i, ident) - i);
        const bool head = i == 0 || type[i - 1] != ':';
        if (word.empty()) {
            out += type[i++];
            continue;
        }
        if (!head || std::ranges::find(parameters, word) == parameters.end()) {
            out += word;
        }
        i += static_cast<std::uint32_t>(word.size());
    }
    return out;
}

} // namespace

void cpp_type_defaults(TSNode declaration, std::string_view source, Span scope, CppScope kind,
                       NamespaceAliases& aliases, Interner& intern) {
    constexpr std::array<std::string_view, 5> associate_nothing{"", "void", "int", "bool", "char"};
    TSNode name{};
    for (const TSNode child : parse::named_children(declaration)) {
        if (type_of(child).ends_with("_specifier")) {
            name = field_of(child, Field::name);
        }
    }
    if (ts_node_is_null(name) || type_of(name) != "type_identifier") {
        return; // a function, an alias, a specialization
    }
    std::vector<std::string_view> parameters;
    std::uint32_t index = 0;
    for (const TSNode one : parse::named_children(field_of(declaration, Field::parameters))) {
        if (ts_node_is_extra(one)) {
            continue; // a comment
        }
        const auto type = parse::field(one, "default_type");
        if (!ts_node_is_null(type)) {
            const auto text = without(cpp_type_text(parse::node_text(type, source)), parameters);
            if (std::ranges::find(associate_nothing, text) == associate_nothing.end()) {
                aliases.name.push_back(intern("<" + std::string(parse::node_text(name, source))));
                aliases.target.push_back(intern(std::to_string(index) + " " + text));
                aliases.statement.push_back(
                    {ts_node_start_byte(declaration), ts_node_end_byte(name)});
                aliases.scope.push_back(scope);
                aliases.scope_kind.push_back(kind);
            }
        }
        for (const TSNode child : parse::named_children(one)) {
            if (type_of(child) == "type_identifier") {
                parameters.push_back(parse::node_text(child, source));
                break; // its own name; a default comes after it
            }
        }
        ++index;
    }
}

} // namespace ulsp::analysis::extract::detail
