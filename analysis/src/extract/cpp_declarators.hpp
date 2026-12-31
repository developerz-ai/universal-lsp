// Reading C++ declarators and types off the syntax tree (cpp_scopes.cpp).
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_DECLARATORS_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_DECLARATORS_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"

#include <tree_sitter/api.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace ulsp::analysis::extract::detail {

using parse::type_of;

/// The fields the C and C++ readers ask for, by the grammar's names below.
enum class Field : std::uint8_t {
    argument,
    arguments,
    body,
    condition,
    declarator,
    default_value,
    directive,
    field,
    function,
    left,
    member,
    name,
    operator_,
    parameters,
    path,
    right,
    scope,
    type,
    value,
};

inline constexpr std::array<std::string_view, 19> kFieldNames = {
    "argument", "arguments", "body",  "condition", "declarator", "default_value", "directive",
    "field",    "function",  "left",  "member",    "name",       "operator",      "parameters",
    "path",     "right",     "scope", "type",      "value"};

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
    for (const TSNode parameter : parse::named_children(list)) {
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
    for (const TSNode child : parse::children(node)) {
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
    for (const TSNode child : parse::named_children(node)) {
        if (!ts_node_is_extra(child) && !ts_node_eq(child, out.name)) {
            out.target = child;
        }
    }
    return out;
}

struct MacroHead {
    TSNode name{};
    TSNode parameters{};
};

/// `#define name(parameters)`. A comment in the text that goes on behind it puts the head in
/// an error, and a word behind the comment in its place (plugins/c/queries/facts.scm).
inline MacroHead macro_head(TSNode define) {
    if (const TSNode error = ts_node_named_child(define, 0); type_of(error) == "ERROR") {
        const TSNode name = ts_node_named_child(error, 0);
        const TSNode parameters = ts_node_named_child(error, 1);
        if (type_of(name) == "identifier" && type_of(parameters) == "preproc_params") {
            return {name, parameters};
        }
    }
    return {field_of(define, Field::name), field_of(define, Field::parameters)};
}

/// `enum class E`, `enum struct E`.
inline bool scoped_enum(TSNode node) {
    for (const TSNode child : parse::children(node)) {
        if (const auto type = type_of(child); type == "class" || type == "struct") {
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

/// `friend` is said in front of `declarator`, below what begins at `outer`.
inline bool befriended(TSNode declarator, std::uint32_t outer) {
    for (auto up = parse::parent_of(declarator);
         !ts_node_is_null(up) && ts_node_start_byte(up) > outer; up = parse::parent_of(up)) {
        if (type_of(up) == "friend_declaration") {
            return true;
        }
    }
    return false;
}

/// What declares the parameters of `operator const T*() const`, behind the `*` and `&` that are
/// its type's; null where error recovery left none.
inline TSNode conversion_function(TSNode conversion) {
    auto node = field_of(conversion, Field::declarator);
    while (type_of(node) == "abstract_pointer_declarator" ||
           type_of(node) == "abstract_reference_declarator") {
        const auto inner = field_of(node, Field::declarator);
        node = ts_node_is_null(inner) ? parse::last_named_child(node) : inner;
    }
    return type_of(node) == "abstract_function_declarator" ? node : TSNode{};
}

/// Where the name `operator const T*` ends: in front of its parameters.
inline std::uint32_t conversion_end(TSNode conversion, std::string_view source) {
    const auto function = conversion_function(conversion);
    const auto parameters =
        ts_node_is_null(function) ? function : field_of(function, Field::parameters);
    auto end =
        ts_node_is_null(parameters) ? ts_node_end_byte(conversion) : ts_node_start_byte(parameters);
    const auto last = source.substr(0, end).find_last_not_of(" \t\r\n");
    return last == std::string_view::npos ? end : static_cast<std::uint32_t>(last + 1);
}

/// The function whose body follows `declarator`, however many `*`, `&` and parentheses are
/// between (`T* f() {}`, `int (*f())(int) {}`); any other node, or one with no body, is itself.
/// A conversion (`Till::operator bool() {}`) is a declarator too.
inline TSNode function_of(TSNode declarator) {
    const auto kind = type_of(declarator);
    const bool conversion = kind == "operator_cast" || kind == "qualified_identifier";
    if (kind != "function_declarator" && !conversion) {
        return declarator;
    }
    auto up = parse::parent_of(declarator);
    while (type_of(up).ends_with("_declarator")) {
        up = parse::parent_of(up);
    }
    return type_of(up) == "function_definition" ? up : declarator;
}

/// What `declarator` declares, `*`, `&`, `[]`, parentheses and an initializer taken off: a name
/// or `[a, b]`. Null for a function's name, except a typedef's, and for `int X::y`.
inline TSNode declared_by(TSNode declarator) {
    static constexpr std::array<std::string_view, 8> wrappers{
        "init_declarator",          "pointer_declarator",    "reference_declarator",
        "array_declarator",         "attributed_declarator", "variadic_declarator",
        "parenthesized_declarator", "function_declarator"};
    const auto names = [](TSNode node) {
        const auto kind = type_of(node);
        return kind == "identifier" || kind == "field_identifier";
    };
    for (auto node = declarator; !ts_node_is_null(node);) {
        const auto kind = type_of(node);
        if (names(node) || kind == "type_identifier" || kind == "structured_binding_declarator") {
            return node;
        }
        if (std::ranges::find(wrappers, kind) == wrappers.end()) {
            return {}; // an abstract declarator, or `int X::y`
        }
        auto inner = field_of(node, Field::declarator);
        if (ts_node_is_null(inner)) {
            for (const TSNode child : parse::named_children(node)) {
                if (type_of(child).ends_with("declarator") ||
                    type_of(child).ends_with("identifier")) {
                    inner = child;
                    break;
                }
            }
        }
        if (kind == "function_declarator" &&
            (names(inner) || (type_of(inner) == "parenthesized_declarator" &&
                              names(ts_node_named_child(inner, 0))))) {
            return {}; // `int f(int)`, `int (f)(int)`; `int (*f)(int)` is a variable
        }
        node = inner;
    }
    return {};
}

/// The one name `declarator` declares (declared_by), or null.
inline TSNode declared_name(TSNode declarator) {
    const auto declared = declared_by(declarator);
    return type_of(declared) == "structured_binding_declarator" ? TSNode{} : declared;
}

/// `it` of C23's `auto it = get();`, which the grammar reads as a variable without a name of a type
/// `it`; else `name`.
inline TSNode c_declared(TSNode name, TSNode type) {
    const bool missing = ts_node_start_byte(name) == ts_node_end_byte(name);
    return missing && type_of(type) == "type_identifier" ? type : name;
}

/// Calls `fn(name)` for each variable `declarator` declares.
template <class Fn>
void declared_variables(TSNode declarator, Fn&& fn) {
    const auto declared = declared_by(declarator);
    if (type_of(declared) == "structured_binding_declarator") {
        for (const TSNode child : parse::named_children(declared)) {
            fn(child);
        }
    } else if (!ts_node_is_null(declared)) {
        fn(declared);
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
