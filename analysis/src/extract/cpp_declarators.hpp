// Reading C++ declarators and types off the syntax tree (cpp_scopes.cpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_DECLARATORS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_DECLARATORS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/query_runner.hpp"

#include <tree_sitter/api.h>

#include <array>
#include <cstdint>
#include <string_view>

namespace ulsp::analysis::extract::detail {

inline std::string_view type_of(TSNode node) {
    return ts_node_is_null(node) ? std::string_view{} : std::string_view(ts_node_type(node));
}

inline TSNode field_of(TSNode node, std::string_view field) {
    return ts_node_child_by_field_name(node, field.data(),
                                       static_cast<std::uint32_t>(field.size()));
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

/// The branch an `#if`, `#elif` or `#else` node opens: up to the next one, or
/// to the `#endif`, which is in none.
inline Span cpp_branch(TSNode node) {
    auto end = ts_node_end_byte(node);
    if (const auto next = field_of(node, "alternative"); !ts_node_is_null(next)) {
        end = ts_node_start_byte(next);
    } else if (const auto count = ts_node_child_count(node); count != 0) {
        const auto last = ts_node_child(node, count - 1);
        end = type_of(last) == "#endif" ? ts_node_start_byte(last) : end;
    }
    return {ts_node_start_byte(node), end};
}

/// The type an argument's associated namespaces come from: empty for one with
/// none (`int`), `?` when the text does not say (`auto`, a template, whose
/// arguments' namespaces count too).
inline std::string_view spelled_type(TSNode type, std::string_view source) {
    const auto kind = type_of(type);
    if (kind == "primitive_type" || kind == "sized_type_specifier") {
        return {};
    }
    const auto text = parse::node_text(type, source);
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
        auto inner = field_of(node, "declarator");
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

/// `#ifndef X` / `#define X` around everything but comments.
inline TSNode include_guard(TSNode root, std::string_view source) {
    TSNode guard{};
    for (std::uint32_t i = 0; i < ts_node_named_child_count(root); ++i) {
        const auto child = ts_node_named_child(root, i);
        if (type_of(child) == "comment") {
            continue;
        }
        if (!ts_node_is_null(guard) || type_of(child) != "preproc_ifdef") {
            return {};
        }
        guard = child;
    }
    if (ts_node_is_null(guard) || type_of(ts_node_child(guard, 0)) != "#ifndef" ||
        !ts_node_is_null(field_of(guard, "alternative"))) {
        return {};
    }
    const auto define = ts_node_named_child(guard, 1);
    const auto same = [&](TSNode a, TSNode b) {
        return !ts_node_is_null(a) && !ts_node_is_null(b) &&
               parse::node_text(a, source) == parse::node_text(b, source);
    };
    return type_of(define) == "preproc_def" &&
                   same(field_of(guard, "name"), field_of(define, "name"))
               ? guard
               : TSNode{};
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
