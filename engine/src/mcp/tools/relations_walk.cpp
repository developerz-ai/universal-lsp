#include "mcp/tools/relations_walk.hpp"

#include "engine/index/queries.hpp"
#include "engine/index/whole_sets.hpp"
#include "index/association_users.hpp"

#include <deque>
#include <set>
#include <utility>

namespace ulsp::mcp {
namespace {

using analysis::graph::EdgeKind;

bool wanted(std::string_view direction, EdgeKind kind) {
    if (direction == "callers" || direction == "callees") {
        return analysis::graph::is_call(kind); // a trait implemented or a type named is no call
    }
    if (direction == "references" || direction == "tests") {
        return indexer::is_dependency(kind) && kind != EdgeKind::imports &&
               kind != EdgeKind::exports;
    }
    if (direction == "implementations") {
        return kind == EdgeKind::implements || kind == EdgeKind::extends ||
               kind == EdgeKind::extends_candidate;
    }
    if (direction == "overrides") {
        return kind == EdgeKind::overrides;
    }
    return kind == EdgeKind::imports; // imports / importers
}

} // namespace

bool incoming(std::string_view direction) {
    return direction == "callers" || direction == "references" || direction == "implementations" ||
           direction == "tests" || direction == "importers";
}

Walk walk(const indexer::IndexSnapshot& snap, indexer::SymbolNodes start,
          std::span<const std::uint32_t> group, std::string_view direction, std::uint32_t depth,
          bool certain_only) {
    const auto& g = snap.graph();
    std::vector<Reached> out;
    std::set<std::uint32_t> guessed;
    std::vector<bool> seen(g.size(), false);
    // A C/C++ function's nodes are one: seen together.
    const auto mark = [&](std::uint32_t node) {
        for (const auto twin : g.entity(node)) {
            seen[twin] = true;
        }
    };
    std::deque<std::pair<std::uint32_t, std::uint32_t>> queue;
    for (const auto node : start) {
        mark(node);
        queue.emplace_back(node, 0);
    }
    if (direction == "tests") { // one of what overrides a method is of what that promises
        for (const auto& e : indexer::overriders_of(snap, start.front())) {
            if (certain_only && !indexer::certain(e)) {
                guessed.insert(e.node);
                continue;
            }
            mark(e.node);
            out.push_back({e.node, 1, e, false, false, start.front()});
            queue.emplace_back(e.node, 1);
        }
    }
    const bool in = incoming(direction);
    indexer::UsesWalk uses(snap);
    indexer::AssociationUsers associations(snap);
    std::set<std::uint32_t> holders;
    while (!queue.empty()) {
        const auto [n, d] = queue.front();
        queue.pop_front();
        if (d == depth) {
            continue;
        }
        const bool both = direction == "overrides";
        // All the references of what is asked about, and from there on who uses what.
        auto edges = !in && !both ? g.entity_out(n) : d == 0 ? uses.uses_of(n) : uses.users_of(n);
        if (in && d == 0) {
            indexer::settle_together(snap, group, edges);
        }
        if (in && certain_only && depth > 1) { // of one hop the edges are told as they are
            for (const auto& e : associations.follow(n, edges)) {
                if (wanted(direction, e.kind) && !seen[e.node] && holders.insert(e.node).second) {
                    out.push_back({e.node, d + 1, e, false, false, n});
                }
            }
        }
        const std::size_t ins = edges.size();
        if (both) {
            const auto outgoing = g.entity_out(n);
            edges.insert(edges.end(), outgoing.begin(), outgoing.end());
        }
        for (std::size_t i = 0; i < edges.size(); ++i) {
            const auto& e = edges[i];
            if (!wanted(direction, e.kind) || seen[e.node]) {
                continue;
            }
            if (certain_only && !indexer::certain(e)) {
                guessed.insert(e.node);
                continue;
            }
            mark(e.node);
            if (!holders.contains(e.node)) {
                out.push_back({e.node, d + 1, e, false, both && i >= ins, n});
            }
            queue.emplace_back(e.node, d + 1);
        }
    }
    std::set<std::uint32_t> unseen;
    for (const auto n : guessed) {
        if (!seen[n]) {
            unseen.insert(g.canonical(n));
        }
    }
    return {std::move(out), unseen.size()};
}

} // namespace ulsp::mcp
