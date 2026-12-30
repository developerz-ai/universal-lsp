// A member that is named with nothing before it, where the grammar says of what: C#'s
// `new Till { Level = 1 }`, PHP's `use Opens { open as start; }`. The word alone reads as the
// variable or the type of that name around it.
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "index/name_syntax.hpp"
#include "index/workspace_words.hpp"

namespace ulsp::indexer {

using analysis::parse::field;
using analysis::parse::node_text;
using analysis::parse::parent_of;
using analysis::parse::type_of;
using Kind = NamePlace::Kind;

namespace {

bool first_of(TSNode parent, TSNode node) {
    return ts_node_start_byte(parent) == ts_node_start_byte(node);
}

/// `Level` of `new Till { Level = 1 }`, `new() { Level = 1 }`, `till with { Level = 1 }`, and of an
/// object that is of no type: `new { Level = 1 }`, `new { Level }`.
std::optional<NamePlace> in_braces(std::string_view text, TSNode name) {
    const TSNode parent = parent_of(name);
    const auto above = type_of(parent);
    if (above == "with_initializer" && first_of(parent, name)) {
        return NamePlace{Kind::key, {}, false};
    }
    if (above == "anonymous_object_creation_expression") {
        return projected(text, name) ? std::nullopt
                                     : std::optional(NamePlace{Kind::other_name, {}, false});
    }
    const TSNode braces = parent_of(parent);
    if (above != "assignment_expression" || !first_of(parent, name) ||
        type_of(braces) != "initializer_expression") {
        return std::nullopt;
    }
    const TSNode made = parent_of(braces);
    const TSNode type =
        type_of(made) == "object_creation_expression" ? field(made, "type") : TSNode{};
    return NamePlace{Kind::key, ts_node_is_null(type) ? std::string_view{} : node_text(type, text),
                     false};
}

/// `open` of `use Opens { open as start; }`: a method of the one trait, or of any of several.
std::optional<NamePlace> of_a_trait(std::string_view text, TSNode name) {
    const TSNode clause = parent_of(name);
    if (type_of(clause) != "use_as_clause" || !first_of(clause, name)) {
        return std::nullopt;
    }
    const TSNode statement = parent_of(parent_of(clause));
    std::string_view trait;
    for (const TSNode each : analysis::parse::named_children(statement)) {
        if (const auto type = type_of(each); type == "name" || type == "qualified_name") {
            trait = trait.empty() ? node_text(each, text) : "?";
        }
    }
    return NamePlace{Kind::member, trait.empty() ? "?" : trait, false};
}

} // namespace

std::optional<NamePlace> named_in_a_clause(std::string_view text, TSNode name,
                                           std::string_view language) {
    return language == "csharp" ? in_braces(text, name)
           : language == "php"  ? of_a_trait(text, name)
                                : std::nullopt;
}

std::optional<std::string_view> given_bare(std::string_view text, TSNode name,
                                           std::string_view language) {
    if (language == "rust") {
        return type_of(parent_of(name)) == "token_tree" ? std::optional(std::string_view{})
                                                        : std::nullopt;
    }
    if (speech(language) != speech("c")) {
        return std::nullopt;
    }
    for (TSNode above = parent_of(name); !ts_node_is_null(above); above = parent_of(above)) {
        const auto type = type_of(above);
        if (type == "argument_list") {
            const TSNode called = field(parent_of(above), "function");
            return type_of(called) == "identifier" ? std::optional(node_text(called, text))
                                                   : std::nullopt;
        }
        if (type.ends_with("_statement") || type.ends_with("declaration")) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

bool projected(std::string_view text, TSNode name) {
    if (type_of(parent_of(name)) != "anonymous_object_creation_expression") {
        return false;
    }
    const auto after = text.find_first_not_of(" \t\r\n", ts_node_end_byte(name));
    return after == std::string_view::npos || text[after] != '=';
}

} // namespace ulsp::indexer
