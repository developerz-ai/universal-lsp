#include "index/code_before.hpp"

#include "analysis/extract/code_words.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"

#include <algorithm>
#include <array>

namespace ulsp::indexer {

using analysis::extract::is_prose;
using analysis::extract::name_byte;

namespace {

bool space(char c) noexcept {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

bool is_comment(TSNode node) {
    return analysis::parse::type_of(node).find("comment") != std::string_view::npos;
}

/// Whether `code` may end with a comment that needs no line of its own.
bool closes_a_comment(std::string_view code) {
    constexpr auto kClosing =
        std::to_array<std::string_view>({"*/", "]]", "-}", "*)", "|#", "#>", "-->"});
    return std::ranges::any_of(kClosing, [&](std::string_view end) { return code.ends_with(end); });
}

} // namespace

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
    if (end == 0 || ts_node_is_null(root_)) {
        return std::nullopt;
    }
    const auto last = static_cast<std::uint32_t>(end - 1);
    TSNode node = ts_node_descendant_for_byte_range(root_, last, last + 1);
    if (ts_node_is_null(node) || !is_comment(node)) {
        return std::nullopt;
    }
    for (TSNode up = analysis::parse::parent_of(node); !ts_node_is_null(up) && is_comment(up);
         up = analysis::parse::parent_of(up)) {
        node = up; // Rust's `doc_comment` in a `line_comment`
    }
    return ts_node_start_byte(node);
}

bool CodeBefore::in_prose(std::size_t begin, std::size_t at) const {
    if (ts_node_is_null(root_)) {
        return false;
    }
    const auto from = static_cast<std::uint32_t>(begin);
    const TSNode node = ts_node_descendant_for_byte_range(root_, from, from + 1);
    if (ts_node_is_null(node) || !is_prose(ts_node_type(node))) {
        return false;
    }
    // Where the quotes are lost a comment is read as a string too: `# of the net.`
    return is_prose(node, quotes_lost_) ||
           text_.substr(begin, at - begin).find('\n') != std::string_view::npos;
}

Accessor CodeBefore::accessor(std::size_t at) const {
    const std::size_t end = this->end(at);
    const auto ends = [&](std::string_view s) { return text_.substr(0, end).ends_with(s); };
    Accessor out;
    if (ends("::")) {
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

std::string_view CodeBefore::receiver(std::size_t at) const {
    const std::size_t end = this->end(at);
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
        if (begin == 0 || (apart && inner.kind == Accessor::Kind::path)) {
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
