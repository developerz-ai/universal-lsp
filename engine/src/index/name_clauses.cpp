// A member that is named with nothing before it, where the grammar says of what: C#'s
// `new Till { Level = 1 }`, PHP's `use Opens { open as start; }`. The word alone reads as the
// variable or the type of that name around it.
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "index/name_syntax.hpp"
#include "index/workspace_words.hpp"

#include <algorithm>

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

/// What the grammar calls the next thing that `step` comes to from `node`, past the comments.
template <class Step>
std::string_view beside(TSNode node, Step step) {
    for (node = step(node); !ts_node_is_null(node); node = step(node)) {
        if (const auto type = type_of(node); type != "comment") {
            return type;
        }
    }
    return {};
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
        return beside(name, ts_node_next_sibling) == "="
                   ? std::optional(NamePlace{Kind::other_name, {}, false})
                   : std::nullopt;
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

bool may_be_shorthand(std::string_view text, std::uint32_t begin, std::size_t length) {
    constexpr std::string_view space = " \t\r\n";
    const auto before =
        begin == 0 ? std::string_view::npos : text.find_last_not_of(space, begin - 1);
    const auto after = text.find_first_not_of(space, begin + length);
    if (before == std::string_view::npos || after == std::string_view::npos) {
        return false;
    }
    const auto code = text.substr(0, before + 1);
    const bool below = text.substr(before, begin - before).find('\n') != std::string_view::npos;
    const auto line = below ? code.substr(code.rfind('\n') + 1) : std::string_view{}; // npos + 1
    const bool opens = code.back() == '{' || code.back() == ',' || code.ends_with("*/") ||
                       line.find("//") != std::string_view::npos;
    return opens && std::string_view("},=/").find(text[after]) != std::string_view::npos;
}

bool shorthand_in_a_macro(std::string_view text, TSNode name) {
    const TSNode braces = parent_of(name);
    if (type_of(name) != "identifier" || type_of(braces) != "token_tree" ||
        type_of(ts_node_child(braces, 0)) != "{") {
        return false;
    }
    const TSNode literal = ts_node_prev_sibling(braces);
    const auto type = node_text(literal, text);
    const auto low = [](char c) { return c >= 'a' && c <= 'z'; };
    const auto before = beside(name, ts_node_prev_sibling);
    const auto after = beside(name, ts_node_next_sibling);
    // `if n == MOST { w }` is a block.
    return type_of(literal) == "identifier" && type.front() >= 'A' && type.front() <= 'Z' &&
           (type.size() == 1 || std::ranges::any_of(type, low)) &&
           (before == "{" || before == ",") && (after == "}" || after == ",");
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

bool may_be_projected(std::string_view text, std::uint32_t begin, std::size_t length) {
    constexpr std::string_view space = " \t\r\n";
    const auto before = text.substr(0, begin).find_last_not_of(space);
    const auto after = text.find_first_not_of(space, begin + length);
    return before != std::string_view::npos && after != std::string_view::npos &&
           std::string_view("./").find(text[before]) != std::string_view::npos && // or a comment's
           std::string_view("},/").find(text[after]) != std::string_view::npos;
}

std::optional<std::uint32_t> projected(TSNode name) {
    TSNode read = name;
    for (TSNode up = parent_of(read);; up = parent_of(up)) { // `till?.Level`, `till.Box.Level`
        const auto type = type_of(up);
        if ((type != "member_access_expression" && type != "member_binding_expression" &&
             type != "conditional_access_expression") ||
            ts_node_end_byte(up) != ts_node_end_byte(read)) {
            break;
        }
        read = up;
    }
    const bool its = type_of(parent_of(read)) == "anonymous_object_creation_expression" &&
                     beside(read, ts_node_next_sibling) != "=" &&
                     beside(read, ts_node_prev_sibling) != "=";
    return its ? std::optional(ts_node_start_byte(read)) : std::nullopt;
}

} // namespace ulsp::indexer
