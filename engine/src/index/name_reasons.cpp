#include "index/name_reasons.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"

#include <algorithm>
#include <array>

namespace ulsp::indexer {
namespace {

namespace parse = analysis::parse;

constexpr auto kScript =
    "break case catch class const continue debugger default delete do else enum export extends "
    "false finally for function if import in instanceof new null return super switch this "
    "throw "
    "true try typeof var void while with";
constexpr auto kStrict = "implements interface let package private protected public static yield";
constexpr auto kStrictBindings = "eval arguments";
constexpr auto kIntrinsic =
    "any bigint boolean never number object string symbol undefined unknown";
constexpr auto kRust =
    "_ as break const continue crate else enum extern false fn for if impl in let loop match "
    "mod move mut pub ref return self Self static struct super trait true type unsafe use "
    "where "
    "while abstract become box do final macro override priv typeof unsized virtual yield";
constexpr auto kRust2018 = "async await dyn try";
constexpr auto kJava =
    "_ abstract assert boolean break byte case catch char class const continue default do "
    "double else enum extends final finally float for goto if implements import instanceof int "
    "interface long native new package private protected public return short static strictfp "
    "super switch synchronized this throw throws transient try void volatile while true false "
    "null";
constexpr auto kNoJavaType = "permits record sealed var yield";
constexpr auto kCsharp =
    "abstract as base bool break byte case catch char checked class const continue decimal "
    "default delegate do double else enum event explicit extern false finally fixed float for "
    "foreach goto if implicit in int interface internal is lock long namespace new null object "
    "operator out override params private protected public readonly ref return sbyte sealed "
    "short "
    "sizeof stackalloc static string struct switch this throw true try typeof uint ulong "
    "unchecked unsafe ushort using virtual void volatile while";

bool child_is(TSNode node, std::string_view type) {
    return std::ranges::any_of(parse::children(node),
                               [&](TSNode child) { return parse::type_of(child) == type; });
}

bool js_function(std::string_view kind) {
    return word_in("function_declaration function_expression generator_function_declaration "
                   "generator_function arrow_function method_definition function_signature",
                   kind);
}

bool js_property(TSNode node) {
    if (word_in("property_identifier private_property_identifier string_fragment",
                parse::type_of(node))) {
        return true;
    }
    const auto parent = ts_node_parent(node);
    const auto kind = parse::type_of(parent);
    return (kind == "export_specifier" && ts_node_eq(parse::field(parent, "alias"), node)) ||
           (kind == "import_specifier" && !ts_node_is_null(parse::field(parent, "alias")) &&
            ts_node_eq(parse::field(parent, "name"), node));
}

bool js_binding(TSNode node) {
    for (auto parent = parse::parent_of(node); !ts_node_is_null(parent);
         node = parent, parent = parse::parent_of(parent)) {
        const auto kind = parse::type_of(parent);
        if (kind == "formal_parameters" ||
            (kind == "for_in_statement" && ts_node_eq(parse::field(parent, "left"), node))) {
            return true;
        }
        if (((kind == "assignment_pattern" || kind == "object_assignment_pattern") &&
             !ts_node_eq(parse::field(parent, "left"), node)) ||
            ((kind == "required_parameter" || kind == "optional_parameter") &&
             !ts_node_eq(parse::field(parent, "pattern"), node)) ||
            (kind == "pair_pattern" && !ts_node_eq(parse::field(parent, "value"), node))) {
            return false;
        }
        if (word_in("object_pattern array_pattern pair_pattern rest_pattern assignment_pattern "
                    "object_assignment_pattern required_parameter optional_parameter",
                    kind)) {
            continue;
        }
        return (ts_node_eq(parse::field(parent, "name"), node) &&
                (js_function(kind) ||
                 word_in("class_declaration abstract_class_declaration class variable_declarator",
                         kind))) ||
               kind == "catch_clause" ||
               (kind == "arrow_function" && ts_node_eq(parse::field(parent, "parameter"), node)) ||
               word_in("import_clause namespace_import import_specifier", kind);
    }
    return false;
}

} // namespace

bool word_in(std::string_view words, std::string_view word) {
    while (!words.empty()) {
        const auto end = words.find(' ');
        if (words.substr(0, end) == word) {
            return true;
        }
        words.remove_prefix(end == words.npos ? words.size() : end + 1);
    }
    return false;
}

bool directive(TSNode block, std::string_view text) {
    for (TSNode node : parse::named_children(block)) {
        if (ts_node_is_extra(node) || parse::type_of(node) == "hash_bang_line") {
            continue;
        }
        const auto expr = ts_node_named_child(node, 0);
        if (parse::type_of(node) != "expression_statement" || parse::type_of(expr) != "string") {
            break;
        }
        const auto spelling = parse::node_text(expr, text);
        if (spelling == "\"use strict\"" || spelling == "'use strict'") {
            return true;
        }
    }
    return false;
}

bool module(TSNode root, std::string_view path) {
    return path.ends_with(".mts") || path.ends_with(".mjs") || child_is(root, "import_statement") ||
           child_is(root, "export_statement");
}

// ECMAScript 12.7, with strict-mode and grammar parameters at the edited site.
std::string_view ts_reason(TSNode node, std::string_view word, std::string_view path,
                           std::string_view text, bool is_module, bool root_strict) {
    if (js_property(node)) {
        return {};
    }
    if (word_in(kScript, word)) {
        return "is reserved in this TypeScript position";
    }
    bool strict = root_strict || is_module || path.ends_with(".cts");
    bool async = is_module;
    bool generator = false;
    bool found_function = false;
    for (auto parent = ts_node_parent(node); !ts_node_is_null(parent);
         parent = ts_node_parent(parent)) {
        const auto kind = parse::type_of(parent);
        strict = strict || kind == "class_body" || kind == "class_declaration" || kind == "class";
        if (js_function(kind)) {
            strict = strict || directive(parse::field(parent, "body"), text);
            if (!found_function) {
                async = child_is(parent, "async");
                generator = kind.starts_with("generator_") || child_is(parent, "*");
                // A function name is bound in its outer context as well as being
                // restricted by the declaration's own async/generator spelling.
                found_function = !ts_node_eq(parse::field(parent, "name"), node) ||
                                 (word == "await" && async) || (word == "yield" && generator);
            }
        }
    }
    if ((strict &&
         (word_in(kStrict, word) || (word_in(kStrictBindings, word) && js_binding(node)))) ||
        (word == "await" && (is_module || async)) || (word == "yield" && generator)) {
        return "is reserved in this TypeScript context";
    }
    const auto parent = ts_node_parent(node);
    if (ts_node_eq(parse::field(parent, "name"), node) &&
        word_in("class_declaration abstract_class_declaration interface_declaration "
                "type_alias_declaration enum_declaration type_parameter",
                parse::type_of(parent)) &&
        word_in(kIntrinsic, word)) {
        return "is a TypeScript intrinsic type name";
    }
    return {};
}

// Rust Reference, Keywords and Identifiers. The grammar is not edition-specific.
std::string_view rust_reason(std::string_view word, bool raw, std::uint16_t edition) {
    if (raw) {
        return word_in("_ crate self Self super", word) ? "cannot be a Rust raw identifier" : "";
    }
    if (word_in(kRust, word)) {
        return "is reserved in Rust";
    }
    const auto since = word == "gen" ? 2024 : word_in(kRust2018, word) ? 2018 : 0;
    if (since != 0 && edition == 0) {
        return "cannot be checked without knowing the Rust edition";
    }
    return since != 0 && edition >= since ? "is reserved in this Rust edition" : "";
}

// JLS 3.8-3.9: TypeIdentifier and UnqualifiedMethodIdentifier are narrower
// than Identifier. Contextual keywords are not a general ban on member names.
std::string_view java_reason(TSNode node, std::string_view word) {
    if (word_in(kJava, word)) {
        return "is reserved in Java";
    }
    const auto parent = ts_node_parent(node);
    const bool type_name = parse::type_of(node) == "type_identifier" ||
                           (ts_node_eq(parse::field(parent, "name"), node) &&
                            word_in("class_declaration interface_declaration enum_declaration "
                                    "record_declaration annotation_type_declaration "
                                    "constructor_declaration compact_constructor_declaration",
                                    parse::type_of(parent)));
    if (type_name && word_in(kNoJavaType, word)) {
        return "cannot be a Java type identifier";
    }
    if (word == "yield" && parse::type_of(parent) == "method_invocation" &&
        ts_node_eq(parse::field(parent, "name"), node) &&
        ts_node_is_null(parse::field(parent, "object"))) {
        return "cannot be an unqualified Java method call";
    }
    return {};
}

// C# lexical structure: verbatim identifiers are not keywords, even in an
// async function. Contextual syntax other than await is checked by token role.
std::string_view cs_reason(TSNode node, std::string_view word, bool verbatim,
                           std::string_view text) {
    if (verbatim) {
        return {};
    }
    if (word_in(kCsharp, word)) {
        return "is reserved in C#";
    }
    const auto owner = ts_node_parent(node);
    const bool member =
        word_in("member_access_expression member_binding_expression", parse::type_of(owner)) &&
        ts_node_eq(parse::field(owner, "name"), node);
    if (word == "await" && !member) {
        for (auto parent = ts_node_parent(node); !ts_node_is_null(parent);
             parent = ts_node_parent(parent)) {
            if (word_in("method_declaration local_function_statement lambda_expression "
                        "anonymous_method_expression",
                        parse::type_of(parent))) {
                for (const TSNode child : parse::children(parent)) {
                    if (parse::type_of(child) == "modifier" &&
                        parse::node_text(child, text) == "async") {
                        return "is reserved in an async C# function";
                    }
                }
                break;
            }
        }
    }
    return {};
}

bool means_something(const parse::Language& language, std::string_view word) {
    const auto id = language.id();
    const auto lists = id == "rust"     ? std::array{kRust, kRust2018, "gen"}
                       : id == "java"   ? std::array{kJava, kNoJavaType, ""}
                       : id == "csharp" ? std::array{kCsharp, "await", ""}
                                        : std::array{kScript, kStrict, "await"};
    const bool listed =
        std::ranges::any_of(lists, [&](std::string_view words) { return word_in(words, word); }) ||
        ((id == "typescript" || id == "tsx") &&
         (word_in(kStrictBindings, word) || word_in(kIntrinsic, word)));
    // A word that the grammar looks for, `satisfies`, is a token of its own there.
    return listed ||
           ts_language_symbol_for_name(language.ts_language(), word.data(),
                                       static_cast<std::uint32_t>(word.size()), false) != 0;
}

} // namespace ulsp::indexer
