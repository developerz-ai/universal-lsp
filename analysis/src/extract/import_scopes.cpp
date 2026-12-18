// Where an import's names are visible, and what the module calls them.
#include "import_scopes.hpp"

#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "collector_nodes.hpp"

#include <algorithm>
#include <array>
#include <span>
#include <string_view>
#include <vector>

namespace ulsp::analysis::extract::detail {
namespace {

using Text = std::string_view;

Text type_of(TSNode node) {
    return ts_node_is_null(node) ? Text{} : Text(ts_node_type(node));
}

TSNode field(TSNode node, Text name) {
    return ts_node_child_by_field_name(node, name.data(), static_cast<std::uint32_t>(name.size()));
}

/// The nodes of a language an import stays inside of, and from where in them.
struct Blocks {
    std::span<const Text> types;
    bool from_statement; // what stands before it does not see it
};

bool script(Text language) {
    static constexpr std::array scripts{Text{"javascript"}, Text{"typescript"}, Text{"tsx"},
                                        Text{"vue"},        Text{"svelte"},     Text{"astro"},
                                        Text{"html"}};
    return std::ranges::find(scripts, language) != scripts.end();
}

/// JavaScript's `var` belongs to its function, or to the whole script: no block holds
/// it. A TypeScript `namespace N { }` (or `module N { }`) compiles to a function, so
/// it holds its own.
Span function_of(TSNode statement) {
    static constexpr std::array functions{Text{"arrow_function"},
                                          Text{"class_static_block"},
                                          Text{"function"},
                                          Text{"function_declaration"},
                                          Text{"function_expression"},
                                          Text{"generator_function"},
                                          Text{"generator_function_declaration"},
                                          Text{"internal_module"},
                                          Text{"method_definition"},
                                          Text{"module"}};
    for (auto up = parse::parent_of(statement); !ts_node_is_null(up); up = parse::parent_of(up)) {
        if (std::ranges::find(functions, type_of(up)) != functions.end()) {
            return {ts_node_start_byte(up), ts_node_end_byte(up)};
        }
    }
    return {};
}

Blocks blocks_of(Text language) {
    static constexpr std::array elixir{Text{"do_block"},    Text{"else_block"},
                                       Text{"after_block"}, Text{"rescue_block"},
                                       Text{"catch_block"}, Text{"stab_clause"}};
    static constexpr std::array rust{Text{"block"}, Text{"declaration_list"}};
    static constexpr std::array script_blocks{Text{"statement_block"}, Text{"switch_body"}};
    static constexpr std::array block{Text{"block"}};
    static constexpr std::array zig{Text{"block"}, Text{"struct_declaration"},
                                    Text{"union_declaration"}, Text{"enum_declaration"},
                                    Text{"opaque_declaration"}};
    static constexpr std::array godot{Text{"body"}, Text{"match_body"}, Text{"class_body"}};
    if (language == "elixir") {
        return {elixir, true};
    }
    if (language == "lua" || language == "luau") {
        return {block, true};
    }
    if (language == "rust") {
        return {rust, false};
    }
    if (language == "python") {
        return {block, false};
    }
    if (language == "zig") {
        return {zig, false};
    }
    if (language == "gdscript") {
        return {godot, false};
    }
    if (script(language)) {
        return {script_blocks, false};
    }
    return {{}, false};
}

/// The names a Python import binds: `pkg` of `import pkg.sub`, `m` of `import x as m`,
/// `f` of `from x import f`.
std::vector<Text> python_bound(TSNode statement, Text source) {
    std::vector<Text> out;
    const auto from = field(statement, "module_name");
    for (std::uint32_t i = 0; i < ts_node_named_child_count(statement); ++i) {
        const auto name = ts_node_named_child(statement, i);
        if (!ts_node_is_null(from) && ts_node_eq(name, from)) {
            continue;
        }
        if (type_of(name) == "aliased_import") {
            out.push_back(parse::node_text(field(name, "alias"), source));
        } else if (type_of(name) == "dotted_name") {
            out.push_back(parse::node_text(ts_node_named_child(name, 0), source));
        }
    }
    return out;
}

/// Python: `global` or `nonlocal` (the statement's type) of one of `names` in the
/// body of one function or class, nested functions and classes left out; empty for none.
Text python_declared(TSNode body, std::span<const Text> names, Text source) {
    for (std::uint32_t i = 0; i < ts_node_named_child_count(body); ++i) {
        const auto child = ts_node_named_child(body, i);
        const auto is = type_of(child);
        if (is == "function_definition" || is == "class_definition" ||
            is == "decorated_definition") {
            continue;
        }
        if (is == "global_statement" || is == "nonlocal_statement") {
            for (std::uint32_t k = 0; k < ts_node_named_child_count(child); ++k) {
                const auto declared = parse::node_text(ts_node_named_child(child, k), source);
                if (std::ranges::find(names, declared) != names.end()) {
                    return is;
                }
            }
        } else if (const auto inner = python_declared(child, names, source); !inner.empty()) {
            return inner;
        }
    }
    return {};
}

} // namespace

Span visible_span(TSNode statement, Text language, Text source) {
    if (script(language) && type_of(statement) == "variable_declaration") {
        return function_of(statement);
    }
    // `for (let x = ...;;)`: the loop's own, not the block's it stands in.
    if (const auto loop = parse::parent_of(statement);
        script(language) && type_of(loop) == "for_statement") {
        return {ts_node_start_byte(loop), ts_node_end_byte(loop)};
    }
    const auto blocks = blocks_of(language);
    if (blocks.types.empty()) {
        return {};
    }
    std::vector<Text> names; // Python's, read at its first function or class
    bool nonlocal = false;
    for (auto up = parse::parent_of(statement); !ts_node_is_null(up); up = parse::parent_of(up)) {
        if (std::ranges::find(blocks.types, type_of(up)) == blocks.types.end()) {
            continue;
        }
        if (language == "python") { // an `if` or a `try` is no scope
            const auto around = type_of(parse::parent_of(up));
            if (around != "function_definition" && (around != "class_definition" || nonlocal)) {
                continue;
            }
            // `global f` binds the module's `f`; `nonlocal f` the function's around.
            names = names.empty() ? python_bound(statement, source) : names;
            const auto declared = python_declared(up, names, source);
            if (declared == "global_statement") {
                return {};
            }
            nonlocal = declared == "nonlocal_statement";
            if (nonlocal) {
                continue;
            }
        }
        return {ts_node_start_byte(blocks.from_statement ? statement : up), ts_node_end_byte(up)};
    }
    return blocks.from_statement ? Span{ts_node_start_byte(statement), kNone} : Span{};
}

Text exported_name(TSNode name, Text source) {
    const auto parent = parse::parent_of(name);
    const auto around = type_of(parent);
    const auto is = type_of(name);
    const bool renamed = around == "import_specifier" || around == "export_specifier" ||
                         (around == "aliased_import" &&
                          type_of(parse::parent_of(parent)) == "import_from_statement");
    TSNode from{};
    if (renamed) {
        from = field(parent, "name");
    } else if (is == "shorthand_property_identifier_pattern" ||
               (around == "import_from_statement" && is != "wildcard_import")) {
        from = name;
    } else if (const auto key = around == "pair_pattern" ? field(parent, "key") : TSNode{};
               type_of(key) == "property_identifier") {
        from = key;
    }
    // `default` stays: which definition that is, the module alone says.
    return ts_node_is_null(from) ? Text{} : parse::node_text(from, source);
}

} // namespace ulsp::analysis::extract::detail
