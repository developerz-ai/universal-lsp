#include "index/code_before.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/extract/prose.hpp"

#include <algorithm>
#include <array>
#include <iterator>

namespace ulsp::indexer {

using analysis::extract::is_prose;
using analysis::extract::name_byte;
using analysis::extract::Span;

namespace {

bool space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

/// Whether `a::b` of the language is a path. In these the sign gives a type, as in `total :: Int`,
/// puts one element before a list, `total :: rest`, or stands around a label.
bool joins_a_path(std::string_view language) {
    constexpr auto kOthers = std::to_array<std::string_view>(
        {"elixir", "elm", "erlang", "haskell", "julia", "lua", "luau", "ocaml", "sql"});
    return std::ranges::find(kOthers, language) == kOthers.end();
}

/// The one of `spans`, in order, that has byte `at`; null for none.
template <class Of, class Spans>
const typename Spans::value_type* around(const Spans& spans, std::size_t at, const Of& span) {
    const auto next = std::ranges::upper_bound(
        spans, at, {}, [&](const auto& each) { return std::size_t{span(each).begin}; });
    return next == spans.begin() || span(*std::prev(next)).end <= at ? nullptr : &*std::prev(next);
}

} // namespace

bool closes_a_comment(std::string_view code) {
    constexpr auto kClosing =
        std::to_array<std::string_view>({"*/", "-}", "*)", "|#", "#>", "-->"});
    if (code.ends_with(']')) { // Lua's `]]`, and `]==]` of a comment that began with as many
        const auto before = code.find_last_not_of('=', code.size() - 2);
        return code.size() > 1 && before != std::string_view::npos && code[before] == ']';
    }
    return std::ranges::any_of(kClosing, [&](std::string_view end) { return code.ends_with(end); });
}

std::size_t CodeBefore::end(std::size_t at) const {
    for (;;) {
        const std::size_t from = at;
        while (at > 0 && space(text_[at - 1])) {
            --at;
        }
        const bool crossed = text_.substr(at, from - at).find('\n') != std::string_view::npos;
        const auto begin =
            crossed || closes_a_comment(text_.substr(0, at)) ? comment(at) : std::nullopt;
        if (!begin) {
            return at;
        }
        at = *begin;
    }
}

std::optional<std::size_t> CodeBefore::comment(std::size_t end) const {
    if (end == 0 || tree_ == nullptr) {
        return std::nullopt;
    }
    const auto* found =
        around(read_->no_code(*tree_).comments, end - 1, [](const Span& span) { return span; });
    return found == nullptr ? std::nullopt : std::optional(std::size_t{found->begin});
}

bool CodeBefore::in_prose(std::size_t begin, std::size_t at) const {
    if (tree_ == nullptr) {
        return false;
    }
    if (around(read_->no_code(*tree_).prose, begin,
               [](const analysis::extract::Prose& prose) { return prose.span; }) != nullptr) {
        return true;
    }
    // Where the quotes are lost a comment is read as a string too: `# of the net.`
    const TSNode root = ts_tree_root_node(tree_->tree.get());
    if (!ts_node_has_error(root) ||
        text_.substr(begin, at - begin).find('\n') == std::string_view::npos) {
        return false;
    }
    const auto from = static_cast<std::uint32_t>(begin);
    const TSNode node = ts_node_descendant_for_byte_range(root, from, from + 1);
    return !ts_node_is_null(node) && is_prose(ts_node_type(node));
}

Accessor CodeBefore::accessor(std::size_t at) const {
    const std::size_t end = this->end(at);
    const auto ends = [&](std::string_view s) { return text_.substr(0, end).ends_with(s); };
    Accessor out;
    if (ends("::")) {
        if (tree_ != nullptr && !joins_a_path(tree_->language->id())) {
            return {};
        }
        out = {Accessor::Kind::path, end - 2};
    } else if (ends(".")) {
        if (ends("..")) {
            return {}; // a spread or a range
        }
        const bool optional = ends("?.") || ends("&.") || ends("!.");
        out = {Accessor::Kind::member, end - (optional ? 2U : 1U)};
    } else if (rules_.arrow && ends("->")) {
        out = {Accessor::Kind::member, end - (ends("?->") ? 3U : 2U)};
    } else if (rules_.colon && ends(":") && end == at) {
        out = {Accessor::Kind::member, end - 1};
    }
    return out.kind == Accessor::Kind::none || in_prose(out.begin, at) ? Accessor{} : out;
}

bool CodeBefore::from_root(std::size_t at) const {
    if (tree_ == nullptr) {
        return true;
    }
    const auto from = static_cast<std::uint32_t>(at);
    const TSNode sign =
        ts_node_descendant_for_byte_range(ts_tree_root_node(tree_->tree.get()), from, from + 2);
    return ts_node_is_null(sign) || std::string_view(ts_node_type(sign)) != "::" ||
           ts_node_is_null(ts_node_prev_sibling(sign));
}

std::string_view CodeBefore::receiver(std::size_t at) const {
    const std::size_t end = this->end(at);
    if (end != at && text_.substr(at, 2) == "::" && from_root(at)) {
        return {}; // `const ::a`, `return ::a`
    }
    std::size_t begin = end;
    for (;;) {
        std::size_t word = begin;
        while (word > 0 &&
               (name_byte(text_[word - 1]) || text_[word - 1] == '$' || text_[word - 1] == '@')) {
            --word;
        }
        if (word == begin) {
            break;
        }
        const Accessor inner = accessor(word);
        if (inner.kind == Accessor::Kind::none) {
            return text_.substr(word, end - word);
        }
        begin = this->end(inner.begin);
        const bool apart =
            begin != inner.begin &&
            text_.substr(begin, inner.begin - begin).find('\n') == std::string_view::npos;
        if (begin == 0 || (apart && inner.kind == Accessor::Kind::path && from_root(inner.begin))) {
            return text_.substr(word, end - word); // `::a.b`, `return ::a::b`: from the root
        }
    }
    if (begin == 0) {
        return {};
    }
    if (text_[begin - 1] != ')') {
        // `{ .run = 1 }`, `Kind.run` spelled `.run`: nothing is before it.
        const bool expression =
            std::string_view("]}>\"'`!?").find(text_[begin - 1]) != std::string_view::npos;
        return expression || begin != end ? "?" : std::string_view{};
    }
    constexpr std::size_t furthest = 400;
    std::size_t depth = 0;
    for (std::size_t i = begin; i > 0 && begin - i < furthest; --i) {
        const char c = text_[i - 1];
        if ((c == ')' || c == '(') && in_prose(i - 1, i)) {
            continue; // of `require('./a(b')`
        }
        depth += c == ')' ? 1U : 0U;
        if (c != '(' || --depth != 0) {
            continue;
        }
        const std::size_t stop = this->end(i - 1);
        std::size_t word = stop;
        while (word > 0 && name_byte(text_[word - 1])) {
            --word;
        }
        const auto called = text_.substr(word, stop - word);
        const bool loads = called == "require" || called == "import" || called == "__import__" ||
                           called == "import_module";
        return loads ? called : "?";
    }
    return "?";
}

} // namespace ulsp::indexer
