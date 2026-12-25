#include "index/module_objects.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <algorithm>
#include <cstdint>

namespace ulsp::indexer::syntax {

using analysis::extract::name_byte;
using analysis::parse::node_text;

TSNode field(TSNode node, std::string_view name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

bool has_token(TSNode node, std::string_view token) {
    return std::ranges::any_of(analysis::parse::children(node), [&](TSNode child) {
        return !ts_node_is_named(child) && std::string_view(ts_node_type(child)) == token;
    });
}

std::string_view unquoted(std::string_view text) {
    const bool quoted = text.size() >= 2 && (text.front() == '"' || text.front() == '\'');
    return quoted ? text.substr(1, text.size() - 2) : text;
}

std::optional<std::string_view> handed_out(std::string_view left, bool lua) {
    if (lua) {
        const auto dot = left.rfind('.');
        return dot == std::string_view::npos ? std::nullopt : std::optional(left.substr(dot + 1));
    }
    if (left.starts_with("module.")) {
        left.remove_prefix(std::string_view("module.").size());
    }
    if (!left.starts_with("exports")) {
        return std::nullopt;
    }
    left.remove_prefix(std::string_view("exports").size());
    if (left.empty()) {
        return whole_module;
    }
    if (left.starts_with("[") && left.ends_with("]")) {
        return unquoted(left.substr(1, left.size() - 2));
    }
    return left.starts_with('.') ? std::optional(left.substr(1, left.find('.', 1) - 1))
                                 : std::nullopt;
}

namespace {

/// `x` of `(x)`, `x as Api`, `Object.freeze(x)`, `Object.assign(x, y)` and Lua's
/// `setmetatable(x, y)`, as written; "" for anything but a name.
std::string_view held(TSNode value, std::string_view text) {
    while (!ts_node_is_null(value)) {
        const std::string_view type = ts_node_type(value);
        if (type == "identifier") {
            return node_text(value, text);
        }
        if (type == "call_expression" || type == "function_call") {
            const auto called = node_text(ts_node_child(value, 0), text);
            if (called != "Object.freeze" && called != "Object.assign" &&
                called != "setmetatable") {
                return {};
            }
            value = field(value, "arguments");
        } else if (type != "parenthesized_expression" && type != "as_expression" &&
                   type != "satisfies_expression" && type != "expression_list") {
            return {};
        }
        value = ts_node_is_null(value) ? value : ts_node_named_child(value, 0);
    }
    return {};
}

/// Whether the file with the tree `root` hands out what its variable `name` holds as the module:
/// `module.exports = name`, `export default name`, `export { name as default }`, Lua's
/// `return name`.
bool is_handed_out(TSNode root, std::string_view name, std::string_view text, bool lua) {
    for (const TSNode statement : analysis::parse::named_children(root)) {
        const std::string_view type = ts_node_type(statement);
        TSNode value{};
        if (lua && type == "return_statement") {
            value = ts_node_named_child(statement, 0);
        } else if (type == "export_statement" &&
                   (has_token(statement, "default") || has_token(statement, "="))) {
            value = ts_node_named_child(statement, ts_node_named_child_count(statement) - 1);
        } else if (type == "export_statement") {
            const TSNode clause = ts_node_named_child(statement, 0);
            if (ts_node_is_null(clause)) {
                continue;
            }
            for (const TSNode each : analysis::parse::named_children(clause)) {
                const TSNode alias = field(each, "alias");
                if (!ts_node_is_null(alias) && node_text(alias, text) == whole_module &&
                    ts_node_is_null(field(statement, "source")) &&
                    node_text(field(each, "name"), text) == name) {
                    return true;
                }
            }
        } else if (type == "expression_statement") {
            bool module = false;
            value = ts_node_named_child(statement, 0);
            while (!ts_node_is_null(value) &&
                   std::string_view(ts_node_type(value)) == "assignment_expression") {
                module = module ||
                         handed_out(node_text(field(value, "left"), text), false) == whole_module;
                value = field(value, "right");
            }
            value = module ? value : TSNode{};
        }
        if (!ts_node_is_null(value) && held(value, text) == name) {
            return true;
        }
    }
    return false;
}

} // namespace

bool is_module(TSNode place, TSNode root, std::string_view text, bool lua) {
    if (ts_node_is_null(place)) {
        return false;
    }
    const auto written = node_text(place, text);
    if (!lua && handed_out(written, false) == whole_module) {
        return true;
    }
    return !written.empty() && written.find_first_of(".,[( \n") == std::string_view::npos &&
           is_handed_out(root, written, text, lua);
}

bool becomes_module(TSNode value, TSNode root, std::string_view text, bool lua) {
    for (TSNode up = analysis::parse::parent_of(value); !ts_node_is_null(up);
         value = up, up = analysis::parse::parent_of(up)) {
        const std::string_view type = ts_node_type(up);
        if (type == "export_statement") {
            return has_token(up, "default") || has_token(up, "=");
        }
        if (type == "return_statement") {
            return lua && std::string_view(ts_node_type(analysis::parse::parent_of(up))) == "chunk";
        }
        if (type == "variable_declarator") {
            return is_module(field(up, "name"), root, text, lua);
        }
        if (type == "assignment_expression" || type == "assignment_statement") {
            const TSNode left = lua ? ts_node_named_child(up, 0) : field(up, "left");
            if (ts_node_eq(left, value)) {
                return false;
            }
            if (is_module(left, root, text, lua)) {
                return true;
            }
            continue; // `module.exports = api = { .. }`
        }
        if (type == "arguments") {
            const TSNode first = ts_node_named_child(up, 0);
            up = analysis::parse::parent_of(up);
            const auto called = node_text(ts_node_child(up, 0), text);
            if (called == "Object.assign" && !ts_node_eq(first, value) &&
                is_module(first, root, text, lua)) {
                return true;
            }
            if (called != "Object.assign" && called != "Object.freeze" &&
                (called != "setmetatable" || !ts_node_eq(first, value))) {
                return false;
            }
            continue;
        }
        if (type != "parenthesized_expression" && type != "as_expression" &&
            type != "satisfies_expression" && type != "expression_list") {
            return false;
        }
    }
    return false;
}

std::string_view holder_of(TSNode value, std::string_view text, bool lua) {
    TSNode up = analysis::parse::parent_of(value);
    while (!ts_node_is_null(up) && (std::string_view(ts_node_type(up)) == "as_expression" ||
                                    std::string_view(ts_node_type(up)) == "satisfies_expression" ||
                                    std::string_view(ts_node_type(up)) == "expression_list")) {
        up = analysis::parse::parent_of(up);
    }
    const std::string_view type = ts_node_is_null(up) ? "" : ts_node_type(up);
    const TSNode name = type == "variable_declarator"           ? field(up, "name")
                        : lua && type == "assignment_statement" ? ts_node_named_child(up, 0)
                                                                : TSNode{};
    const auto written = ts_node_is_null(name) ? std::string_view{} : node_text(name, text);
    return std::ranges::all_of(written, name_byte) ? written : std::string_view{};
}

} // namespace ulsp::indexer::syntax
