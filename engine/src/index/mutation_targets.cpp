#include "analysis/extract/code_words.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/format_names.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/parser_pool.hpp"
#include "index/indexed_rust.hpp"
#include "index/mutation_safety.hpp"
#include "index/name_reasons.hpp"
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

TSNode at(TSNode root, Span span) {
    // C# can wrap contextual tokens like `from` in a named identifier.
    return ts_node_named_descendant_for_byte_range(root, span.begin, span.end);
}

bool exact(TSNode token, Span span) {
    return !ts_node_is_null(token) && !ts_node_is_missing(token) &&
           ts_node_start_byte(token) == span.begin && ts_node_end_byte(token) == span.end;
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

/// Whether `edit` puts a name that is nothing but one in the place of a whole name: then it is a
/// name there too, whatever is around it. None with a letter beyond ASCII: which of those a name
/// may have its language says, and the parse knows.
bool is_plain(const parse::Language& language, std::string_view text, const edit::TextEdit& edit) {
    const auto id = language.id();
    const auto goes_on = [&](std::size_t at) {
        return at < text.size() && (analysis::extract::name_byte(text[at]) || text[at] == '$');
    };
    const auto ascii = [](unsigned char c) { return c < 0x80U; };
    return edit.begin < edit.end && std::ranges::all_of(edit.text, ascii) && !goes_on(edit.end) &&
           (edit.begin == 0 || !goes_on(edit.begin - 1)) &&
           rename_identifier(id, text.substr(edit.begin, edit.end - edit.begin)) &&
           rename_identifier(id, edit.text) && rename_identity(id, edit.text) == edit.text &&
           !means_something(language, edit.text);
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
    if (std::ranges::all_of(edits,
                            [&](const auto& edit) { return is_plain(language, text, edit); })) {
        return std::nullopt; // and neither text is parsed for it: a wide rename has thousands of
                             // files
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
