#include "script_blocks.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "collector_nodes.hpp"
#include "import_scopes.hpp"

#include <algorithm>
#include <array>
#include <string_view>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

Text type_of(TSNode node) {
    return ts_node_is_null(node) ? Text{} : Text(ts_node_type(node));
}

/// What declares its name where it stands. Not `load = () => 1`, whose name is a variable's of
/// further out, nor the function of an object's key, which has no bare name.
bool declares(Text type) {
    static constexpr std::array declarations{
        Text{"function_declaration"},       Text{"generator_function_declaration"},
        Text{"function_signature"},         Text{"class_declaration"},
        Text{"abstract_class_declaration"}, Text{"interface_declaration"},
        Text{"type_alias_declaration"},     Text{"enum_declaration"},
        Text{"lexical_declaration"},        Text{"variable_declaration"}};
    return std::ranges::find(declarations, type) != declarations.end();
}

bool is_function(Text type) {
    static constexpr std::array functions{
        Text{"arrow_function"},     Text{"function_expression"},
        Text{"generator_function"}, Text{"function_declaration"},
        Text{"method_definition"},  Text{"generator_function_declaration"}};
    return std::ranges::find(functions, type) != functions.end();
}

bool is_block(Text type) {
    return type == "statement_block" || type == "switch_body";
}

/// `namespace shop { }`, `declare module "bun" { }`, `declare global { }`: what it declares is seen
/// by whoever may name it.
bool is_open(Text type) {
    return type == "internal_module" || type == "module" || type == "ambient_declaration";
}

} // namespace

ScriptBlocks::ScriptBlocks(std::string_view language)
    : scripts_(holds_scripts(language)), hoisted_(language == "javascript") {}

Span ScriptBlocks::around(TSNode item, TSNode owner) {
    const auto type = scripts_ ? type_of(item) : Text{};
    if (!declares(type)) {
        return {};
    }
    const bool of_function =
        type == "variable_declaration" || (hoisted_ && type.ends_with("function_declaration"));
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
