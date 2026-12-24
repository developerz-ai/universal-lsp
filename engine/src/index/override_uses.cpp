// A method and what it overrides, both ways: who calls the one may run the other
// (callers.hpp), and none of them writes its name (NameUses::through).
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;
using analysis::index::Row;
using analysis::index::SymbolTable;

namespace {

/// Whether `node` is a member of a type: asked of every node a walk comes by.
bool may_be_overridden(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& t = snap.symbols();
    const Row row = snap.graph().ref(node).row;
    return row != kNoIndex && !analysis::graph::names_type(t.kind[row]) &&
           (t.kind[row] == NodeKind::method || t.parent[row] != SymbolTable::kNoRow);
}

} // namespace

std::vector<std::uint32_t> overridden_by(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    std::vector<std::uint32_t> out;
    if (!may_be_overridden(snap, node)) {
        return out;
    }
    std::set<std::uint32_t> seen{g.canonical(node)};
    const auto above = [&](std::uint32_t from) {
        for (const auto twin : g.entity(from)) {
            for (const QueryEdge& e : g.out(twin)) {
                if (e.kind == EdgeKind::overrides && seen.insert(g.canonical(e.node)).second) {
                    out.push_back(e.node);
                }
            }
        }
    };
    above(node);
    for (std::size_t i = 0; i < out.size(); ++i) {
        above(out[i]);
    }
    return out;
}

std::vector<QueryEdge> overriders_of(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    std::vector<QueryEdge> out;
    if (!may_be_overridden(snap, node)) {
        return out;
    }
    std::set<std::uint32_t> seen{g.canonical(node)};
    const auto below = [&](std::uint32_t of, bool sure) {
        for (const auto twin : g.entity(of)) {
            for (QueryEdge e : g.in(twin)) {
                if (e.kind == EdgeKind::overrides && seen.insert(g.canonical(e.node)).second) {
                    e.provenance = sure ? e.provenance : analysis::graph::Provenance::heuristic;
                    out.push_back(e);
                }
            }
        }
    };
    below(node, true);
    for (std::size_t i = 0; i < out.size(); ++i) {
        below(out[i].node, certain(out[i]));
    }
    return out;
}

void through_bases(const IndexSnapshot& snap, std::uint32_t node, NameUses& out) {
    const auto& g = snap.graph();
    out.overridden = overridden_by(snap, node);
    std::set<std::uint32_t> users;
    for (const auto base : out.overridden) {
        for (const QueryEdge& e : g.entity_in(base)) {
            if (is_dependency(e.kind) && g.canonical(e.node) != g.canonical(node)) {
                users.insert(e.node);
            }
        }
    }
    out.through = users.size();
    out.overrides_unseen =
        out.overridden.empty() && std::ranges::any_of(g.entity(node), [&](std::uint32_t twin) {
            const auto& ref = g.ref(twin);
            const auto& defs = snap.files()[ref.file]->extracted->surface().defs;
            return (defs.modifiers[snap.row_def(ref.row)] &
                    analysis::extract::modifier::override_) != 0;
        });
}

} // namespace ulsp::indexer
