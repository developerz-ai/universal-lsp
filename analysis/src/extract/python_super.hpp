// Python's `super()`: the class after the one around, not a value whose type is unknown.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_PYTHON_SUPER_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_PYTHON_SUPER_HPP

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <tree_sitter/api.h>

#include <string_view>

namespace ulsp::analysis::extract::detail {

/// `name` is the `save` of `super().save`, or of `super(Child, self).save` in the class
/// `around`: past another class the search starts elsewhere.
inline bool of_python_super(TSNode name, std::string_view around, std::string_view source) {
    const auto type = [](TSNode node) {
        return ts_node_is_null(node) ? std::string_view{} : std::string_view(ts_node_type(node));
    };
    const auto access = parse::parent_of(name);
    const auto call =
        type(access) == "attribute" ? ts_node_child_by_field_name(access, "object", 6) : TSNode{};
    if (type(call) != "call" ||
        parse::node_text(ts_node_child_by_field_name(call, "function", 8), source) != "super") {
        return false;
    }
    const auto arguments = parse::named_children(ts_node_child_by_field_name(call, "arguments", 9));
    return arguments.size() == 0 ||
           (arguments.size() == 2 && !around.empty() &&
            parse::node_text(
                ts_node_named_child(ts_node_child_by_field_name(call, "arguments", 9), 0),
                source) == around);
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_PYTHON_SUPER_HPP
