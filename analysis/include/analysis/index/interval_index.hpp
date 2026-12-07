// `file:line` -> the innermost definition containing it: what turns a diff
// hunk, a stack frame or a grep hit into a symbol.
//
// Per file, intervals sorted by start. Definitions nest properly (a tree), so
// the innermost one containing p is the last interval starting at or before
// p, or one of its ancestors: one binary search, then a walk up the parent
// chain — O(log n + depth).
#ifndef ULSP_ANALYSIS_INDEX_INTERVAL_INDEX_HPP
#define ULSP_ANALYSIS_INDEX_INTERVAL_INDEX_HPP

#include "analysis/index/symbol_table.hpp"

#include <optional>
#include <string_view>
#include <vector>

namespace ulsp::analysis::index {

class IntervalIndex {
public:
    /// Indexes every live row of `table`.
    explicit IntervalIndex(const SymbolTable& table);

    /// Innermost definition containing 0-based `line` of `path`.
    std::optional<Row> at_line(std::string_view path, std::uint32_t line) const;
    /// Innermost definition containing byte `offset` of `path`.
    std::optional<Row> at_byte(std::string_view path, std::uint32_t offset) const;

private:
    struct Interval {
        std::uint32_t start = 0;
        std::uint32_t end = 0; // inclusive for lines, exclusive for bytes
        Row row = 0;
        /// Index of the enclosing interval in the same vector, or kNoParent.
        std::uint32_t parent = 0;
    };

    struct File {
        std::vector<Interval> lines;
        std::vector<Interval> bytes;
    };

    static constexpr std::uint32_t kNoParent = ~std::uint32_t{0};

    static std::optional<Row> find(const std::vector<Interval>& v, std::uint32_t p, bool inclusive);

    StringMap<File> files_;
};

} // namespace ulsp::analysis::index

#endif // ULSP_ANALYSIS_INDEX_INTERVAL_INDEX_HPP
