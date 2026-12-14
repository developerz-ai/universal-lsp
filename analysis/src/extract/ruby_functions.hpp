// Ruby: the methods of a module that the module itself answers to, which is
// what `module_function` and `extend self` say. `Utils.escape` calls one of
// them; any other `def escape` in there waits for an includer.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_RUBY_FUNCTIONS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_RUBY_FUNCTIONS_HPP

#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"

#include <algorithm>
#include <memory_resource>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace ulsp::analysis::extract::detail {

/// Adds where each exposed `def` of the body of `module` starts. One walk of
/// the body: `module_function` alone holds for the defs after it, up to the
/// next bare visibility word.
inline void ruby_module_functions(TSNode module, std::string_view source,
                                  std::pmr::unordered_set<std::uint32_t>& exposed) {
    const auto field = [](TSNode node, std::string_view name) {
        return ts_node_child_by_field_name(node, name.data(),
                                           static_cast<std::uint32_t>(name.size()));
    };
    const auto body = field(module, "body");
    if (ts_node_is_null(body)) {
        return;
    }

    struct Method {
        std::string_view name;
        std::uint32_t at;
    };

    std::vector<Method> methods;
    std::unordered_set<std::string_view> named;
    bool following = false;
    bool every = false;
    parse::TreeCursor cursor(body);
    for (bool more = ts_tree_cursor_goto_first_child(cursor.get()); more;
         more = ts_tree_cursor_goto_next_sibling(cursor.get())) {
        const auto node = cursor.node();
        const std::string_view type = ts_node_type(node);
        if (type == "method") {
            methods.push_back(
                {parse::node_text(field(node, "name"), source), ts_node_start_byte(node)});
            if (following) {
                exposed.insert(ts_node_start_byte(node));
            }
            continue;
        }
        const bool call = type == "call" && ts_node_is_null(field(node, "receiver"));
        if (!call && type != "identifier") {
            continue;
        }
        const auto word = parse::node_text(call ? field(node, "method") : node, source);
        const auto arguments = call ? field(node, "arguments") : TSNode{};
        const auto count = ts_node_is_null(arguments) ? 0U : ts_node_named_child_count(arguments);
        if (count == 0) {
            following = word == "module_function" ||
                        (following && word != "public" && word != "protected" && word != "private");
        }
        for (std::uint32_t i = 0; i < count; ++i) {
            const auto argument = ts_node_named_child(arguments, i);
            const std::string_view kind = ts_node_type(argument);
            if (word == "extend") {
                every = every || kind == "self";
            } else if (word == "module_function" && kind == "method") {
                exposed.insert(ts_node_start_byte(argument));
            } else if (word == "module_function" && (kind == "simple_symbol" || kind == "string")) {
                auto name = parse::node_text(argument, source);
                name.remove_prefix(1); // `:name`, `"name"`
                name.remove_suffix(kind == "string" ? 1 : 0);
                named.insert(name);
            }
        }
    }
    for (const auto& method : methods) {
        if (every || named.contains(method.name)) {
            exposed.insert(method.at);
        }
    }
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_RUBY_FUNCTIONS_HPP
