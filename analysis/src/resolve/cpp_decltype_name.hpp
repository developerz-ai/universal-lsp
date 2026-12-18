#ifndef ULSP_ANALYSIS_SRC_RESOLVE_CPP_DECLTYPE_NAME_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_CPP_DECLTYPE_NAME_HPP

#include "analysis/grammars.hpp"
#include "analysis/parse/parser_pool.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {

// Only collect identifier and scope tokens. Comments and whitespace between them
// are trivia, while all other syntax must remain an unknown expression.
inline bool cpp_decltype_name_tokens(TSNode node, std::string_view source, std::string& result) {
    const std::string_view kind = ts_node_type(node);
    if (kind == "comment")
        return true;
    if (kind == "identifier" || kind == "namespace_identifier" || kind == "::") {
        result.append(source.substr(ts_node_start_byte(node),
                                    ts_node_end_byte(node) - ts_node_start_byte(node)));
        return true;
    }
    if (kind != "qualified_identifier")
        return false;
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i)
        if (!cpp_decltype_name_tokens(ts_node_child(node, i), source, result))
            return false;
    return true;
}

inline std::optional<std::string> cpp_decltype_name(std::string_view expression) {
    const auto* grammar = find_grammar("cpp");
    if (!grammar)
        return std::nullopt;
    const std::string source = "void f() { " + std::string(expression) + "; }";
    auto tree = parse::parse({grammar->language, source, nullptr, {}}, {});
    if (!tree || ts_node_has_error(ts_tree_root_node(tree.value().get())))
        return std::nullopt;
    auto node = ts_tree_root_node(tree.value().get());
    node = ts_node_named_child(node, 0); // function_definition
    node = ts_node_child_by_field_name(node, "body", 4);
    node = ts_node_named_child(node, 0); // expression_statement
    if (ts_node_named_child_count(node) != 1)
        return std::nullopt;
    std::string result;
    if (!cpp_decltype_name_tokens(ts_node_named_child(node, 0), source, result) || result.empty())
        return std::nullopt;
    return result;
}

} // namespace ulsp::analysis::resolve

#endif
