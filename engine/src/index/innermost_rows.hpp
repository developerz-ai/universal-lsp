// What each byte of one file is in, as enclosing_definition() tells it (engine/index/trace.hpp),
// for a walk that asks it of every place that writes a name: a lockfile has thousands of both.
#ifndef ULSP_ENGINE_SRC_INDEX_INNERMOST_ROWS_HPP
#define ULSP_ENGINE_SRC_INDEX_INNERMOST_ROWS_HPP

#include "engine/index/index_snapshot.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace ulsp::indexer {

class InnermostRows {
public:
    using Row = analysis::index::Row;

    InnermostRows(const IndexSnapshot& snap, std::uint32_t file) {
        const auto& t = snap.symbols();
        std::vector<Row> rows;
        std::vector<std::uint32_t> edges; // where one starts or ends
        for (const Row row : snap.rows_of_file(file)) {
            if (t.live(row) && t.start_byte[row] < t.end_byte[row]) {
                rows.push_back(row);
                edges.insert(edges.end(), {t.start_byte[row], t.end_byte[row]});
            }
        }
        const auto starts = [&](Row row) { return t.start_byte[row]; };
        std::ranges::stable_sort(rows, {}, starts);
        std::ranges::sort(edges);
        std::set<std::pair<std::uint32_t, std::size_t>> open; // by start: the last is innermost
        std::set<std::pair<std::uint32_t, std::size_t>> ends;
        std::size_t next = 0;
        for (const auto at : edges) {
            for (; !ends.empty() && ends.begin()->first <= at; ends.erase(ends.begin())) {
                const auto closed = ends.begin()->second;
                open.erase({starts(rows[closed]), closed});
            }
            for (; next < rows.size() && starts(rows[next]) <= at; ++next) {
                open.emplace(starts(rows[next]), next);
                ends.emplace(t.end_byte[rows[next]], next);
            }
            from_.emplace_back(at, open.empty() ? kNoIndex : rows[open.rbegin()->second]);
        }
    }

    std::optional<Row> at(std::uint32_t byte) const {
        const auto it =
            std::ranges::upper_bound(from_, byte, {}, &std::pair<std::uint32_t, Row>::first);
        return it == from_.begin() || std::prev(it)->second == kNoIndex
                   ? std::nullopt
                   : std::optional(std::prev(it)->second);
    }

private:
    /// From each of these bytes to the next: the innermost row, kNoIndex for none.
    std::vector<std::pair<std::uint32_t, Row>> from_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_INNERMOST_ROWS_HPP
