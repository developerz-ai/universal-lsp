#include "analysis/extract/code_words.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "analysis/parse/query_runner.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/core/hash.hpp"

#include <ankerl/unordered_dense.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace ulsp::analysis::extract {
namespace {

/// A byte a word and five bits each: 2.2% of the words a file does not have pass.
constexpr std::uint32_t kProbes = 5;

/// Calls `fn(bit)` for the bits of a word in a set of `bits`; stops when it returns false.
template <class Fn>
bool each_bit(std::uint64_t hash, std::uint64_t bits, Fn&& fn) {
    auto at = static_cast<std::uint32_t>(hash);
    const auto step = static_cast<std::uint32_t>(hash >> 32U) | 1U;
    for (std::uint32_t i = 0; i < kProbes; ++i, at += step) {
        if (!fn((at * bits) >> 32U)) {
            return false;
        }
    }
    return true;
}

/// Calls `fn(begin, end)` for every run of name bytes; stops when it returns false.
template <class Fn>
bool each_word(std::string_view text, Fn&& fn) {
    for (std::size_t i = 0; i < text.size();) {
        if (!name_byte(text[i])) {
            ++i;
            continue;
        }
        const std::size_t begin = i;
        while (i < text.size() && name_byte(text[i])) {
            ++i;
        }
        if (!fn(begin, i)) {
            return false;
        }
    }
    return true;
}

/// Whether [begin, end) is in a string of nothing that no name has: whatever name it is a word
/// of there, names_it() may say so. A string that goes on for longer than names do counts.
bool in_a_spelled_name(std::string_view text, std::size_t begin, std::size_t end) {
    constexpr std::size_t longest = 256;
    const std::size_t from = begin;
    const std::size_t to = end;
    const auto of_a_name = [](char c) {
        return name_byte(c) ||
               std::string_view("-?!$@.*+/<>=&~%:#\\").find(c) != std::string_view::npos;
    };
    while (begin > 0 && of_a_name(text[begin - 1])) {
        if (from - --begin > longest) {
            return true;
        }
    }
    while (end < text.size() && of_a_name(text[end])) {
        if (++end - to > longest) {
            return true;
        }
    }
    const auto quote = [&](std::size_t i) {
        return std::string_view("\"'`").find(text[i]) != std::string_view::npos;
    };
    return begin > 0 && end < text.size() && quote(begin - 1) && quote(end);
}

/// The token of a string that ends at `end`: `click->chat#send` in `"focus click->chat#send"`.
std::string_view string_token(std::string_view text, std::size_t end) {
    constexpr std::size_t longest = 256;
    std::size_t begin = end;
    while (begin > 0 && end - begin < longest &&
           std::string_view(" \t\r\n\"'`").find(text[begin - 1]) == std::string_view::npos) {
        --begin;
    }
    return text.substr(begin, end - begin);
}

/// `{LIMIT}`, `{total:>width$}`: a Rust string that a macro formats reads the name.
bool may_be_formatted(std::string_view text, std::size_t begin, std::size_t end) {
    while (begin > 0 && text[begin - 1] == ' ') {
        --begin;
    }
    return (begin > 0 && text[begin - 1] == '{') || (end < text.size() && text[end] == '$');
}

} // namespace

bool is_prose(std::string_view type) {
    constexpr std::array<std::string_view, 11> parts{"comment", "string", "str_text",  "heredoc",
                                                     "nowdoc",  "quoted",
                                                     "_quote_", // YAML's `double_quote_scalar`
                                                     "regex",   "char_",  "character", "jsx_text"};
    return type == "text" || type == "inline" || type == "content" || type == "attribute_value" ||
           std::ranges::any_of(parts, [&](std::string_view part) {
               return type.find(part) != std::string_view::npos;
           });
}

std::uint32_t quotes_lost_at(TSNode root, std::string_view text) {
    constexpr auto never = std::numeric_limits<std::uint32_t>::max();
    if (!ts_node_has_error(root)) {
        return never;
    }
    TSNode error = root;
    for (bool inner = true; inner && !ts_node_is_error(error) && !ts_node_is_missing(error);) {
        inner = false;
        for (const TSNode child : parse::children(error)) {
            if (ts_node_has_error(child)) {
                error = child;
                inner = true;
                break;
            }
        }
    }
    const auto crosses_a_line = [&](TSNode node) {
        if (std::string_view(ts_node_type(node)).find("string") == std::string_view::npos) {
            return false;
        }
        const auto whole = parse::node_text(node, text);
        const auto line = whole.find('\n');
        return line != std::string_view::npos && line != 0 && whole[line - 1] != '\\' &&
               (whole.front() == '"' || whole.front() == '\'') &&
               !(whole[1] == whole[0] && whole[2] == whole[0]); // `"""` is meant to
    };
    parse::TreeCursor cursor(root);
    for (;;) {
        const TSNode node = cursor.node();
        const bool behind = ts_node_end_byte(node) > ts_node_start_byte(error);
        if (behind && crosses_a_line(node)) {
            return ts_node_start_byte(node);
        }
        if (behind && ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                return never;
            }
        }
    }
}

