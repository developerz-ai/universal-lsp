// Lookup-shaped queries: search, relations, views. Which symbol a spec names
// is in symbol_spec.cpp, the walk-shaped ones (impact, paths, cycles) in
// impact.cpp.
#include "engine/index/queries.hpp"

#include "analysis/index/symbol_table.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/whole_sets.hpp"
#include "engine/workspace/config.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::indexer {

using analysis::graph::EdgeKind;

namespace {

std::vector<SearchHit> found(const IndexSnapshot& snap, std::string_view query,
                             analysis::search::SearchOptions options) {
    options.lower = ranked_lower(snap);
    std::vector<SearchHit> out;
    for (const auto& hit : snap.search().search(query, options)) {
        out.push_back({hit.row, hit.score});
    }
    return out;
}

} // namespace

analysis::search::RankedLower ranked_lower(const IndexSnapshot& snap) {
    const auto& config = snap.status().config;
    if (config == nullptr || !config->ranks_any_lower()) {
        return nullptr;
    }
    return [config](std::string_view path) { return config->ranks_lower(path); };
}

std::vector<SearchHit> search(const IndexSnapshot& snap, std::string_view query,
                              std::size_t limit) {
    return found(snap, query, {.limit = limit, .focus_path = {}});
}

std::vector<SearchHit> every_match(const IndexSnapshot& snap, std::string_view query,
                                   const std::function<bool(Row)>& only) {
    return found(snap, query, {.limit = snap.symbols().size(), .focus_path = {}, .only = only});
}

NodeView view(const IndexSnapshot& snap, std::uint32_t node) {
    const NodeRef& ref = snap.graph().ref(node);
    NodeView v;
    v.path = snap.files()[ref.file]->path;
    if (ref.row == kNoIndex) {
        v.kind = "file";
        return v;
    }
    const auto& t = snap.symbols();
    v.row = ref.row;
    v.name = std::string(t.qualified_name(ref.row));
    v.kind = std::string(analysis::graph::to_string(t.kind[ref.row]));
    v.line = t.start_line[ref.row] + 1;
    v.end_line = t.end_line[ref.row] + 1;
    return v;
}

bool app_uses_test(const IndexSnapshot& snap, std::uint32_t user, std::uint32_t used) {
    const auto in_test = [&](std::uint32_t node) {
        return analysis::index::test_path(snap.files()[snap.graph().ref(node).file]->path);
    };
    return in_test(used) && !in_test(user);
}

Relations relations(const IndexSnapshot& snap, std::uint32_t node, bool allow_heuristic) {
    return relations(snap, std::span(&node, 1), allow_heuristic);
}

Relations relations(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                    bool allow_heuristic, std::span<const std::uint32_t> group) {
    Relations out;
    out.subject = nodes.front();
    const auto collect = [&](const std::vector<QueryEdge>& edges, std::vector<Related>& into,
                             std::size_t& left_out) {
        for (const QueryEdge& e : edges) {
            if (e.kind == EdgeKind::contains) {
                continue;
            }
            if (!allow_heuristic && !certain(e)) {
                ++left_out;
                continue;
            }
            into.push_back({e.node, e});
        }
        const auto unlikely = [&](const Related& r) {
            return !certain(r.edge) &&
                   (&into == &out.incoming ? app_uses_test(snap, r.node, out.subject)
                                           : app_uses_test(snap, out.subject, r.node));
        };
        std::sort(into.begin(), into.end(), [&](const Related& a, const Related& b) {
            const NodeView va = view(snap, a.node);
            const NodeView vb = view(snap, b.node);
            return std::make_tuple(static_cast<int>(a.edge.kind), unlikely(a), va.path, va.line,
                                   va.name) < std::make_tuple(static_cast<int>(b.edge.kind),
                                                              unlikely(b), vb.path, vb.line,
                                                              vb.name);
        });
    };
    auto uses = uses_of(snap, nodes);
    settle_together(snap, group, uses);
    collect(uses, out.incoming, out.uncertain_incoming);
    collect(used_by(snap, nodes), out.outgoing, out.uncertain_outgoing);
    return out;
}

} // namespace ulsp::indexer
