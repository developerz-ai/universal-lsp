#include "edit/python_items.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::edit::detail {

using analysis::extract::Span;

ItemLines::Own ItemLines::of(const ImportItem& item) const {
    const auto begin = text_.rfind('\n', item.whole.begin) + 1; // npos + 1 is 0
    const auto end = text_.find('\n', item.whole.end);
    const auto before = text_.substr(0, begin);
    if (end == std::string_view::npos || begin <= range_.begin || end >= range_.end ||
        text_.substr(begin, item.whole.begin - begin).find_first_not_of(" \t") !=
            std::string_view::npos ||
        before.ends_with("\\\n") || before.ends_with("\\\r\n")) {
        return {};
    }
    auto rest = text_.substr(item.whole.end, end - item.whole.end);
    const auto blanks = std::min(rest.find_first_not_of(" \t"), rest.size());
    if (!rest.substr(blanks).starts_with(',') && &item != &items_.back()) {
        return {}; // the next line begins with it
    }
    rest.remove_prefix(std::min(rest.find_first_not_of(" \t,"), rest.size()));
    while (rest.ends_with('\r') || rest.ends_with(' ')) {
        rest.remove_suffix(1);
    }
    if (!rest.empty() && rest.front() != '#') {
        return {};
    }
    return {{static_cast<std::uint32_t>(begin), static_cast<std::uint32_t>(end + 1)},
            rest.empty() ? "" : "  " + std::string(rest)};
}

std::vector<Span> ItemLines::taken_out(const std::vector<const ImportItem*>& stay) const {
    const auto stays = [&](std::size_t i) {
        return std::ranges::find(stay, &items_[i]) != stay.end();
    };
    std::size_t last = 0; // that stays
    for (std::size_t i = 0; i < items_.size(); ++i) {
        last = stays(i) ? i : last;
    }
    std::vector<Span> out;
    for (std::size_t i = 0; i < items_.size(); ++i) {
        if (stays(i)) {
            continue;
        }
        const auto at = items_[i].whole;
        auto gone = of(items_[i]).whole;
        if (gone.begin == gone.end) {
            gone = i < last ? Span{at.begin, behind_comma(at.end)}
                            : Span{from_comma(at.begin), at.end};
        }
        // `till,` has a line of its own, and the comma before `bell)` below it is that one.
        if (!out.empty() && gone.begin <= out.back().end) {
            out.back().end = std::max(out.back().end, gone.end);
        } else {
            out.push_back(gone);
        }
    }
    return out;
}

/// Where the comma behind an item that ends at `at` ends, with the blanks after it.
std::uint32_t ItemLines::behind_comma(std::uint32_t at) const {
    while (at < range_.end && text_[at] != ',') {
        at = text_[at] == '#' ? static_cast<std::uint32_t>(
                                    std::min<std::size_t>(text_.find('\n', at), range_.end))
                              : at + 1;
    }
    at = std::min(at + 1, range_.end);
    while (at < range_.end && (text_[at] == ' ' || text_[at] == '\t')) {
        ++at;
    }
    return at;
}

/// Where the comma before an item that begins at `at` stands; `at` itself where a comment is
/// between them: then a bracket is around it, which may end with a comma.
std::uint32_t ItemLines::from_comma(std::uint32_t at) const {
    auto begin = at;
    while (begin > range_.begin &&
           std::string_view(" \t\r\n\\").find(text_[begin - 1]) != std::string_view::npos) {
        --begin;
    }
    return begin > range_.begin && text_[begin - 1] == ',' ? begin - 1 : at;
}

} // namespace ulsp::edit::detail
