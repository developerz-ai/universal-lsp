// callers.hpp for a symbol that is several definitions, a container that several files open:
// who uses one of them uses it, and what one place says of another is no use. A use that can mean
// any of them, and nothing else, is proven of it (whole_sets.hpp).
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/whole_sets.hpp"

#include <algorithm>
#include <map>
#include <tuple>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;

template <class Edges>
std::vector<QueryEdge> told_once(std::span<const std::uint32_t> nodes, const Edges& edges_of) {
    if (nodes.size() == 1) {
        return edges_of(nodes.front());
    }
    std::vector<std::uint32_t> own(nodes.begin(), nodes.end());
    std::ranges::sort(own);
    const auto surer = [](const QueryEdge& a, const QueryEdge& b) {
        return std::tuple(!certain(a), a.candidates) < std::tuple(!certain(b), b.candidates);
    };
    std::vector<QueryEdge> out;
    std::map<std::pair<std::uint32_t, EdgeKind>, std::size_t>
        place; // a guess with its certain kind
    for (const auto node : nodes) {
        for (const QueryEdge& e : edges_of(node)) {
            if (std::ranges::binary_search(own, e.node)) {
                continue;
            }
            const auto [at, added] =
                place.try_emplace({e.node, analysis::graph::certain_of(e.kind)}, out.size());
            if (added) {
                out.push_back(e);
            } else if (surer(e, out[at->second])) {
                out[at->second] = e;
            }
        }
    }
    return out;
}

} // namespace

std::vector<QueryEdge> uses_of(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes) {
    auto out = told_once(nodes, [&](std::uint32_t node) { return uses_of(snap, node); });
    // `new Till()` can mean each place of a class in two files: it means the class.
    if (nodes.size() > 1) {
        settle_together(snap, nodes, out);
    }
    return out;
}

std::vector<QueryEdge> used_by(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes) {
    return told_once(nodes, [&](std::uint32_t node) { return snap.graph().entity_out(node); });
}

} // namespace ulsp::indexer