bool is_prose(TSNode node, std::uint32_t lost) {
    const std::string_view type = ts_node_type(node);
    if (!is_prose(type) || type.find("comment") != std::string_view::npos) {
        return is_prose(type);
    }
    if (ts_node_start_byte(node) >= lost) {
        return false;
    }
    TSNode around = parse::parent_of(node);
    while (!ts_node_is_null(around) && is_prose(std::string_view(ts_node_type(around)))) {
        around = parse::parent_of(around); // `string_content` in `string`
    }
    return ts_node_is_null(around) || !ts_node_is_error(around);
}

bool is_page(std::string_view language) {
    constexpr std::array<std::string_view, 7> pages{"html", "vue",  "svelte", "astro",
                                                    "erb",  "heex", "php"};
    return std::ranges::find(pages, language) != pages.end();
}

bool names_it(std::string_view text, std::size_t at, std::size_t length) {
    if (at > 0 && text[at - 1] == '/') {
        return false; // `'./run'` is a file
    }
    const auto quote = [&](std::size_t i) {
        return i < text.size() && std::string_view("\"'`").find(text[i]) != std::string_view::npos;
    };
    // Asked first: a long path is walked for its last name, not for each.
    if (!quote(at + length)) {
        return false;
    }
    std::size_t first = at;
    while (first > 0 &&
           (name_byte(text[first - 1]) ||
            std::string_view(".:/#\\-").find(text[first - 1]) != std::string_view::npos)) {
        --first;
    }
    return first > 0 && quote(first - 1);
}

bool is_string(std::string_view type) {
    constexpr std::array<std::string_view, 6> parts{"string", "str_text", "heredoc",
                                                    "nowdoc", "quoted",   "_quote_"};
    return type.find("comment") == std::string_view::npos &&
           std::ranges::any_of(parts, [&](std::string_view part) {
               return type.find(part) != std::string_view::npos;
           });
}

bool is_joined(std::string_view name) {
    const auto lower = [](char c) { return c >= 'a' && c <= 'z'; };
    for (std::size_t i = 1; i + 1 < name.size(); ++i) {
        if ((name[i] == '_' && name[i - 1] != '_' && name[i + 1] != '_') ||
            (name[i] >= 'A' && name[i] <= 'Z' && (lower(name[i - 1]) || lower(name[i + 1])))) {
            return true;
        }
    }
    return false;
}

bool in_a_program(std::string_view text, Span string, std::size_t at, std::size_t length) {
    if (!is_joined(text.substr(at, length))) {
        return false;
    }
    constexpr std::size_t furthest = 200; // a string may be a file, and have the name everywhere
    const auto begin = std::max<std::size_t>(string.begin, at - std::min(at, furthest));
    const auto end = std::min<std::size_t>(string.end, at + length + furthest);
    const auto around = text.substr(begin, std::max(end, begin) - begin);
    if (around.find_first_of(";{}=") != std::string_view::npos) {
        return true;
    }
    // The whole of it is a call: `shop.liveCounts(1)`. A long path is walked for its last name.
    const auto last = around.find_last_not_of(" \t\r\n\"'`");
    if (!text.substr(at + length).starts_with('(') || last == std::string_view::npos ||
        around[last] != ')') {
        return false;
    }
    auto first = at;
    while (first > string.begin && (name_byte(text[first - 1]) || text[first - 1] == '.')) {
        --first;
    }
    return first == string.begin ||
           std::string_view("\"'`").find(text[first - 1]) != std::string_view::npos;
}

std::string_view bound_by(std::string_view text, std::size_t at, std::size_t length) {
    const auto end = at + length;
    if (at == 0 || text[at - 1] != '#' || end >= text.size() ||
        std::string_view(" \t\r\n\"'`:").find(text[end]) == std::string_view::npos) {
        return {};
    }
    const auto before = string_token(text, at - 1); // `click->chat`
    const auto arrow = before.find("->");
    return arrow == std::string_view::npos ? std::string_view{} : before.substr(arrow + 2);
}

bool may_list_words(std::string_view type) {
    return type == "string_array" || type == "symbol_array" || type == "quoted_word_list" ||
           type == "sigil";
}

