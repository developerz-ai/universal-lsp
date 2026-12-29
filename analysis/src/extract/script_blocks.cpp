#include "script_blocks.hpp"

#include "analysis/extract/block_scopes.hpp"
#include "analysis/extract/code_words.hpp"
#include "analysis/extract/type_hints.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "collector_nodes.hpp"
#include "import_scopes.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

using parse::type_of;

/// What declares its name where it stands, `open = () => 1` of `const open = () => 1` too. Not
/// `load = () => 1` alone, whose name is a variable's of further out, nor the function of an
/// object's key, which has no bare name.
bool declares(Text type) {
    static constexpr std::array declarations{
        Text{"function_declaration"},       Text{"generator_function_declaration"},
        Text{"function_signature"},         Text{"class_declaration"},
        Text{"abstract_class_declaration"}, Text{"interface_declaration"},
        Text{"type_alias_declaration"},     Text{"enum_declaration"},
        Text{"variable_declarator"}};
    return std::ranges::find(declarations, type) != declarations.end();
}

/// `later(function open() {})`, `[class Till {}]`: a value, whose name is seen in it alone.
bool names_itself(Text type) {
    return type == "function_expression" || type == "generator_function" || type == "class";
}

bool is_function(Text type) {
    static constexpr std::array functions{
        Text{"arrow_function"},     Text{"function_expression"},
        Text{"generator_function"}, Text{"function_declaration"},
        Text{"method_definition"},  Text{"generator_function_declaration"}};
    return std::ranges::find(functions, type) != functions.end();
}

/// `for (let open = () => 1;;) { }` has its own names, which its body sees.
bool is_block(Text type) {
    return type == "statement_block" || type == "switch_body" || type == "for_statement";
}

/// `namespace shop { }`, `declare module "bun" { }`, `declare global { }`: what it declares is seen
/// by whoever may name it.
bool is_open(Text type) {
    return type == "internal_module" || type == "module" || type == "ambient_declaration";
}

/// `window` of `(window as any)`.
TSNode unwrapped(TSNode value) {
    static constexpr std::array wrappers{Text{"parenthesized_expression"}, Text{"as_expression"},
                                         Text{"satisfies_expression"}, Text{"non_null_expression"}};
    while (std::ranges::find(wrappers, type_of(value)) != wrappers.end()) {
        value = ts_node_named_child(value, 0);
    }
    return value;
}

/// `open = ..` of `var open = exports.open = function () {}`, for the assignment in it: a variable
/// of the name that the object's member has, which is given the same. Null: there is none.
TSNode same_variable(TSNode assignment, Text source) {
    const auto member = parse::field(assignment, "left");
    if (type_of(member) != "member_expression") {
        return TSNode{};
    }
    const auto name = parse::node_text(parse::field(member, "property"), source);
    const auto named = [&](TSNode node, Text part) {
        return parse::node_text(parse::field(node, part), source) == name;
    };
    auto up = parse::parent_of(assignment);
    for (; type_of(up) == "assignment_expression" || type_of(up) == "parenthesized_expression";
         up = parse::parent_of(up)) {
        if (named(up, "left")) {
            return up;
        }
    }
    return type_of(up) == "variable_declarator" && named(up, "name") ? up : TSNode{};
}

} // namespace

std::string given_object(TSNode item, Text source) {
    constexpr Text module = "module.exports";
    auto assigned = item;
    if (type_of(item) != "assignment_expression") { // `module.exports = { open() {} }`
        const auto object = parse::parent_of(item);
        assigned = type_of(object) == "object" ? parse::parent_of(object) : TSNode{};
        const bool all = type_of(assigned) == "assignment_expression" &&
                         parse::node_text(parse::field(assigned, "left"), source) == module;
        return std::string(all ? kExports : Text{});
    }
    const auto left = parse::field(assigned, "left");
    if (type_of(left) != "member_expression") {
        return {}; // `open = () => 1` gives a variable its value
    }
    const auto on = unwrapped(parse::field(left, "object"));
    const auto object = ts_node_is_null(on) ? kUndecided : parse::node_text(on, source);
    const bool path = std::ranges::all_of(
        object, [](char c) { return name_byte(c) || c == '.' || c == '$' || c == '#'; });
    const std::string known(object == module ? kExports : path ? object : kUndecided);
    return ts_node_is_null(same_variable(item, source)) ? known : kVariableToo + known;
}

ScriptBlocks::ScriptBlocks(std::string_view language, std::string_view source)
    : source_(source), scripts_(holds_scripts(language)), hoisted_(language == "javascript") {}

Span ScriptBlocks::around(TSNode item, TSNode owner) {
    const auto type = scripts_ ? type_of(item) : Text{};
    if (names_itself(type)) {
        return span_of(item);
    }
    if (type == "assignment_expression") {
        const auto variable = same_variable(item, source_);
        return declares(type_of(variable)) ? around(variable, owner) : Span{};
    }
    if (!declares(type)) {
        return {};
    }
    const bool of_function = type_of(parse::parent_of(item)) == "variable_declaration" ||
                             (hoisted_ && type.ends_with("function_declaration"));
    for (auto up = parse::parent_of(item); !ts_node_is_null(up); up = parse::parent_of(up)) {
        if (!ts_node_is_null(owner) && ts_node_eq(up, owner)) {
            return {};
        }
        if (!is_block(type_of(up))) {
            continue;
        }
        const auto holder = type_of(parse::parent_of(up));
        if (!of_function || is_function(holder) || is_open(holder) ||
            holder == "class_static_block") {
            return seen_in(up, owner);
        }
    }
    return {};
}

Span ScriptBlocks::seen_in(TSNode block, TSNode owner) {
    const auto [at, fresh] = known_.try_emplace(block.id);
    if (!fresh) {
        return at->second;
    }
    const auto holder = parse::parent_of(block);
    if (is_open(type_of(holder))) {
        return {};
    }
    // The definition's own body: `function run() { }`, `const run = () => { }`. A function further
    // in may be one of several: `const all = [() => { }, () => { }]`, `load().then(() => { })`.
    const auto body_of = is_function(type_of(holder)) ? parse::parent_of(holder) : TSNode{};
    for (const TSNode node : {holder, body_of}) {
        if (!ts_node_is_null(owner) && !ts_node_is_null(node) && ts_node_eq(node, owner)) {
            return {};
        }
    }
    return at->second = span_of(block);
}

} // namespace ulsp::analysis::extract::detail
