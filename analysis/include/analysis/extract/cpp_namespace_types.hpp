// A closed namespace surface for the same-file using-directive lookup.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_NAMESPACE_TYPES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_NAMESPACE_TYPES_HPP

#include "analysis/extract/file_facts.hpp"

namespace ulsp::analysis::extract::detail {

inline bool cpp_node_is(TSNode node, std::string_view type) {
    return !ts_node_is_null(node) && ts_node_type(node) == type;
}

inline bool cpp_closed_namespace(TSNode scope, Span directive, unsigned depth = 0) {
    if (ts_node_is_null(scope) || depth == 32) {
        return false;
    }
    for (std::uint32_t i = 0; i < ts_node_named_child_count(scope); ++i) {
        const TSNode item = ts_node_named_child(scope, i);
        const std::string_view type = ts_node_type(item);
        if (type == "namespace_definition") {
            const auto name = ts_node_child_by_field_name(item, "name", 4);
            // Inline and nested namespace specifiers are outside this proof.
            if ((!ts_node_is_null(name) && !cpp_node_is(name, "namespace_identifier")) ||
                cpp_node_is(ts_node_child(item, 0), "inline") ||
                !cpp_closed_namespace(ts_node_child_by_field_name(item, "body", 4), directive,
                                      depth + 1)) {
                return false;
            }
        } else if (type == "using_declaration") {
            if (Span{ts_node_start_byte(item), ts_node_end_byte(item)} != directive) {
                return false;
            }
        } else if (type != "class_specifier" && type != "struct_specifier" &&
                   type != "function_definition" && type != "comment") {
            // Includes aliases, unindexed declarations and preprocessor nodes.
            return false;
        }
    }
    return true;
}

inline void cpp_namespace_type_sites(FileFacts& facts, TSNode root, std::string_view source) {
    auto& directives = facts.namespace_directives;
    if (facts.language != "cpp" || directives.size() != 1 || facts.partial || facts.syntax_errors ||
        // Even a preprocessor statement inside a function or class may change
        // the namespace surface. Reject all directive spellings and splices.
        source.find_first_of("#\\") != std::string_view::npos ||
        source.find("%:") != std::string_view::npos ||
        source.find("?"
                    "?=") != std::string_view::npos ||
        !cpp_closed_namespace(root, directives.statement.front())) {
        return;
    }
    const auto scope = directives.scope.front();
    const TSNode list = ts_node_named_descendant_for_byte_range(root, scope.begin, scope.end);
    if (!cpp_node_is(list, "translation_unit") && !cpp_node_is(list, "declaration_list")) {
        return;
    }
    for (std::uint32_t r = 0; r < facts.refs.size(); ++r) {
        const auto at = facts.refs.range[r].bytes;
        if (facts.refs.context[r] != RefContext::type ||
            at.begin < directives.statement.front().end || at.begin < scope.begin ||
            at.end > scope.end) {
            continue;
        }
        const auto type = ts_node_named_descendant_for_byte_range(root, at.begin, at.end);
        if (!cpp_node_is(type, "type_identifier")) {
            continue;
        }
        const auto parameter = ts_node_parent(type);
        if (!cpp_node_is(parameter, "parameter_declaration") ||
            !ts_node_eq(type, ts_node_child_by_field_name(parameter, "type", 4))) {
            continue;
        }
        const auto parameters = ts_node_parent(parameter);
        const auto declarator = ts_node_parent(parameters);
        const auto function = ts_node_parent(declarator);
        // Use the first parameter of a free function declared directly in the
        // directive's scope. Earlier parameters and members can hide a type.
        if (cpp_node_is(parameters, "parameter_list") &&
            ts_node_eq(parameter, ts_node_named_child(parameters, 0)) &&
            cpp_node_is(declarator, "function_declarator") &&
            cpp_node_is(ts_node_child_by_field_name(declarator, "declarator", 10), "identifier") &&
            cpp_node_is(function, "function_definition") &&
            ts_node_eq(list, ts_node_parent(function))) {
            directives.signature_types.push_back(r);
        }
    }
}

} // namespace ulsp::analysis::extract::detail

namespace ulsp::analysis::extract {

/// A C++ namespace alias declaration: `namespace alias = original;`.
struct NamespaceAlias {
    Sid alias_name = 0;  // e.g. "fs"
    Sid target_name = 0; // e.g. "std::filesystem"
    Span range = {};
};

/// An inline namespace: `inline namespace v1 { ... }`.
struct InlineNamespace {
    Sid outer_name = 0;  // e.g. "a"
    Sid inline_name = 0; // e.g. "v1"
    Span range = {};
};

/// A using-declaration of a class member: `using Base::f;`.
struct ClassUsingDeclaration {
    Sid target_name = 0; // e.g. "Base::f"
    Span range = {};
    std::uint32_t scope = 0; // owning class definition row
};

/// A using-enum declaration: `using enum E;`.
struct UsingEnum {
    Sid enum_name = 0; // e.g. "E"
    Span range = {};
    std::uint32_t scope = 0; // scope where it appears
};

/// A block-scope using directive/declaration.
struct BlockUsing {
    Sid namespace_name = 0; // empty for using-declaration (using x::y;)
    Span statement_range = {};
    Span scope_range = {};       // the block it belongs to
    bool is_declaration = false; // using x::y; vs using namespace x;
};

/// C++ fact kinds for the new namespace constructs.
enum class CppNamespaceFactKind : std::uint8_t {
    NamespaceAlias = 0,
    InlineNamespace = 1,
    ClassUsingDeclaration = 2,
    UsingEnum = 3,
    BlockUsing = 4,
};

} // namespace ulsp::analysis::extract

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_NAMESPACE_TYPES_HPP
