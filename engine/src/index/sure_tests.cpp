#include "index/sure_tests.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "index/test_files.hpp"

#include <algorithm>
#include <deque>
#include <utility>

namespace ulsp::indexer {

std::vector<std::string> sure_tests(const IndexSnapshot& snap,
                                    std::span<const std::uint32_t> changed, std::uint32_t depth) {
    const auto& g = snap.graph();
    UsesWalk uses(snap);
    std::vector<std::uint32_t> away(g.size(), kNoIndex); // by node: the hops from the change
    std::vector<std::uint32_t> near(snap.files().size(), kNoIndex); // by file: of its nearest
    std::deque<std::uint32_t> queue;
    const auto reach = [&](std::uint32_t node, std::uint32_t hops) {
        if (away[node] != kNoIndex) {
            return;
        }
        queue.push_back(node);
        for (const auto twin : g.entity(node)) { // a C/C++ function's are one
            away[twin] = hops;
            auto& nearest = near[g.ref(twin).file];
            nearest = std::min(nearest, hops);
        }
    };
    for (const auto node : changed) {
        if (node != kNoIndex) {
            reach(node, 0);
        }
    }
    for (; !queue.empty(); queue.pop_front()) {
        const auto node = queue.front();
        if (away[node] == depth) {
            continue;
        }
        for (const QueryEdge& e : uses.uses_of(node)) {
            if (is_dependency(e.kind) && certain(e)) {
                reach(e.node, away[node] + 1);
            }
        }
    }
    const TestFiles tests(snap);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> found; // how near, and the file
    for (std::uint32_t file = 0; file < near.size(); ++file) {  // in the order of paths
        if (near[file] != kNoIndex &&
            tests.reached(file, [&](std::uint32_t test) { return away[test] != kNoIndex; })) {
            found.emplace_back(near[file], file);
        }
    }
    std::ranges::sort(found);
    std::vector<std::string> out;
    std::ranges::transform(found, std::back_inserter(out),
                           [&](const auto& each) { return snap.files()[each.second]->path; });
    return out;
}

} // namespace ulsp::indexer
