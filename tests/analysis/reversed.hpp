// A program with its declarations in the opposite order: the members of each class, and what
// stands at the top of the file. For the languages where a name is known in all of its scope,
// both say the same.
#ifndef ULSP_TESTS_ANALYSIS_REVERSED_HPP
#define ULSP_TESTS_ANALYSIS_REVERSED_HPP

#include "analysis/parse/children.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "support.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace ulsp::analysis::test {

/// The declarations of a grammar that may change places, by where they stand.
struct Movable {
    std::set<std::string_view> bodies;
    std::set<std::string_view> members; // in a body
    std::set<std::string_view> file;    // at the top of the file
    /// What nothing crosses, for what stands after it is read by it.
    std::set<std::string_view> walls = {};
};

inline parse::TreeHandle parsed(const parse::Language& language, const std::string& text) {
    return parse::parse({.language = language.ts_language(),
                         .bytes = text,
                         .old_tree = nullptr,
                         .included_ranges = {}},
                        {})
        .value();
}

inline const Movable* movable(std::string_view language) {
    static const Movable java{
        .bodies = {"class_body", "interface_body", "enum_body_declarations"},
        .members = {"method_declaration", "constructor_declaration", "field_declaration",
                    "constant_declaration", "class_declaration", "interface_declaration",
                    "enum_declaration", "record_declaration", "annotation_type_declaration"},
        .file = {"class_declaration", "interface_declaration", "enum_declaration",
                 "record_declaration", "annotation_type_declaration"}};
    static const Movable csharp{
        .bodies = {"declaration_list"},
        .members = {"method_declaration", "constructor_declaration", "field_declaration",
                    "property_declaration", "event_field_declaration", "indexer_declaration",
                    "operator_declaration", "delegate_declaration", "class_declaration",
                    "struct_declaration", "interface_declaration", "enum_declaration",
                    "record_declaration", "namespace_declaration"},
        .file = {"class_declaration", "struct_declaration", "interface_declaration",
                 "enum_declaration", "record_declaration", "delegate_declaration",
                 "namespace_declaration"},
        .walls = {"file_scoped_namespace_declaration"}}; // what follows is in it
    static const Movable kotlin{.bodies = {"class_body"},
                                .members = {"function_declaration", "property_declaration",
                                            "class_declaration", "object_declaration",
                                            "companion_object", "secondary_constructor",
                                            "type_alias"},
                                .file = {"function_declaration", "property_declaration",
                                         "class_declaration", "object_declaration", "type_alias"}};
    // A property at the top of a file may be a statement of main.swift.
    static const Movable swift{
        .bodies = {"class_body", "enum_class_body", "protocol_body"},
        .members = {"function_declaration", "init_declaration", "deinit_declaration",
                    "property_declaration", "class_declaration", "protocol_declaration",
                    "typealias_declaration", "subscript_declaration",
                    "protocol_function_declaration", "protocol_property_declaration"},
        .file = {"function_declaration", "class_declaration", "protocol_declaration",
                 "typealias_declaration"}};
    static const Movable go{.bodies = {},
                            .members = {},
                            .file = {"function_declaration", "method_declaration",
                                     "type_declaration", "const_declaration", "var_declaration"}};
    // A `macro_rules!` is known from where it stands on, and a call of one may write items.
    static const Movable rust{
        .bodies = {"declaration_list"},
        .members = {"function_item", "function_signature_item", "const_item", "static_item",
                    "type_item", "associated_type", "struct_item", "enum_item", "union_item",
                    "trait_item", "impl_item", "mod_item"},
        .file = {"function_item", "const_item", "static_item", "type_item", "struct_item",
                 "enum_item", "union_item", "trait_item", "impl_item", "mod_item"},
        .walls = {"macro_definition", "macro_invocation", "expression_statement"}};
    static const Movable php{
        .bodies = {"declaration_list", "enum_declaration_list"},
        .members = {"method_declaration", "property_declaration", "const_declaration",
                    "use_declaration", "class_declaration", "interface_declaration",
                    "trait_declaration", "enum_declaration", "function_definition"},
        .file = {"class_declaration", "interface_declaration", "trait_declaration",
                 "enum_declaration", "function_definition"},
        .walls = {"namespace_definition"}};
    // An overload stands right before the next one: a class that has some keeps its order there.
    static const Movable script{
        .bodies = {"class_body"},
        .members = {"method_definition", "public_field_definition", "field_definition",
                    "abstract_method_signature", "index_signature", "class_static_block"},
        .file = {"function_declaration", "generator_function_declaration", "class_declaration",
                 "abstract_class_declaration", "interface_declaration", "type_alias_declaration",
                 "enum_declaration"},
        .walls = {"method_signature", "function_signature"}};
    static const std::map<std::string_view, const Movable*> all{
        {"java", &java},  {"csharp", &csharp},    {"kotlin", &kotlin}, {"swift", &swift},
        {"go", &go},      {"rust", &rust},        {"php", &php},       {"typescript", &script},
        {"tsx", &script}, {"javascript", &script}};
    const auto found = all.find(language);
    return found == all.end() ? nullptr : found->second;
}

