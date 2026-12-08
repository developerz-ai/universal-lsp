#include "analysis/search/prefix.hpp"

#include "analysis/search/query_parse.hpp"

#include <algorithm>

namespace ulsp::analysis::search {

void PrefixIndex::add(std::uint32_t row, std::string_view name) {
    const auto norm = normalize(name);
    entries_.push_back(
        {static_cast<std::uint32_t>(buffer_.size()), static_cast<std::uint32_t>(norm.size()), row});
    buffer_ += norm;
}

void PrefixIndex::save(BytesOut& out) const {
    out.str(buffer_);
    out.pods(entries_);
}

void PrefixIndex::load(BytesIn& in) {
    buffer_ = std::string(in.str());
    entries_ = in.pods<Entry>();
    for (const auto& e : entries_) {
        if (std::uint64_t{e.offset} + e.length > buffer_.size()) {
            in.fail("a prefix entry points outside its buffer");
        }
    }
}

void PrefixIndex::finish() {
    std::ranges::sort(entries_, [this](const Entry& a, const Entry& b) {
        const auto ka = key(a);
        const auto kb = key(b);
        return ka != kb ? ka < kb : a.row < b.row;
    });
}

std::vector<std::uint32_t> PrefixIndex::exact(std::string_view name) const {
    const auto norm = normalize(name);
    auto lo = std::ranges::lower_bound(entries_, std::string_view(norm), {},
                                       [this](const Entry& e) { return key(e); });
    std::vector<std::uint32_t> out;
    for (; lo != entries_.end() && key(*lo) == norm; ++lo) {
        out.push_back(lo->row);
    }
    return out;
}

std::vector<std::uint32_t> PrefixIndex::prefix(std::string_view prefix, std::size_t limit) const {
    const auto norm = normalize(prefix);
    if (norm.empty()) {
        return {};
    }
    auto it = std::ranges::lower_bound(entries_, std::string_view(norm), {},
                                       [this](const Entry& e) { return key(e); });
    std::vector<Entry> found;
    // Collect a bounded window, then prefer the shortest completions.
    for (; it != entries_.end() && key(*it).starts_with(norm) && found.size() < limit * 4; ++it) {
        found.push_back(*it);
    }
    std::ranges::stable_sort(found, {}, [](const Entry& e) { return e.length; });
    std::vector<std::uint32_t> out;
    for (std::size_t i = 0; i < found.size() && out.size() < limit; ++i) {
        out.push_back(found[i].row);
    }
    return out;
}

} // namespace ulsp::analysis::search
