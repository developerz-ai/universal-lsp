#include "index/sure_tests.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/whole_sets.hpp"
#include "index/association_users.hpp"
#include "index/test_files.hpp"

#include <algorithm>
#include <deque>
#include <set>
#include <utility>

namespace ulsp::indexer {
namespace {

/// How far `node` is from the change. A route is as near as the one function it names: a framework
/// finds that by its name (`resources :orders`), so the edge to it is no certain one.
std::uint32_t hops_to(const IndexSnapshot& snap, const std::vector<std::uint32_t>& hops,
                      std::uint32_t node) {
    const auto& g = snap.graph();
    const auto row = g.ref(node).row;
    std::uint32_t nearest = hops[node];
    if (nearest != kNoIndex || row == kNoIndex ||
        snap.symbols().kind[row] != analysis::graph::NodeKind::route) {
        return nearest;
    }
    for (const QueryEdge& e : g.out(node)) {
        if (e.candidates == 0 && is_dependency(e.kind) && hops[e.node] != kNoIndex) {
            nearest = std::min(nearest, hops[e.node] + 1);
        }
    }
    return nearest;
}

} // namespace

ProvenHops proven_hops(const IndexSnapshot& snap, std::span<const std::uint32_t> changed,
                       std::uint32_t depth) {
    const auto& g = snap.graph();
    UsesWalk uses(snap);
    AssociationUsers associations(snap);
    std::vector<std::uint32_t> away(g.size(), kNoIndex);
    std::set<std::uint32_t> holders;
    std::deque<std::uint32_t> queue;
    const auto reach = [&](std::uint32_t node, std::uint32_t hops) {
        if (away[node] != kNoIndex) {
            return;
        }
        queue.push_back(node);
        for (const auto twin : g.entity(node)) { // a C/C++ function's are one
            away[twin] = hops;
        }
    };
    for (const auto node : changed) {
        if (node != kNoIndex) {
            reach(node, 0);
        }
    }
    std::uint32_t at_hops = 0; // of the node the walk is at
    WholeSets sets(
        snap, [&](std::uint32_t node) { return away[node] != kNoIndex && away[node] <= at_hops; });
    for (; !queue.empty(); queue.pop_front()) {
        const auto node = queue.front();
        if (away[node] == depth) {
            continue;
        }
        auto edges = uses.users_of(node);
        at_hops = away[node];
        sets.settle(node, edges);
        for (const QueryEdge& e : associations.follow(node, edges)) {
            holders.insert(e.node);
        }
        for (const QueryEdge& e : edges) {
            if (is_dependency(e.kind) && certain(e)) {
                reach(e.node, away[node] + 1);
            }
        }
    }
    std::erase_if(holders, [&](std::uint32_t node) { return away[node] != kNoIndex; });
    return {.away = std::move(away), .holders = {holders.begin(), holders.end()}};
}

void prove(const IndexSnapshot& snap, const std::vector<std::uint32_t>& hops,
           std::span<Doubt> doubts) {
    for (Doubt& doubt : doubts) {
        doubt.hops = doubt.kind == DoubtKind::unused_file ? 0 : hops_to(snap, hops, doubt.node);
    }
}

std::vector<std::string> sure_tests(const IndexSnapshot& snap,
                                    const std::vector<std::uint32_t>& hops) {
    const auto& g = snap.graph();
    std::vector<std::uint32_t> near(snap.files().size(), kNoIndex); // by file: of its nearest
    for (std::uint32_t node = 0; node < hops.size(); ++node) {
        if (hops[node] != kNoIndex) { // a tombstone is in no file, and never reached
            auto& nearest = near[g.ref(node).file];
            nearest = std::min(nearest, hops[node]);
        }
    }
    const TestFiles tests(snap);
    std::vector<std::pair<std::uint32_t, std::uint32_t>> found; // how near, and the file
    for (std::uint32_t file = 0; file < near.size(); ++file) {  // in the order of paths
        if (near[file] != kNoIndex &&
            tests.reached(file, [&](std::uint32_t test) { return hops[test] != kNoIndex; })) {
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
