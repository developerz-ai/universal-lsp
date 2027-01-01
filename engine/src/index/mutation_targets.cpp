#include "analysis/parse/children.hpp"
#include "analysis/parse/format_names.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "index/indexed_rust.hpp"
#include "index/mutation_safety.hpp"
#include "index/reserved_words.hpp"

#include <algorithm>
#include <cctype>
#include <limits>

namespace ulsp::indexer {
namespace {

namespace parse = analysis::parse;
using analysis::extract::Span;

bool script(std::string_view language) {
    return language == "typescript" || language == "tsx";
}

std::string_view prefix(std::string_view language) {
    return language == "rust" ? "r#" : language == "csharp" ? "@" : "";
}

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

bool child_is(TSNode node, std::string_view type) {
    return std::ranges::any_of(parse::children(node),
                               [&](TSNode child) { return parse::type_of(child) == type; });
}

TSNode at(TSNode root, Span span) {
    // C# can wrap contextual tokens like `from` in a named identifier.
    return ts_node_named_descendant_for_byte_range(root, span.begin, span.end);
}

bool exact(TSNode token, Span span) {
    return !ts_node_is_null(token) && !ts_node_is_missing(token) &&
           ts_node_start_byte(token) == span.begin && ts_node_end_byte(token) == span.end;
}

bool js_function(std::string_view kind) {
    return word_in("function_declaration function_expression generator_function_declaration "
                   "generator_function arrow_function method_definition function_signature",
                   kind);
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

// ECMAScript 12.7, with strict-mode and grammar parameters at the edited site.
std::string_view ts_reason(TSNode node, std::string_view word, std::string_view path,
                           std::string_view text, bool is_module, bool root_strict) {
    if (js_property(node)) {
        return {};
    }
    constexpr auto reserved =
        "break case catch class const continue debugger default delete do else enum export extends "
        "false finally for function if import in instanceof new null return super switch this "
        "throw "
        "true try typeof var void while with";
    constexpr auto strict_words =
        "implements interface let package private protected public static yield";
    if (word_in(reserved, word)) {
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
         (word_in(strict_words, word) || (word_in("eval arguments", word) && js_binding(node)))) ||
        (word == "await" && (is_module || async)) || (word == "yield" && generator)) {
        return "is reserved in this TypeScript context";
    }
    const auto parent = ts_node_parent(node);
    if (ts_node_eq(parse::field(parent, "name"), node) &&
        word_in("class_declaration abstract_class_declaration interface_declaration "
                "type_alias_declaration enum_declaration type_parameter",
                parse::type_of(parent)) &&
        word_in("any bigint boolean never number object string symbol undefined unknown", word)) {
        return "is a TypeScript intrinsic type name";
    }
    return {};
}

// Rust Reference, Keywords and Identifiers. The grammar is not edition-specific.
std::string_view rust_reason(std::string_view word, bool raw, std::uint16_t edition) {
    if (raw) {
        return word_in("_ crate self Self super", word) ? "cannot be a Rust raw identifier" : "";
    }
    constexpr auto reserved =
        "_ as break const continue crate else enum extern false fn for if impl in let loop match "
        "mod move mut pub ref return self Self static struct super trait true type unsafe use "
        "where "
        "while abstract become box do final macro override priv typeof unsized virtual yield";
    if (word_in(reserved, word)) {
        return "is reserved in Rust";
    }
    const auto since = word == "gen" ? 2024 : word_in("async await dyn try", word) ? 2018 : 0;
    if (since != 0 && edition == 0) {
        return "cannot be checked without knowing the Rust edition";
    }
    return since != 0 && edition >= since ? "is reserved in this Rust edition" : "";
}

// JLS 3.8-3.9: TypeIdentifier and UnqualifiedMethodIdentifier are narrower
// than Identifier. Contextual keywords are not a general ban on member names.
std::string_view java_reason(TSNode node, std::string_view word) {
    constexpr auto reserved =
        "_ abstract assert boolean break byte case catch char class const continue default do "
        "double else enum extends final finally float for goto if implements import instanceof int "
        "interface long native new package private protected public return short static strictfp "
        "super switch synchronized this throw throws transient try void volatile while true false "
        "null";
    if (word_in(reserved, word)) {
        return "is reserved in Java";
    }
    const auto parent = ts_node_parent(node);
    const bool type_name = parse::type_of(node) == "type_identifier" ||
                           (ts_node_eq(parse::field(parent, "name"), node) &&
                            word_in("class_declaration interface_declaration enum_declaration "
                                    "record_declaration annotation_type_declaration "
                                    "constructor_declaration compact_constructor_declaration",
                                    parse::type_of(parent)));
    if (type_name && word_in("permits record sealed var yield", word)) {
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
    constexpr auto reserved =
        "abstract as base bool break byte case catch char checked class const continue decimal "
        "default delegate do double else enum event explicit extern false finally fixed float for "
        "foreach goto if implicit in int interface internal is lock long namespace new null object "
        "operator out override params private protected public readonly ref return sbyte sealed "
        "short "
        "sizeof stackalloc static string struct switch this throw true try typeof uint ulong "
        "unchecked unsafe ushort using virtual void volatile while";
    if (word_in(reserved, word)) {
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

bool same_role(TSNode before, TSNode after) {
    const auto from = ts_node_parent(before);
    const auto to = ts_node_parent(after);
    return parse::type_of(before) == parse::type_of(after) &&
           parse::type_of(from) == parse::type_of(to) && !ts_node_is_error(after) &&
           (!ts_node_has_error(to) || ts_node_has_error(from));
}

bool format_capture(TSNode literal, Span site, std::string_view text) {
    if (parse::type_of(literal) == "string_content") {
        literal = ts_node_parent(literal);
    }
    const auto args = ts_node_parent(literal);
    const auto call = ts_node_parent(args);
    const auto macro = parse::field(call, "macro");
    // Match the proven local.interpolated cases in the Rust locals query.
    return word_in("string_literal raw_string_literal", parse::type_of(literal)) &&
           parse::type_of(args) == "token_tree" && parse::type_of(call) == "macro_invocation" &&
           parse::type_of(macro) == "identifier" &&
           word_in("print println eprint eprintln format format_args write writeln panic assert "
                   "assert_eq assert_ne debug_assert debug_assert_eq debug_assert_ne todo "
                   "unimplemented unreachable",
                   parse::node_text(macro, text)) &&
           std::ranges::any_of(parse::format_names(parse::node_text(literal, text)),
                               [&](const parse::FormatName& name) {
                                   const auto begin = ts_node_start_byte(literal) + name.begin;
                                   return site.begin == begin &&
                                          site.end == begin + name.name.size();
                               });
}

// Both sides must land in the explicit counterpart of the original shorthand.
bool expanded(std::string_view id, TSNode old, TSNode key, TSNode value,
              std::string_view separator) {
    const auto from = ts_node_parent(old);
    const auto to = ts_node_parent(key);
    if (ts_node_is_error(to)) {
        return false;
    }
    const auto before = parse::type_of(from);
    const auto after = parse::type_of(to);
    if (script(id) && separator == " as ") {
        return before == "export_specifier" && after == before &&
               ts_node_is_null(parse::field(from, "alias")) &&
               ts_node_eq(parse::field(from, "name"), old) &&
               ts_node_eq(parse::field(to, "name"), key) &&
               ts_node_eq(parse::field(to, "alias"), value) && !ts_node_has_error(to);
    }
    if (script(id) && separator == ": ") {
        const auto rhs = parse::field(to, "value");
        const bool defaulted = before == "object_assignment_pattern" &&
                               parse::type_of(rhs) == "assignment_pattern" &&
                               ts_node_eq(parse::field(from, "left"), old) &&
                               ts_node_eq(parse::field(rhs, "left"), value);
        return ((parse::type_of(old) == "shorthand_property_identifier" && before == "object" &&
                 after == "pair" && parse::type_of(ts_node_parent(to)) == before) ||
                (parse::type_of(old) == "shorthand_property_identifier_pattern" &&
                 after == "pair_pattern" &&
                 parse::type_of(ts_node_parent(to)) == "object_pattern" &&
                 (before == "object_pattern" || defaulted))) &&
               ts_node_eq(parse::field(to, "key"), key) && (ts_node_eq(rhs, value) || defaulted) &&
               !ts_node_has_error(to);
    }
    if (id == "rust" && separator == ": ") {
        return ((before == "shorthand_field_initializer" && after == "field_initializer" &&
                 ts_node_eq(parse::field(to, "field"), key) &&
                 ts_node_eq(parse::field(to, "value"), value)) ||
                (before == "field_pattern" && after == before &&
                 parse::type_of(old) == "shorthand_field_identifier" &&
                 ts_node_eq(parse::field(to, "name"), key) &&
                 ts_node_eq(parse::field(to, "pattern"), value)) ||
                (before == "token_tree" && after == before && // `vec![Sq { w, h }]`
                 ts_node_eq(ts_node_next_named_sibling(key), value))) &&
               !ts_node_has_error(to);
    }
    if (id != "csharp" || !ts_node_eq(to, ts_node_parent(value)) ||
        parse::type_of(value) != "identifier" || parse::type_of(key) != "identifier" ||
        parse::type_of(old) != "identifier") {
        return false;
    }
    return (separator == "= " && before == "anonymous_object_creation_expression" &&
            word_in("{ ,", parse::type_of(ts_node_prev_sibling(old))) &&
            word_in(", }", parse::type_of(ts_node_next_sibling(old))) && after == before &&
            parse::type_of(ts_node_next_sibling(key)) == "=" &&
            ts_node_eq(ts_node_next_named_sibling(key), value)) ||
           (separator == ": " && before == "argument" && after == before &&
            ts_node_is_null(parse::field(from, "name")) &&
            parse::type_of(ts_node_parent(from)) == "tuple_expression" &&
            parse::type_of(ts_node_parent(to)) == "tuple_expression" &&
            ts_node_eq(parse::field(to, "name"), key) && !ts_node_has_error(to));
}

} // namespace

std::string_view rename_identity(std::string_view language, std::string_view spelling) {
    const auto escape = prefix(language);
    if (spelling.starts_with(escape)) {
        spelling.remove_prefix(escape.size());
    }
    return spelling;
}

bool rename_identifier(std::string_view language, std::string_view spelling) {
    const auto name = rename_identity(language, spelling);
    if (name.empty() || std::isdigit(static_cast<unsigned char>(name.front())) != 0) {
        return false;
    }
    return std::ranges::all_of(name, [&](unsigned char c) {
        return std::isalnum(c) != 0 || c == '_' || c >= 0x80U ||
               (c == '$' && language != "rust" && language != "csharp");
    });
}

Span rename_span(std::string_view language, std::string_view text, Span span) {
    const auto escape = prefix(language);
    if (!escape.empty() && span.begin < span.end && span.end <= text.size() &&
        span.begin >= escape.size() &&
        text.substr(span.begin - escape.size(), escape.size()) == escape) {
        span.begin -= static_cast<std::uint32_t>(escape.size());
    }
    return span;
}

std::uint16_t rename_edition(const IndexSnapshot* snap, std::string_view language,
                             std::optional<std::uint32_t> file) {
    return snap && file && language == "rust" ? snap->rust().edition(*snap, *file) : 0;
}

std::optional<MutationBlocker> rename_targets(const parse::Language& language,
                                              std::string_view path, std::string_view text,
                                              std::vector<edit::TextEdit>& edits,
                                              std::uint16_t edition, const std::stop_token& stop) {
    const auto id = language.id();
    if (edits.empty() || !checks_targets(id)) {
        return std::nullopt;
    }
    const auto blocker = [&](const edit::TextEdit& edit, std::string_view why) {
        return MutationBlocker{
            std::string(why), std::string(path),
            1 + static_cast<std::uint32_t>(std::ranges::count(text.substr(0, edit.begin), '\n'))};
    };
    for (auto& edit : edits) {
        edit.begin = rename_span(id, text, {edit.begin, edit.end}).begin;
    }
    std::ranges::stable_sort(edits, {}, &edit::TextEdit::begin); // `level = ` before what it is of
    edits.erase(std::unique(edits.begin(), edits.end(),
                            [](const auto& a, const auto& b) {
                                return a.begin == b.begin && a.end == b.end && a.text == b.text;
                            }),
                edits.end());
    for (std::size_t i = 0; i < edits.size(); ++i) {
        if (edits[i].begin > edits[i].end || edits[i].end > text.size() ||
            (i != 0 && edits[i - 1].end > edits[i].begin)) {
            return blocker(edits[i], "rename destination has conflicting or stale edit sites");
        }
    }
    const auto changed = edit::apply_edits(text, edits);
    if (text.size() > std::numeric_limits<std::uint32_t>::max() ||
        changed.size() > std::numeric_limits<std::uint32_t>::max()) {
        return blocker(edits.front(), "rename destination exceeds the source size limit");
    }
    const auto before = parse::parse({language.ts_language(), text, nullptr, {}}, stop);
    const auto after = parse::parse({language.ts_language(), changed, nullptr, {}}, stop);
    if (!before || !after || stop.stop_requested()) {
        return blocker(edits.front(), "rename destination could not be checked");
    }
    const auto old_root = ts_tree_root_node(before.value().get());
    const auto new_root = ts_tree_root_node(after.value().get());
    const bool is_module = script(id) && module(old_root, path);
    const bool is_strict = script(id) && directive(old_root, text);
    std::uint32_t old_end = 0;
    std::uint32_t new_end = 0;
    for (const auto& edit : edits) {
        const auto next = new_end + (edit.begin - old_end);
        old_end = edit.end;
        new_end = next + static_cast<std::uint32_t>(edit.text.size());
        if (edit.begin == edit.end) {
            continue; // it takes the place of no name: `new { level = this.fee }`
        }
        const Span original{edit.begin, edit.end};
        const auto old_token = at(old_root, original);
        const auto old_name = text.substr(edit.begin, edit.end - edit.begin);
        const std::string_view replacement = edit.text;
        const std::string_view delimiter = replacement.find(" as ") != replacement.npos ? " as "
                                           : replacement.find(": ") != replacement.npos ? ": "
                                                                                        : "= ";
        const auto split = replacement.find(delimiter);
        Span replaced{next, new_end};
        bool shorthand = false;
        if (split != replacement.npos && split > 0 &&
            split + delimiter.size() < replacement.size()) {
            const auto left = replacement.substr(0, split - (replacement[split - 1] == ' '));
            const auto right = replacement.substr(split + delimiter.size());
            const Span key{next, next + static_cast<std::uint32_t>(left.size())};
            const Span value{next + static_cast<std::uint32_t>(split + delimiter.size()), new_end};
            const auto key_token = at(new_root, key);
            const auto value_token = at(new_root, value);
            shorthand = (left == old_name || right == old_name) && exact(old_token, original) &&
                        exact(key_token, key) && exact(value_token, value) &&
                        expanded(id, old_token, key_token, value_token, delimiter);
            if (shorthand) {
                replaced = left == old_name ? value : key;
            }
        }
        const auto new_token = at(new_root, replaced);
        const std::string_view spelling =
            std::string_view(changed).substr(replaced.begin, replaced.end - replaced.begin);
        const auto word = rename_identity(id, spelling);
        const bool escaped = word != spelling;
        const auto role = shorthand ? new_token : old_token;
        const std::string_view role_text = shorthand ? std::string_view(changed) : text;
        const auto why = script(id) ? ts_reason(role, word, path, role_text, is_module, is_strict)
                         : id == "rust" ? rust_reason(word, escaped, edition)
                         : id == "java" ? java_reason(old_token, word)
                                        : cs_reason(role, word, escaped, role_text);
        if (!why.empty()) {
            return blocker(edit, "destination '" + std::string(spelling) + "' " + std::string(why));
        }
        const bool direct = exact(old_token, original) && exact(new_token, replaced) &&
                            same_role(old_token, new_token);
        const bool capture = id == "rust" && format_capture(old_token, original, text) &&
                             format_capture(new_token, replaced, changed);
        if (!shorthand && !capture && !direct) {
            return blocker(edit, "destination '" + std::string(spelling) +
                                     "' does not preserve the identifier's syntax role");
        }
    }
    return std::nullopt;
}

} // namespace ulsp::indexer
