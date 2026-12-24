#include "cpp_macro_use.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <cstdint>

namespace ulsp::analysis::extract::detail {

bool cpp_macro_use(TSNode name, std::string_view source) {
    const auto type = [](TSNode n) { return std::string_view(ts_node_type(n)); };
    const auto field = [](TSNode n, std::string_view of) {
        return ts_node_child_by_field_name(n, of.data(), static_cast<std::uint32_t>(of.size()));
    };
    const auto declarator = type(name) == "identifier" ? parse::parent_of(name) : TSNode{};
    if (ts_node_is_null(declarator) || type(declarator) != "function_declarator" ||
        type(parse::last_named_child(declarator)) == "trailing_return_type") {
        return false;
    }
    const auto declaration = parse::parent_of(declarator);
    if (type(declaration) != "declaration" || !ts_node_is_null(field(declaration, "type"))) {
        return false;
    }
    auto up = parse::parent_of(declaration);
    while (!ts_node_is_null(up) && type(up) != "field_declaration_list" &&
           type(up) != "declaration_list") {
        up = parse::parent_of(up); // `template <...>`, an `#if`
    }
    if (ts_node_is_null(up) || type(up) == "declaration_list") {
        return true;
    }
    auto cls = field(parse::parent_of(up), "name");
    while (!ts_node_is_null(cls) && type(cls) != "type_identifier") { // `X<T>`, `a::X`
        cls = field(cls, "name");
    }
    return ts_node_is_null(cls) || parse::node_text(cls, source) != parse::node_text(name, source);
}

bool cpp_befriended(TSNode name) {
    const auto type = [](TSNode n) { return std::string_view(ts_node_type(n)); };
    auto up = parse::parent_of(name);
    while (!ts_node_is_null(up) && type(up) != "declaration") {
        if (!type(up).ends_with("_declarator") && type(up) != "qualified_identifier") {
            return false; // a body, a parameter
        }
        up = parse::parent_of(up);
    }
    return !ts_node_is_null(up) && type(parse::parent_of(up)) == "friend_declaration";
}

} // namespace ulsp::analysis::extract::detail