/// `text`, a program of `language`, with each run of movable declarations in reverse; what may
/// not move stays where it is. A comment or an attribute goes with the declaration it stands
/// before.
inline std::string reversed(const parse::Language& language, const std::string& text) {
    const auto* rules = movable(language.id());
    if (rules == nullptr) {
        throw core::InvariantError("test::reversed", "no rules for " + std::string(language.id()),
                                   "add its declarations to movable()");
    }
    const auto tree = parsed(language, text);
    const auto written = [&](auto&& self, TSNode node) -> std::string {
        struct Part {
            std::uint32_t begin, end;
            bool moves;
            bool wall;
            std::string text;
        };
        const std::string_view type = ts_node_type(node);
        const bool file = ts_node_is_null(ts_node_parent(node));
        const auto& kinds = file ? rules->file : rules->members;
        const bool body = file || rules->bodies.contains(type);
        std::vector<Part> parts;
        std::uint32_t comment = 0; // where the comments before the next declaration begin
        bool commented = false;
        for (const TSNode child : parse::children(node)) {
            const std::string_view kind = ts_node_type(child);
            // Of what follows: `#[derive(Debug)]`, `@Input()`.
            const bool before = kind.find("comment") != std::string_view::npos ||
                                kind == "attribute_item" || (body && kind == "decorator");
            if (before || (body && kind == ";")) {
                const auto end = ts_node_end_byte(child);
                if (!parts.empty() && !commented &&
                    text.substr(parts.back().end, end - parts.back().end).find('\n') ==
                        std::string::npos) {
                    parts.back().text += text.substr(parts.back().end, end - parts.back().end);
                    parts.back().end = end; // `int size; // in metres`
                    continue;
                }
                if (!before) {
                    continue;
                }
                comment = commented ? comment : ts_node_start_byte(child);
                commented = true;
                continue;
            }
            const auto exported = ts_node_child_by_field_name(child, "declaration", 11);
            const bool moves = body && (kinds.contains(kind) ||
                                        (kind == "export_statement" && !ts_node_is_null(exported) &&
                                         kinds.contains(ts_node_type(exported))));
            const auto begin = ts_node_start_byte(child);
            const auto from = commented && moves ? comment : begin;
            parts.push_back({from, ts_node_end_byte(child), moves, rules->walls.contains(kind),
                             text.substr(from, begin - from) + self(self, child)});
            commented = false;
        }
        std::vector<std::string*> movers;
        const auto turn = [&movers] {
            for (std::size_t i = 0; i < movers.size() / 2; ++i) {
                std::swap(*movers[i], *movers[movers.size() - 1 - i]);
            }
            movers.clear();
        };
        for (auto& p : parts) {
            if (p.wall) {
                turn();
            } else if (p.moves) {
                movers.push_back(&p.text);
            }
        }
        turn();
        std::string out;
        auto at = ts_node_start_byte(node);
        for (const auto& p : parts) {
            out += text.substr(at, p.begin - at) + p.text;
            at = p.end;
        }
        return out + text.substr(at, ts_node_end_byte(node) - at);
    };
    const auto root = ts_tree_root_node(tree.get());
    return text.substr(0, ts_node_start_byte(root)) + written(written, root) +
           text.substr(ts_node_end_byte(root));
}

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_REVERSED_HPP
