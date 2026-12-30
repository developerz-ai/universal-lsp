// The places whose grammar node does not say what the name is there: the label of an
// argument, and a string that the language reads names from.
#include "analysis/extract/code_words.hpp"
#include "analysis/parse/format_names.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <array>

namespace ulsp::indexer {

using analysis::extract::word_list;
using analysis::extract::WordList;
using analysis::parse::node_text;
using analysis::parse::parent_of;
using analysis::parse::QuotedTypes;
using analysis::parse::type_of;

namespace {

constexpr std::string_view kBlank = " \t\r\n";

/// `"run"` of Python's `__all__ = ["run"]` and `__all__ += ("run",)`: what a file that
/// imports `*` gets.
bool listed_in_all(TSNode node, std::string_view text) {
    for (TSNode at = node; !ts_node_is_null(at); at = parent_of(at)) {
        const std::string_view type = ts_node_type(at);
        if (type == "assignment" || type == "augmented_assignment") {
            const TSNode left = analysis::parse::field(at, "left");
            return !ts_node_is_null(left) && node_text(left, text) == "__all__" &&
                   ts_node_end_byte(left) <= ts_node_start_byte(node);
        }
        if (type.ends_with("_statement") || type.ends_with("_definition")) {
            return false;
        }
    }
    return false;
}

/// `run` of `%i[run stop]` is the symbol `:run`, that of `%w[run stop]` the string `"run"`.
/// Nothing outside of such a list.
std::optional<NamePlace> in_a_word_list(TSNode node, std::string_view text, std::uint32_t begin,
                                        std::string_view name) {
    constexpr int elements = 3; // `string_content` in `bare_string` in `string_array`
    auto list = WordList::none;
    TSNode part{}; // of the list: a word, or all of them
    for (int up = 0; up < elements && !ts_node_is_null(node); ++up, node = parent_of(node)) {
        list = word_list(node, text);
        if (list != WordList::none) {
            break;
        }
        part = node;
    }
    if (list == WordList::none) {
        return std::nullopt;
    }
    // What the list is written between may be any sign (`%i'run stop'`, `~w/run stop/a`), so the
    // tree says where a word ends, not the text. `~w(run#{x} stop)` has no `run`.
    const auto joined = [](TSNode beside) {
        return !ts_node_is_null(beside) && type_of(beside) == "interpolation";
    };
    const auto end = begin + name.size();
    const bool whole =
        !ts_node_is_null(part) &&
        (begin == ts_node_start_byte(part) ? !joined(ts_node_prev_named_sibling(part))
                                           : kBlank.find(text[begin - 1]) != kBlank.npos) &&
        (end == ts_node_end_byte(part) ? !joined(ts_node_next_named_sibling(part))
                                       : kBlank.find(text[end]) != kBlank.npos);
    return NamePlace{!whole                      ? NamePlace::Kind::text
                     : list == WordList::symbols ? NamePlace::Kind::plain
                                                 : NamePlace::Kind::quoted,
                     {},
                     false};
}

/// `run` of a type that Python has in quotes, `x: "kit.run | None"`: what it is without them, and
/// no variable of a function, for the text is read in the module.
std::optional<NamePlace> in_a_quoted_type(QuotedTypes& quoted, TSNode node, std::string_view text,
                                          std::uint32_t begin, std::string_view name) {
    const auto end = begin + static_cast<std::uint32_t>(name.size());
    while (!ts_node_is_null(node) && type_of(node) == "string_content") { // one may be in another
        const TSNode string = parent_of(node);
        const TSNode type = QuotedTypes::expected(string, text) ? quoted.in(string) : TSNode{};
        node = ts_node_is_null(type) ? type : ts_node_descendant_for_byte_range(type, begin, end);
    }
    if (ts_node_is_null(node) || type_of(node) != "identifier" ||
        ts_node_start_byte(node) != begin || ts_node_end_byte(node) != end) {
        return std::nullopt;
    }
    const TSNode path = parent_of(node); // `kit.run`
    const TSNode of = type_of(path) == "attribute" ? ts_node_named_child(path, 0) : node;
    const bool member = !ts_node_eq(of, node);
    return NamePlace{member ? NamePlace::Kind::member : NamePlace::Kind::plain,
                     member ? node_text(of, text) : std::string_view{}, false};
}

} // namespace

std::string_view last_token(std::string_view code, bool hash) {
    std::string_view last;
    const auto behind = [&](std::size_t found, std::size_t length) {
        return found == std::string_view::npos ? code.size() : found + length;
    };
    for (std::size_t at = 0; at < code.size();) {
        const auto rest = code.substr(at);
        const char c = rest.front();
        if (kBlank.find(c) != std::string_view::npos || c == '\\') { // a line that goes on
            ++at;
        } else if (hash ? c == '#' : rest.starts_with("//")) {
            at = behind(code.find('\n', at), 1);
        } else if (!hash && rest.starts_with("/*")) {
            at = behind(code.find("*/", at + 2), 2);
        } else {
            auto end = at + 1;
            if (c == '"' || c == '\'') { // `{ "a // b" as open }`
                end = behind(code.find(c, end), 1);
            }
            while (name_byte(c) && end < code.size() && name_byte(code[end])) {
                ++end;
            }
            last = code.substr(at, end - at);
            at = end;
        }
    }
    return last;
}

bool cascaded(std::string_view text, std::size_t at) {
    const auto before = text.substr(0, text.find_last_not_of(" \t\r\n", at - 1) + 1);
    return before.ends_with("..") && !before.ends_with("...");
}

bool sets_fields(std::string_view called) {
    constexpr std::array<std::string_view, 15> names{
        "replace",          "_replace", "copy",   "evolve", "assoc", "filter",
        "exclude",          "get",      "create", "update", "alter", "get_or_create",
        "update_or_create", "acreate",  "aget"};
    return std::ranges::find(names, called) != names.end();
}

std::optional<std::string_view> labelled_call(std::string_view text, TSNode name) {
    const TSNode argument = parent_of(name);
    if (ts_node_is_null(argument) || ts_node_start_byte(argument) != ts_node_start_byte(name)) {
        return std::nullopt;
    }
    const std::string_view type = ts_node_type(argument);
    const bool attribute = type == "attribute_argument"; // C#'s `[Till(Run = 1)]`
    if (type != "argument" && type != "value_argument" && !attribute) {
        return std::nullopt;
    }
    const auto next = text.find_first_not_of(kBlank, ts_node_end_byte(name));
    const auto sign = next == std::string_view::npos ? std::string_view{} : text.substr(next, 2);
    const bool label = (sign.starts_with('=') && sign != "==") ||
                       (sign.starts_with(':') && sign != "::"); // Kotlin's; C#'s and PHP's
    const TSNode list = parent_of(argument);
    if (!label || ts_node_is_null(list)) {
        return std::nullopt;
    }
    if (attribute) {
        return "new";
    }
    // The word before the list, `<T>` skipped: `Till(run = 1)`, `new Till<int>(run: 1)`.
    std::size_t end = ts_node_start_byte(list);
    int depth = 0;
    while (end > 0 && (depth > 0 || text[end - 1] == '>' ||
                       kBlank.find(text[end - 1]) != std::string_view::npos)) {
        depth += text[end - 1] == '>' ? 1 : text[end - 1] == '<' ? -1 : 0;
        --end;
    }
    std::size_t begin = end;
    while (begin > 0 && name_byte(text[begin - 1])) {
        --begin;
    }
    return text.substr(begin, end - begin);
}

std::optional<NamePlace> NameSyntax::read_by_a_string(const Tree& tree, TSNode node,
                                                      std::uint32_t begin, std::string_view name) {
    if (tree.language->id() == "python") {
        if (listed_in_all(node, text_)) {
            return NamePlace{NamePlace::Kind::plain, {}, false};
        }
        if (!quoted_) {
            quoted_.emplace(text_);
        }
        return in_a_quoted_type(*quoted_, node, text_, begin, name);
    }
    if (const auto listed = in_a_word_list(node, text_, begin, name)) {
        return listed;
    }
    if (tree.language->id() != "rust") {
        return std::nullopt;
    }
    TSNode literal = node;
    while (!std::string_view(ts_node_type(literal)).ends_with("string_literal")) {
        literal = analysis::parse::parent_of(literal);
        if (ts_node_is_null(literal)) {
            return std::nullopt; // a comment
        }
    }
    const TSNode above = analysis::parse::parent_of(literal);
    if (ts_node_is_null(above) || std::string_view(ts_node_type(above)) != "token_tree") {
        return std::nullopt; // no macro is given it
    }
    const auto read = analysis::parse::format_names(node_text(literal, text_));
    if (std::ranges::find(read, begin - ts_node_start_byte(literal),
                          &analysis::parse::FormatName::begin) == read.end()) {
        return std::nullopt;
    }
    // `#[error("{code}")]` over a struct reads its field.
    for (TSNode outer = above; !ts_node_is_null(outer); outer = analysis::parse::parent_of(outer)) {
        if (std::string_view(ts_node_type(outer)) == "attribute_item") {
            return NamePlace{NamePlace::Kind::key, {}, false};
        }
    }
    const auto* index = locals(tree);
    const auto* local = index == nullptr ? nullptr : index->definition(name, begin);
    if (local == nullptr || index->scopes()[local->scope].file_scope) {
        return NamePlace{NamePlace::Kind::plain, {}, false};
    }
    NamePlace place{NamePlace::Kind::local, {}, false};
    place.declared = static_cast<std::uint32_t>(local->position);
    return place;
}

} // namespace ulsp::indexer
