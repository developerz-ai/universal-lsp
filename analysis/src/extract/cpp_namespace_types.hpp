// A closed namespace surface for the same-file using-directive lookup.
#ifndef ULSP_ANALYSIS_SRC_EXTRACT_CPP_NAMESPACE_TYPES_HPP
#define ULSP_ANALYSIS_SRC_EXTRACT_CPP_NAMESPACE_TYPES_HPP

#include "analysis/extract/file_facts.hpp"
#include "analysis/parse/query_runner.hpp"
#include "interner.hpp"

#include <algorithm>
#include <memory_resource>
#include <vector>

namespace ulsp::analysis::extract::detail {

inline bool cpp_node_is(TSNode node, std::string_view type) {
    return !ts_node_is_null(node) && ts_node_type(node) == type;
}

// A plain `#include` is followed by the resolver's include closure, so it does
// not hide a namespace surface. Other directive spellings can. Keep this a
// whole-source check: a conditional or macro anywhere can change which names
// the translation unit sees.
inline bool cpp_only_plain_includes(std::string_view source) {
    for (std::size_t pos = 0; pos <= source.size();) {
        const auto newline = source.find('\n', pos);
        const auto line = source.substr(
            pos, newline == std::string_view::npos ? std::string_view::npos : newline - pos);
        std::size_t i = 0;
        while (i < line.size() && (line[i] == ' ' || line[i] == '\t' || line[i] == '\r')) {
            ++i;
        }
        if (i < line.size() && line[i] == '#') {
            ++i;
            while (i < line.size() && (line[i] == ' ' || line[i] == '\t')) {
                ++i;
            }
            constexpr std::string_view kInclude = "include";
            if (line.substr(i, kInclude.size()) != kInclude) {
                return false;
            }
            i += kInclude.size();
            if (i >= line.size() ||
                (line[i] != ' ' && line[i] != '\t' && line[i] != '"' && line[i] != '<')) {
                return false; // `#include_next` and other lookalikes
            }
        }
        if (newline == std::string_view::npos) {
            break;
        }
        pos = newline + 1;
    }
    return true;
}

/// A file whose preprocessor surface is not transparent to its includer.
/// Includes are resolved through the include closure; anything else (a macro
/// definition, an #undef, a conditional, a splice, a digraph) can change which
/// names or signatures the includer sees. This is the same conservative rule
/// the same-file lookup already uses to decide whether it can certify a type.
inline bool cpp_preproc_sensitive(std::string_view source) {
    // Line splices, digraphs and trigraphs can hide a directive from the
    // line-based scan, so treat them as unsafe as well.
    return !cpp_only_plain_includes(source) || source.find('\\') != std::string_view::npos ||
           source.find("%:") != std::string_view::npos ||
           source.find("?"
                       "?=") != std::string_view::npos;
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
        } else if (type == "preproc_include" && cpp_node_is(scope, "translation_unit")) {
            // File-scope includes are resolved through the include closure.
            continue;
        } else if (type != "class_specifier" && type != "struct_specifier" &&
                   type != "function_definition" && type != "comment") {
            // Includes aliases, unindexed declarations and preprocessor nodes.
            return false;
        }
    }
    return true;
}

/// Member using-declarations carry their own name and position: unlike a
/// using-directive they bind at the declaration site, so a later declaration
/// of the same name must not change what this row means.
inline void cpp_using_declarations(FileFacts& facts, TSNode root, std::string_view source) {
    auto& rows = facts.using_declarations;
    if (facts.language != "cpp" || facts.partial || facts.syntax_errors) {
        return;
    }
    Interner intern(facts.strings, std::pmr::get_default_resource());
    std::vector<TSNode> stack{root};
    // Deduplicate a keyword capture (@import) and a tree hit for one statement.
    std::vector<Span> recorded;
    while (!stack.empty()) {
        const TSNode node = stack.back();
        stack.pop_back();
        if (!cpp_node_is(node, "using_declaration")) {
            for (std::uint32_t i = ts_node_named_child_count(node); i-- > 0;) {
                stack.push_back(ts_node_named_child(node, i));
            }
            continue;
        }
        // The grammar carries an unnamed `using` keyword first, then optionally
        // a `namespace` or `enum` keyword, then the qualified identifier.
        // We only want member using-declarations (using A::B;), not:
        // - using namespace A; (using_directive, separate query)
        // - using enum A::B; (enum keyword present)
        // - using Alias = Type; (alias_declaration, separate node type)
        if (ts_node_child_count(node) >= 3) {
            TSNode second_child = ts_node_child(node, 1);
            if (!ts_node_is_null(second_child) && ts_node_is_named(second_child) == false) {
                const char* child_type = ts_node_type(second_child);
                if (strcmp(child_type, "enum") == 0) {
                    // Skip 'using enum' forms
                    for (std::uint32_t i = ts_node_named_child_count(node); i-- > 0;) {
                        stack.push_back(ts_node_named_child(node, i));
                    }
                    continue;
                }
            }
        }
        const TSNode qualified = ts_node_named_child(node, 0);
        if (!cpp_node_is(qualified, "qualified_identifier")) {
            continue;
        }
        TSNode scope = ts_node_parent(node);
        while (!ts_node_is_null(scope) && !cpp_node_is(scope, "compound_statement") &&
               !cpp_node_is(scope, "declaration_list") &&
               !cpp_node_is(scope, "field_declaration_list") &&
               !cpp_node_is(scope, "translation_unit")) {
            scope = ts_node_parent(scope);
        }
        const Span statement{ts_node_start_byte(node), ts_node_end_byte(node)};
        if (ts_node_is_null(scope) || ts_node_start_byte(scope) > statement.begin ||
            statement.end > ts_node_end_byte(scope)) {
            continue;
        }
        if (std::find(recorded.begin(), recorded.end(), statement) != recorded.end()) {
            continue;
        }
        recorded.push_back(statement);
        rows.name.push_back(intern(parse::node_text(qualified, source)));
        rows.statement.push_back(statement);
        rows.scope.push_back({ts_node_start_byte(scope), ts_node_end_byte(scope)});
    }
}

inline void cpp_namespace_type_sites(FileFacts& facts, TSNode root, std::string_view source) {
    auto& directives = facts.namespace_directives;
    // Recorded for every C++ file, not just files with a using-directive: the
    // resolver walks the include closure and must know whether any header in
    // it can change a signature via the preprocessor.
    if (facts.language == "cpp") {
        facts.cpp_preproc_sensitive = cpp_preproc_sensitive(source);
    }
    if (facts.language != "cpp" || directives.size() != 1 || facts.partial || facts.syntax_errors ||
        // A preprocessor statement inside a function or class may change the
        // namespace surface. Only file-scope plain includes are transparent.
        facts.cpp_preproc_sensitive || !cpp_closed_namespace(root, directives.statement.front())) {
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

#endif // ULSP_ANALYSIS_SRC_EXTRACT_CPP_NAMESPACE_TYPES_HPP
