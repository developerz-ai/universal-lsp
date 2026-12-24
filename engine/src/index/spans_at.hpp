// Which of a file's short spans hold an offset: names, the heads of functions. A scan asks it
// of every place that writes a name, and a file may define as many functions as it has places.
#ifndef ULSP_ENGINE_SRC_INDEX_SPANS_AT_HPP
#define ULSP_ENGINE_SRC_INDEX_SPANS_AT_HPP

#include "analysis/extract/file_facts.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ulsp::indexer {

class SpansAt {
public:
    /// `span_of(row)` for each of `rows` rows; an empty one holds nothing.
    template <class SpanOf>
    SpansAt(std::size_t rows, const SpanOf& span_of) {
        for (std::uint32_t row = 0; row < rows; ++row) {
            const analysis::extract::Span span = span_of(row);
            if (span.begin < span.end) {
                held_.push_back({span.begin, span.end, row, 0});
            }
        }
        std::ranges::stable_sort(held_, {}, &Held::begin); // mostly in order already
        std::uint32_t farthest = 0;
        for (Held& each : held_) {
            each.farthest = farthest = std::max(farthest, each.end);
        }
    }

    /// The rows whose span holds `offset`, ascending. As fast as few spans overlap.
    std::vector<std::uint32_t> at(std::uint32_t offset) const {
        std::vector<std::uint32_t> rows;
        auto it = std::ranges::upper_bound(held_, offset, {}, &Held::begin);
        while (it != held_.begin()) {
            --it;
            if (it->farthest <= offset) {
                break;
            }
            if (it->end > offset) {
                rows.push_back(it->row);
            }
        }
        std::ranges::sort(rows);
        return rows;
    }

private:
    struct Held {
        std::uint32_t begin = 0;
        std::uint32_t end = 0;
        std::uint32_t row = 0;
        std::uint32_t farthest = 0; // the last end of this one and those before it
    };

    std::vector<Held> held_;
};

} // namespace ulsp::indexer

#endif // ULSP_ENGINE_SRC_INDEX_SPANS_AT_HPP