WordList word_list(TSNode node, std::string_view text) {
    const std::string_view type = ts_node_type(node);
    if (type == "symbol_array") {
        return WordList::symbols;
    }
    if (type != "sigil") {
        return may_list_words(type) ? WordList::strings : WordList::none;
    }
    auto list = WordList::none;
    for (const TSNode child : parse::named_children(node)) {
        const std::string_view part = ts_node_type(child);
        const auto says = parse::node_text(child, text);
        if (part == "sigil_name") {
            list = says == "w" || says == "W" ? WordList::strings : WordList::none;
        } else if (part == "sigil_modifiers" && says == "a" && list != WordList::none) {
            list = WordList::symbols;
        }
    }
    return list;
}

std::string code_words(const FileFacts& facts, std::string_view text, const ProseFound& found,
                       std::span<const Span> guests) {
    ankerl::unordered_dense::set<std::uint64_t> words;
    ankerl::unordered_dense::set<std::uint64_t> own; // the language's
    const auto add = [&](std::string_view word) { words.insert(core::hash64(word)); };
    auto said = found.prose.begin();
    auto keyword = found.keywords.begin();
    auto guest = guests.begin();
    const bool formats = facts.language == "rust";
    const bool scripts = facts.language == "ruby"; // `onclick: "go()"`
    // `class: SweepJob` in YAML, a string with no quotes.
    const auto is_whole = [&](Span span) {
        constexpr std::size_t longest = 256;
        const auto scalar = text.substr(span.begin, span.end - span.begin);
        return scalar.size() <= longest && std::ranges::all_of(scalar, [](char c) {
                   return name_byte(c) ||
                          std::string_view(".:/-").find(c) != std::string_view::npos;
               });
    };
    each_word(text, [&](std::size_t begin, std::size_t end) {
        while (said != found.prose.end() && said->span.end < end) {
            ++said;
        }
        while (keyword != found.keywords.end() && keyword->end < end) {
            ++keyword;
        }
        while (guest != guests.end() && guest->end <= begin) {
            ++guest;
        }
        const bool is_said =
            said != found.prose.end() && said->span.begin <= begin && said->kind != ProseKind::page;
        const bool in_guest = guest != guests.end() && guest->begin < end;
        if (!in_guest && keyword != found.keywords.end() && keyword->begin == begin &&
            keyword->end == end) {
            own.insert(core::hash64(text.substr(begin, end - begin)));
            return true; // `match (true)` calls no `match`
        }
        if (!is_said || in_guest || in_a_spelled_name(text, begin, end) ||
            (formats && may_be_formatted(text, begin, end)) ||
            (scripts && end < text.size() && text[end] == '(') ||
            !bound_by(text, begin, end - begin).empty() || is_whole(said->span) ||
            (said->kind == ProseKind::string &&
             in_a_program(text, said->span, begin, end - begin))) {
            add(text.substr(begin, end - begin));
        }
        return true;
    });
    const auto add_names = [&](const std::vector<StrRef>& names) {
        for (const auto name : names) {
            const auto spelled = facts.str(name);
            each_word(spelled, [&](std::size_t begin, std::size_t end) {
                add(spelled.substr(begin, end - begin));
                return true;
            });
        }
    };
    add_names(facts.defs.name);
    add_names(facts.refs.name);
    add_names(facts.imports.bound_names);
    add_names(facts.imports.exported_names);

    // The language's own words have their byte and set no bit in it: a file without them is never
    // taken for one that has a name where it was not with them.
    const auto unsaid =
        std::ranges::count_if(own, [&](auto word) { return !words.contains(word); });
    const std::size_t bytes = words.size() + static_cast<std::size_t>(unsaid);
    std::string set(std::max<std::size_t>(bytes, 1), '\0');
    for (const auto word : words) {
        each_bit(word, std::uint64_t{set.size()} * 8, [&](std::uint64_t bit) {
            auto& byte = set[static_cast<std::size_t>(bit / 8)];
            byte = static_cast<char>(static_cast<unsigned char>(byte) | (1U << (bit % 8)));
            return true;
        });
    }
    return set;
}

bool may_have(std::string_view words, std::string_view name) {
    return words.empty() || each_word(name, [&](std::size_t begin, std::size_t end) {
               return each_bit(core::hash64(name.substr(begin, end - begin)),
                               std::uint64_t{words.size()} * 8, [&](std::uint64_t bit) {
                                   const auto byte = static_cast<unsigned char>(
                                       words[static_cast<std::size_t>(bit / 8)]);
                                   return (byte >> (bit % 8) & 1U) != 0;
                               });
           });
}

} // namespace ulsp::analysis::extract
