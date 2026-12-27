#include "analysis/extract/prose.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "analysis/support/bytes.hpp"

#include <algorithm>
#include <iterator>
#include <limits>
#include <string>
#include <utility>

namespace ulsp::analysis::extract {
namespace {

/// Over every node of a tree, once.
class ProseWalk {
public:
    ProseWalk(TSNode root, std::string_view text, bool page)
        : text_(text), page_(page), errors_(ts_node_has_error(root)),
          lost_(quotes_lost_at(root, text)) {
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
                lists_ += is_list(node) ? 1U : 0U;
                continue;
            }
            add_keyword(node);
            add(node, at, ts_node_end_byte(node));
            at = std::max(at, ts_node_end_byte(node));
            while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
                if (!ts_tree_cursor_goto_parent(cursor.get())) {
                    return;
                }
                add(above.back(), at, ts_node_end_byte(above.back()));
                at = std::max(at, ts_node_end_byte(above.back()));
                lists_ -= is_list(above.back()) ? 1U : 0U;
                above.pop_back();
            }
        }
    }

    ProseFound take() noexcept { return std::move(found_); }

private:
    void add(TSNode node, std::uint32_t begin, std::uint32_t end) {
        if (begin >= end || lists_ != 0) {
            return;
        }
        const Kind kind = kind_of(node);
        if (kind == Kind::page || (kind == Kind::prose && (!errors_ || is_prose(node, lost_)))) {
            found_.prose.push_back(
                {{begin, end}, kind == Kind::page ? ProseKind::page : prose_kind(node)});
        }
    }

    /// `if`: the grammar has no name for the node, and what it spells is a word.
    void add_keyword(TSNode leaf) {
        const auto begin = ts_node_start_byte(leaf);
        const auto end = ts_node_end_byte(leaf);
        if (begin < end && !ts_node_is_named(leaf) && name_byte(text_[begin])) {
            found_.keywords.push_back({begin, end});
        }
    }

    enum class Kind : std::uint8_t { unknown, code, prose, page, may_be_a_list };

    /// Asked of every node: a type's name is read once.
    Kind kind_of(TSNode node) {
        const std::size_t symbol = ts_node_symbol(node);
        if (symbol >= known_.size()) {
            known_.resize(symbol + 1, Kind::unknown);
        }
        if (known_[symbol] == Kind::unknown) {
            const std::string_view type = ts_node_type(node);
            known_[symbol] = may_list_words(type)      ? Kind::may_be_a_list
                             : page_ && type == "text" ? Kind::page
                             : is_prose(type)          ? Kind::prose
                                                       : Kind::code;
        }
        return known_[symbol];
    }

    static ProseKind prose_kind(TSNode node) {
        const std::string_view type = ts_node_type(node);
        return type.find("comment") != std::string_view::npos ? ProseKind::comment
               : is_string(type)                              ? ProseKind::string
                                                              : ProseKind::other;
    }

    bool is_list(TSNode node) {
        return kind_of(node) == Kind::may_be_a_list && word_list(node, text_) != WordList::none;
    }

    std::string_view text_;
    bool page_;
    bool errors_;
    std::uint32_t lost_;
    std::size_t lists_ = 0;   // open around the cursor
    std::vector<Kind> known_; // by grammar symbol
    ProseFound found_;
};

constexpr unsigned kind_bits = 2;
constexpr std::uint64_t kind_mask = (1U << kind_bits) - 1U;
/// Before the stretches, so that a file without any is not one of which nothing is known.
constexpr char known_byte = 1;

} // namespace

ProseFound find_prose(TSNode root, std::string_view text, bool page) {
    return ProseWalk(root, text, page).take();
}

std::string encode_prose(std::span<const Prose> prose, std::string_view text,
                         std::span<const Span> guests) {
    const auto has_word = [&](std::uint32_t begin, std::uint32_t end) {
        return std::ranges::any_of(text.substr(begin, end - begin), name_byte);
    };
    std::vector<Prose> kept;
    auto guest = guests.begin();
    for (const auto& each : prose) {
        const auto& [span, kind] = each;
        while (guest != guests.end() && guest->end <= span.begin) {
            ++guest;
        }
        if ((guest != guests.end() && guest->begin < span.end) || !has_word(span.begin, span.end)) {
            continue;
        }
        // No place is between two lines of a comment, or two strings of a list.
        if (!kept.empty() && kept.back().kind == kind &&
            !has_word(kept.back().span.end, span.begin)) {
            kept.back().span.end = span.end;
        } else {
            kept.push_back(each);
        }
    }
    BytesOut out;
    out.pod(known_byte);
    std::uint32_t at = 0; // where the last one ended
    for (const auto& [span, kind] : kept) {
        out.varint(span.begin - at);
        out.varint(std::uint64_t{span.end - span.begin} << kind_bits |
                   static_cast<std::uint64_t>(kind));
        at = span.end;
    }
    return out.take();
}

ProseMap::ProseMap(std::string_view encoded) : known_(!encoded.empty()) {
    if (!known_) {
        return;
    }
    BytesIn in(encoded, "extract::ProseMap");
    if (in.pod<char>() != known_byte) {
        in.fail("no map of a file's prose");
    }
    std::uint64_t at = 0;
    while (!in.rest().empty()) {
        const std::uint64_t begin = at + in.varint();
        const std::uint64_t said = in.varint();
        const std::uint64_t end = begin + (said >> kind_bits);
        if (begin < at || end <= begin || end > std::numeric_limits<std::uint32_t>::max()) {
            in.fail("a stretch from byte " + std::to_string(begin) + " to " + std::to_string(end));
        }
        prose_.push_back({{static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end)},
                          static_cast<ProseKind>(said & kind_mask)});
        at = end;
    }
}

std::optional<ProseKind> ProseMap::at(std::uint32_t begin, std::uint32_t end) const {
    const auto next = std::ranges::upper_bound(prose_, begin, {},
                                               [](const Prose& each) { return each.span.begin; });
    if (next == prose_.begin()) {
        return std::nullopt;
    }
    const Prose& around = *std::prev(next);
    return end <= around.span.end ? std::optional(around.kind) : std::nullopt;
}

} // namespace ulsp::analysis::extract
