// A method and what it overrides, both ways: who calls the one may run the other
// (callers.hpp), and none of them writes its name (NameUses::through).
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/reference_sites.hpp"

#include <algorithm>
#include <map>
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
        for (const QueryEdge& e : g.entity_out(from, EdgeKind::overrides)) {
            if (seen.insert(g.canonical(e.node)).second) {
                out.push_back(e.node);
            }
        }
    };
    above(node);
    for (std::size_t i = 0; i < out.size(); ++i) {
        above(out[i]);
    }
    return out;
}

std::vector<std::uint32_t> overridden_beside(const IndexSnapshot& snap, std::uint32_t node) {
    constexpr std::size_t kMostClasses = 256; // far past what takes one mixin in
    const auto& g = snap.graph();
    const auto& t = snap.symbols();
    std::vector<std::uint32_t> out;
    const Row method = g.ref(node).row;
    const Row owner = method == kNoIndex ? SymbolTable::kNoRow : t.parent[method];
    if (owner == SymbolTable::kNoRow || t.kind[method] != NodeKind::method ||
        !analysis::graph::names_type(t.kind[owner])) {
        return out;
    }
    std::set<std::uint32_t> known{g.canonical(snap.row_node(owner))};
    /// Behind each of `classes`, from the one at `from` on: what is built on it, or it on.
    const auto climb = [&](std::vector<std::uint32_t>& classes, std::size_t from, bool up) {
        for (const QueryEdge& e : up ? g.entity_out(classes[from], EdgeKind::extends)
                                     : g.entity_in(classes[from], EdgeKind::extends)) {
            if (certain(e) && known.size() < kMostClasses &&
                known.insert(g.canonical(e.node)).second) {
                classes.push_back(g.canonical(e.node));
            }
        }
    };
    std::vector<std::uint32_t> heirs(known.begin(), known.end());
    for (std::size_t i = 0; i < heirs.size(); ++i) {
        climb(heirs, i, false);
    }
    std::vector<std::uint32_t> beside(heirs.begin() + 1, heirs.end());
    const auto built = beside.size();
    std::map<std::uint32_t, std::uint32_t> named; // the class of each other method of the name
    for (std::size_t i = 0; i < beside.size(); ++i) {
        if (i == built) { // the first that is none of them
            for (const Row row : snap.exact(t.name(method))) {
                if (t.kind[row] == NodeKind::method && t.name(row) == t.name(method) &&
                    t.parent[row] != SymbolTable::kNoRow) {
                    named.emplace(g.canonical(snap.row_node(t.parent[row])), snap.row_node(row));
                }
            }
        }
        if (const auto has = named.find(beside[i]); has != named.end()) {
            out.push_back(has->second); // it overrides what is above it
        } else {
            climb(beside, i, true);
        }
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
        for (QueryEdge e : g.entity_in(of, EdgeKind::overrides)) {
            if (seen.insert(g.canonical(e.node)).second) {
                e.provenance = sure ? e.provenance : analysis::graph::Provenance::heuristic;
                out.push_back(e);
            }
        }
    };
    below(node, true);
    for (std::size_t i = 0; i < out.size(); ++i) {
        below(out[i].node, certain(out[i]));
    }
    return out;
}

bool runs_unnamed(const IndexSnapshot& snap, Row row) {
    const auto& defs = snap.files()[snap.row_file(row)]->extracted->surface().defs;
    return (defs.modifiers[snap.row_def(row)] & analysis::extract::modifier::implicit) != 0;
}

void through_bases(const IndexSnapshot& snap, std::uint32_t node, NameUses& out) {
    const auto& g = snap.graph();
    out.overridden = overridden_by(snap, node);
    for (const auto beside : overridden_beside(snap, node)) {
        if (std::ranges::find(out.overridden, beside) == out.overridden.end()) {
            out.overridden.push_back(beside);
        }
    }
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
            const auto& facts = snap.files()[ref.file]->extracted->surface();
            const auto def = snap.row_def(ref.row);
            // What a Rust `impl Drop for Till` has, the trait has.
            return (facts.defs.modifiers[def] & analysis::extract::modifier::override_) != 0 ||
                   (facts.language == "rust" && !facts.receiver_of(def).empty());
        });
    out.implicit = std::ranges::any_of(
        g.entity(node), [&](std::uint32_t twin) { return runs_unnamed(snap, g.ref(twin).row); });
}

} // namespace ulsp::indexer
