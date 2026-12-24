// What analysis asks tree-sitter for, counted: the work a test compares at two
// sizes instead of the time it took, which load on the machine and a sanitizer
// build both change. A count is exact, so a bound on it stays tight.
//
// Linked with GNU ld's --wrap (tests/analysis/CMakeLists.txt, Linux only):
// every call from analysis into the wrapped functions passes through
// tree_reads.cpp. tree-sitter's calls to itself are not counted.
#ifndef ULSP_TESTS_ANALYSIS_TREE_READS_HPP
#define ULSP_TESTS_ANALYSIS_TREE_READS_HPP

#include <cstdint>

namespace ulsp::analysis::test {

struct TreeReads {
    /// ts_node_child(n, i) and the other reads by index count from the first
    /// child: i + 1 steps each. A loop over i is quadratic.
    std::uint64_t index_steps = 0;
    /// ts_node_start_byte calls.
    std::uint64_t start_reads = 0;
    /// Every other way to a node: a cursor step is one; a field lookup scans
    /// the node's children (charged the count, an upper bound); a descent to a byte
    /// range every child it passes on each level, and so does a parent or a sibling,
    /// which tree-sitter finds from the root. Read per child of a wide node, or of
    /// anything below one, it is quadratic.
    std::uint64_t walk_steps = 0;

    std::uint64_t steps() const noexcept { return index_steps + walk_steps; }
};

/// The counts since the last reset_tree_reads().
TreeReads tree_reads() noexcept;
void reset_tree_reads() noexcept;

} // namespace ulsp::analysis::test

#endif // ULSP_TESTS_ANALYSIS_TREE_READS_HPP
