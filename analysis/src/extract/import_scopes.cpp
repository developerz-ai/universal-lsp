// Where an import's names are visible, and what the module calls them.
#include "import_scopes.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "collector_nodes.hpp"
#include "text_scan.hpp"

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
    static constexpr std::array scala{Text{"template_body"}, Text{"block"}, Text{"indented_block"},
                                      Text{"case_clause"}};
    if (language == "scala") {
        return {scala, true};
    }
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
    if (holds_scripts(language)) {
        return {script_blocks, false};
    }
    return {{}, false};
}

} // namespace

bool holds_scripts(Text language) {
    static constexpr std::array scripts{Text{"javascript"}, Text{"typescript"}, Text{"tsx"},
                                        Text{"vue"},        Text{"svelte"},     Text{"astro"},
                                        Text{"html"}};
    return std::ranges::find(scripts, language) != scripts.end();
}

Text PythonDeclarations::declared(TSNode body, Text name) {
    auto [at, fresh] = by_body_.try_emplace(body.id);
    if (fresh) {
        read(body, at->second);
    }
    const auto found = at->second.find(name);
    return found == at->second.end() ? Text{} : found->second;
}

// One walk of the body, on a cursor (a body nests as deep as its expressions do),
// over everything but the functions and classes in it: theirs are their own.
void PythonDeclarations::read(TSNode body, Names& out) const {
    parse::TreeCursor cursor(body);
    for (bool more = ts_tree_cursor_goto_first_child(cursor.get()); more;) {
        const auto node = cursor.node();
        const auto is = type_of(node);
        if (is == "global_statement" || is == "nonlocal_statement") {
            for (const TSNode name : parse::named_children(node)) {
                out.try_emplace(parse::node_text(name, source_), is);
            }
        }
        const bool inside = is != "function_definition" && is != "class_definition" &&
                            is != "decorated_definition" && is != "global_statement" &&
                            is != "nonlocal_statement";
        more = inside && ts_tree_cursor_goto_first_child(cursor.get());
        while (!more && !ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return;
            }
        }
        more = true;
    }
}

Span visible_span(TSNode statement, Text language, PythonDeclarations& python, Text name) {
    if (holds_scripts(language) && type_of(statement) == "variable_declaration") {
        return function_of(statement);
    }
    // `for (let x = ...;;)`: the loop's own, not the block's it stands in.
    if (const auto loop = parse::parent_of(statement);
        holds_scripts(language) && type_of(loop) == "for_statement") {
        return {ts_node_start_byte(loop), ts_node_end_byte(loop)};
    }
    const auto blocks = blocks_of(language);
    if (blocks.types.empty()) {
        return {};
    }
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
            const auto declared = name.empty() ? Text{} : python.declared(up, name);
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
    const bool rest = blocks.from_statement && language != "scala"; // there the whole file
    return rest ? Span{ts_node_start_byte(statement), kNone} : Span{};
}

/// `Till` of Solidity's `{Till as Box}`, asked at `Box`. Off the text: the node around it has all
/// the names of the statement, and to look among them for each is quadratic.
static Text solidity_name(TSNode alias, Text source) {
    const auto as = skip_back(source, ts_node_start_byte(alias), space);
    if (!source.substr(0, as).ends_with("as")) {
        return {};
    }
    const auto end = skip_back(source, as - 2, space);
    const auto begin = skip_back(source, end, ident);
    return source.substr(begin, end - begin);
}

Text exported_name(TSNode name, Text source) {
    const auto parent = parse::parent_of(name);
    const auto around = type_of(parent);
    const auto is = type_of(name);
    const bool renamed = around == "import_specifier" || around == "export_specifier" ||
                         (around == "aliased_import" &&
                          type_of(parse::parent_of(parent)) == "import_from_statement");
    if (around == "namespace_import" || around == "namespace_export") {
        return kWholeModule; // `import * as ns`, `export * as ns from`
    }
    if (around == "import_directive") {
        return solidity_name(name, source);
    }
    TSNode from{};
    if (renamed) {
        from = field(parent, "name");
    } else if (is == "default") { // `export default till`, `export default class Till {}`
        const auto value = field(parent, "value");
        from = ts_node_is_null(value) ? field(field(parent, "declaration"), "name") : value;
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
