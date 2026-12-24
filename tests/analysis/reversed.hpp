// A program with its declarations in the opposite order: the members of each class, and what
// stands at the top of the file. For the languages where a name is known in all of its scope,
// both say the same.
#ifndef ULSP_TESTS_ANALYSIS_REVERSED_HPP
#define ULSP_TESTS_ANALYSIS_REVERSED_HPP

#include "analysis/parse/children.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "support.hpp"

#include <algorithm>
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
                 "namespace_declaration"}};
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
    if (language == "java") {
        return &java;
    }
    if (language == "csharp") {
        return &csharp;
    }
    if (language == "kotlin") {
        return &kotlin;
    }
    return language == "swift" ? &swift : nullptr;
}

/// `text`, a program of `language`, with each run of movable declarations in reverse; what may
/// not move stays where it is. A comment goes with the declaration it stands before.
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
            bool wall; // C#'s `namespace Shop;`: what follows is in it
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
            if (kind.find("comment") != std::string_view::npos) {
                const auto end = ts_node_end_byte(child);
                if (!parts.empty() && !commented &&
                    text.substr(parts.back().end, end - parts.back().end).find('\n') ==
                        std::string::npos) {
                    parts.back().text += text.substr(parts.back().end, end - parts.back().end);
                    parts.back().end = end; // `int size; // in metres`
                    continue;
                }
                comment = commented ? comment : ts_node_start_byte(child);
                commented = true;
                continue;
            }
            const bool moves = body && kinds.contains(kind);
            const auto begin = ts_node_start_byte(child);
            const auto from = commented && moves ? comment : begin;
            parts.push_back({from, ts_node_end_byte(child), moves,
                             kind == "file_scoped_namespace_declaration",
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
