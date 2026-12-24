#include "analysis/extract/code_words.hpp"

#include "analysis/parse/ts_handles.hpp"
#include "engine/core/hash.hpp"

#include <ankerl/unordered_dense.h>

#include <algorithm>
#include <array>
#include <cstdint>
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

/// `{LIMIT}`, `{total:>width$}`: a Rust string that a macro formats reads the name.
bool may_be_formatted(std::string_view text, std::size_t begin, std::size_t end) {
    while (begin > 0 && text[begin - 1] == ' ') {
        --begin;
    }
    return (begin > 0 && text[begin - 1] == '{') || (end < text.size() && text[end] == '$');
}

/// The stretches of `root`'s text whose innermost node is prose, in order: `"a ${run} b"` is
/// two of them.
class Prose {
public:
    /// `markup`: text is a page's, which names things, and no prose.
    Prose(TSNode root, bool markup) : markup_(markup) {
        parse::TreeCursor cursor(root);
        std::vector<TSNode> above;
        std::uint32_t at = ts_node_start_byte(root);
        for (;;) {
            const TSNode node = cursor.node();
            if (!above.empty()) {
                add(above.back(), at, ts_node_start_byte(node));
                at = std::max(at, ts_node_start_byte(node));
            }
            if (ts_tree_cursor_goto_first_child(cursor.get())) {
                above.push_back(node);
                continue;
            }
            add(node, at, ts_node_end_byte(node));
            at = std::max(at, ts_node_end_byte(node));
            while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
                if (!ts_tree_cursor_goto_parent(cursor.get())) {
                    return;
                }
                add(above.back(), at, ts_node_end_byte(above.back()));
                at = std::max(at, ts_node_end_byte(above.back()));
                above.pop_back();
            }
        }
    }

    std::vector<Span> take() noexcept { return std::move(spans_); }

private:
    void add(TSNode node, std::uint32_t begin, std::uint32_t end) {
        if (begin < end && is_prose_node(node)) {
            spans_.push_back({.begin = begin, .end = end});
        }
    }

    /// Asked of every node: a type's name is read once.
    bool is_prose_node(TSNode node) {
        const std::size_t symbol = ts_node_symbol(node);
        if (symbol >= known_.size()) {
            known_.resize(symbol + 1, unknown);
        }
        if (known_[symbol] == unknown) {
            const std::string_view type = ts_node_type(node);
            known_[symbol] = is_prose(type) && !(markup_ && type == "text") ? 1 : 0;
        }
        return known_[symbol] == 1;
    }

    static constexpr std::uint8_t unknown = 2;
    bool markup_;
    std::vector<std::uint8_t> known_; // by grammar symbol
    std::vector<Span> spans_;
};

} // namespace

bool is_prose(std::string_view type) {
    constexpr std::array<std::string_view, 10> parts{"comment",   "string",  "str_text", "heredoc",
                                                     "nowdoc",    "quoted",  "regex",    "char_",
                                                     "character", "jsx_text"};
    return type == "text" || type == "inline" || type == "content" || type == "attribute_value" ||
           std::ranges::any_of(parts, [&](std::string_view part) {
               return type.find(part) != std::string_view::npos;
           });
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
    std::size_t first = at;
    while (first > 0 &&
           (name_byte(text[first - 1]) ||
            std::string_view(".:/#\\-").find(text[first - 1]) != std::string_view::npos)) {
        --first;
    }
    const auto end = at + length;
    const auto quote = [&](std::size_t i) {
        return i < text.size() && std::string_view("\"'`").find(text[i]) != std::string_view::npos;
    };
    return first > 0 && quote(first - 1) && quote(end);
}

std::string code_words(const FileFacts& facts, TSNode root, std::string_view text,
                       std::span<const Span> guests) {
    ankerl::unordered_dense::set<std::uint64_t> words;
    const auto add = [&](std::string_view word) { words.insert(core::hash64(word)); };
    // Nothing of a page is prose alone, so its tree is not asked. PHP is a program too.
    const bool page = is_page(facts.language);
    const auto prose =
        page && facts.language != "php" ? std::vector<Span>{} : Prose(root, page).take();
    auto said = prose.begin();
    auto guest = guests.begin();
    const bool formats = facts.language == "rust";
    each_word(text, [&](std::size_t begin, std::size_t end) {
        while (said != prose.end() && said->end < end) {
            ++said;
        }
        while (guest != guests.end() && guest->end <= begin) {
            ++guest;
        }
        const bool is_said = said != prose.end() && said->begin <= begin;
        const bool in_guest = guest != guests.end() && guest->begin < end;
        if (!is_said || in_guest || in_a_spelled_name(text, begin, end) ||
            (formats && may_be_formatted(text, begin, end))) {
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

    std::string set(std::max<std::size_t>(words.size(), 1), '\0');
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
