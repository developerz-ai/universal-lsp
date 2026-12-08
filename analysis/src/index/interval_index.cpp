#include "analysis/index/interval_index.hpp"

#include <algorithm>

namespace ulsp::analysis::index {

IntervalIndex::IntervalIndex(const SymbolTable& table) {
    // A file's rows are contiguous and in definition order (start ascending,
    // enclosing before enclosed): the order the search needs, and a parent's
    // slot is its row minus the file's first row.
    for (Row r = 0; r < table.size(); ++r) {
        if (!table.live(r)) {
            continue;
        }
        auto& f = files_[std::string(table.path(r))];
        const Row first = f.lines.empty() ? r : f.lines.front().row;
        const auto parent =
            table.parent[r] == SymbolTable::kNoRow ? kNoParent : table.parent[r] - first;
        f.lines.push_back({table.start_line[r], table.end_line[r], r, parent});
        f.bytes.push_back({table.start_byte[r], table.end_byte[r], r, parent});
    }
}

std::optional<Row> IntervalIndex::find(const std::vector<Interval>& v, std::uint32_t p,
                                       bool inclusive) {
    const auto it = std::ranges::upper_bound(v, p, {}, [](const Interval& i) { return i.start; });
    if (it == v.begin()) {
        return std::nullopt;
    }
    auto at = static_cast<std::uint32_t>(it - v.begin() - 1);
    while (at != kNoParent) {
        const auto& i = v[at];
        if (inclusive ? p <= i.end : p < i.end) {
            return i.row;
        }
        at = i.parent;
    }
    return std::nullopt;
}

std::optional<Row> IntervalIndex::at_line(std::string_view path, std::uint32_t line) const {
    const auto it = files_.find(path);
    return it == files_.end() ? std::nullopt : find(it->second.lines, line, true);
}

std::optional<Row> IntervalIndex::at_byte(std::string_view path, std::uint32_t offset) const {
    const auto it = files_.find(path);
    return it == files_.end() ? std::nullopt : find(it->second.bytes, offset, false);
}

} // namespace ulsp::analysis::index
