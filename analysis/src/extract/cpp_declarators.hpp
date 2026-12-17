// Reading C++ declarators and types off the syntax tree (cpp_scopes.cpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_DECLARATORS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_DECLARATORS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/query_runner.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::analysis::extract::detail {

inline std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : std::string_view(ts_node_type(node));
}

/// The fields the C and C++ readers ask for, by the grammar's names below.
enum class Field : std::uint8_t {
    argument,
    arguments,
    body,
    declarator,
    default_value,
    directive,
    field,
    function,
    left,
    name,
    operator_,
    parameters,
    path,
    right,
    type,
    value,
};

inline constexpr std::array<std::string_view, 16> kFieldNames = {
    "argument", "arguments", "body", "declarator", "default_value", "directive",
    "field",    "function",  "left", "name",       "operator",      "parameters",
    "path",     "right",     "type", "value"};

/// The node's child in `field`. tree-sitter finds a field by comparing its name
/// with each of the grammar's, so a thread asks once per grammar, not per node.
inline TSNode field_of(TSNode node, Field field) {
    thread_local const TSLanguage* grammar = nullptr;
    thread_local std::array<TSFieldId, kFieldNames.size()> ids{};
    if (const auto* of = ts_node_language(node); of != grammar) {
        std::ranges::transform(kFieldNames, ids.begin(), [&](std::string_view name) {
            return ts_language_field_id_for_name(of, name.data(),
                                                 static_cast<std::uint32_t>(name.size()));
        });
        grammar = of;
    }
    return ts_node_child_by_field_id(node, ids[static_cast<std::size_t>(field)]);
}

/// How many parameters `list` declares, when each is one written out: none for
/// `(void)`, a pack, `...` or what error recovery left.
inline std::optional<std::uint32_t> cpp_plain_parameters(TSNode list, std::string_view source) {
    std::uint32_t count = 0;
    for (std::uint32_t i = 0; i < ts_node_named_child_count(list); ++i) {
        const auto parameter = ts_node_named_child(list, i);
        if (ts_node_is_extra(parameter)) {
            continue;
        }
        const auto kind = type_of(parameter);
        const auto type = field_of(parameter, Field::type);
        const bool lone_void = ts_node_is_null(field_of(parameter, Field::declarator)) &&
                               !ts_node_is_null(type) && parse::node_text(type, source) == "void";
        if (lone_void || ts_node_has_error(parameter) ||
            (kind != "parameter_declaration" && kind != "optional_parameter_declaration")) {
            return std::nullopt;
        }
        ++count;
    }
    return count;
}

/// `using`, its `namespace` or `enum` if any, and the name: a comment may stand
/// between any two.
struct UsingParts {
    std::string_view form;
    TSNode path{};
};

inline UsingParts using_parts(TSNode node) {
    UsingParts out;
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        const auto child = ts_node_child(node, i);
        if (const auto type = type_of(child); type == "namespace" || type == "enum") {
            out.form = type;
        } else if (ts_node_is_named(child) && !ts_node_is_extra(child)) {
            out.path = child;
        }
    }
    return out;
}

struct AliasParts {
    TSNode name{};
    TSNode target{};
};

/// `namespace name = target;`: a comment may stand in it anywhere.
inline AliasParts alias_parts(TSNode node) {
    AliasParts out{field_of(node, Field::name), {}};
    for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
        const auto child = ts_node_named_child(node, i);
        if (!ts_node_is_extra(child) && !ts_node_eq(child, out.name)) {
            out.target = child;
        }
    }
    return out;
}

/// `enum class E`, `enum struct E`.
inline bool scoped_enum(TSNode node) {
    for (std::uint32_t i = 0; i < ts_node_child_count(node); ++i) {
        const auto type = type_of(ts_node_child(node, i));
        if (type == "class" || type == "struct") {
            return true;
        }
    }
    return false;
}

/// The type an argument's associated namespaces come from: empty for one with
/// none (`int`), `?` when the text does not say (`auto`). A template is spelled
/// whole: its arguments' namespaces count too.
inline std::string_view spelled_type(TSNode type, std::string_view source) {
    const auto kind = type_of(type);
    if (kind == "primitive_type" || kind == "sized_type_specifier") {
        return {};
    }
    const auto text = parse::node_text(type, source);
    if (text.ends_with('>') && (kind == "template_type" || kind == "qualified_identifier")) {
        return text;
    }
    const bool named = kind == "type_identifier" || kind == "qualified_identifier";
    return named && text.find_first_of("<> \n") == std::string_view::npos ? text : "?";
}

/// Calls `fn(name)` for each variable `declarator` declares; a function's name
/// is a definition row already, and is skipped.
template <class Fn>
void declared_variables(TSNode declarator, Fn&& fn) {
    static constexpr std::array<std::string_view, 8> wrappers{
        "init_declarator",          "pointer_declarator",    "reference_declarator",
        "array_declarator",         "attributed_declarator", "variadic_declarator",
        "parenthesized_declarator", "function_declarator"};
    for (auto node = declarator; !ts_node_is_null(node);) {
        const auto kind = type_of(node);
        if (kind == "identifier" || kind == "field_identifier") {
            fn(node);
            return;
        }
        if (kind == "structured_binding_declarator") {
            for (std::uint32_t i = 0; i < ts_node_named_child_count(node); ++i) {
                fn(ts_node_named_child(node, i));
            }
            return;
        }
        bool wrapper = false;
        for (const auto w : wrappers) {
            wrapper = wrapper || kind == w;
        }
        if (!wrapper) {
            return; // an abstract declarator, or `int X::y`
        }
        auto inner = field_of(node, Field::declarator);
        if (kind == "function_declarator" && type_of(inner) != "parenthesized_declarator") {
            return;
        }
        for (std::uint32_t i = 0; ts_node_is_null(inner) && i < ts_node_named_child_count(node);
             ++i) {
            const auto child = ts_node_named_child(node, i);
            if (type_of(child).ends_with("declarator") || type_of(child).ends_with("identifier")) {
                inner = child;
            }
        }
        node = inner;
    }
}

/// A directive the line-based reading of `#` cannot see: `%:define`, `??=if`,
/// `#def\` spliced onto the next line.
inline bool disguised_directive(std::string_view source) {
    constexpr std::string_view blank = " \t";
    const auto starts_line = [&](std::size_t at) {
        while (at > 0 && blank.find(source[at - 1]) != std::string_view::npos) {
            --at;
        }
        return at == 0 || source[at - 1] == '\n';
    };
    for (const std::string_view mark : {"%:", "?"
                                              "?="}) {
        for (auto at = source.find(mark); at != std::string_view::npos;
             at = source.find(mark, at + 1)) {
            if (starts_line(at)) {
                return true;
            }
        }
    }
    for (auto at = source.find("\\\n"); at != std::string_view::npos;
         at = source.find("\\\n", at + 1)) {
        auto begin = at;
        while (begin > 0 && source[begin - 1] >= 'a' && source[begin - 1] <= 'z') {
            --begin;
        }
        while (begin > 0 && blank.find(source[begin - 1]) != std::string_view::npos) {
            --begin;
        }
        if (begin > 0 && source[begin - 1] == '#' && starts_line(begin - 1)) {
            return true;
        }
    }
    return false;
}

} // namespace ulsp::analysis::extract::detail

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_DECLARATORS_HPP
