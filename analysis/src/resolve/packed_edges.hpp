// The edges a file owns, as the resolver keeps them between two resolutions of it. The graph
// has them too, by node: these are for whoever saves, ranks or publishes the file next, so
// they are kept small and read whole. 16 bytes an edge were 6.5 MB on django; most follow
// the one before by a step or two, and take three.
#ifndef ULSP_ANALYSIS_SRC_RESOLVE_PACKED_EDGES_HPP
#define ULSP_ANALYSIS_SRC_RESOLVE_PACKED_EDGES_HPP

#include "analysis/resolve/types.hpp"

#include <cstddef>
#include <span>
#include <string>
#include <vector>

namespace ulsp::analysis::resolve {

class PackedEdges {
public:
    PackedEdges() = default;
    explicit PackedEdges(std::span<const ResolvedEdge> edges);

    /// The same edges, in the same order.
    std::vector<ResolvedEdge> edges() const;

    std::size_t memory_bytes() const noexcept { return bytes_.capacity(); }

private:
    std::string bytes_;
};

} // namespace ulsp::analysis::resolve

#endif // ULSP_ANALYSIS_SRC_RESOLVE_PACKED_EDGES_HPP
