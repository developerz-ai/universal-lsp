// Lookup-shaped queries: handles, symbol specs, search, relations, views.
// The walk-shaped ones (impact, paths, cycles) are in impact.cpp.
#include "engine/index/queries.hpp"

#include "analysis/extract/symbol_key.hpp"
#include "analysis/search/query_parse.hpp"

#include <algorithm>
#include <tuple>

namespace ulsp::indexer {
namespace {

using analysis::graph::EdgeKind;

std::string dotted(std::string_view spec) {
    std::string out;
    for (std::size_t i = 0; i < spec.size(); ++i) {
        if (spec.substr(i, 2) == "::") {
            out += '.';
            ++i;
        } else if (spec[i] == '#' && i != 0) {
            out += '.'; // Ruby / Java docs: Class#method
        } else {
            out += spec[i];
        }
    }
    return out;
}

std::string last_segment(std::string_view qualified) {
    const auto dot = qualified.rfind('.');
    return std::string(dot == std::string_view::npos ? qualified : qualified.substr(dot + 1));
}

/// Best first: higher PageRank, then path, then line.
void rank_rows(const analysis::index::SymbolTable& t, std::vector<Row>& rows) {
    std::sort(rows.begin(), rows.end(), [&](Row a, Row b) {
        return std::make_tuple(-t.pr_score[a], t.path(a), t.start_line[a]) <
               std::make_tuple(-t.pr_score[b], t.path(b), t.start_line[b]);
    });
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
}

std::vector<Row> by_handle(const IndexSnapshot& snap, std::string_view spec) {
    std::string want;
    for (const char c : spec.substr(1)) {
        want += static_cast<char>(c >= 'A' && c <= 'F' ? c - 'A' + 'a' : c);
    }
    return snap.with_handle(want);
}

} // namespace

std::string symbol_handle(const IndexSnapshot& snap, Row row) {
    return snap.symbols().key(row).handle();
}

std::vector<Row> rows_named(const analysis::index::SymbolTable& t, std::string_view name) {
    std::vector<Row> rows;
    for (Row r = 0; r < t.size(); ++r) {
        if (t.live(r) && (t.name(r) == name || t.qualified_name(r) == name)) {
            rows.push_back(r);
        }
    }
    if (rows.empty()) {
        const auto want = analysis::search::normalize(name);
        for (Row r = 0; r < t.size(); ++r) {
            if (t.live(r) && analysis::search::normalize(t.name(r)) == want) {
                rows.push_back(r);
            }
        }
    }
    rank_rows(t, rows);
    return rows;
}

std::vector<Row> resolve_symbol(const IndexSnapshot& snap, std::string_view spec) {
    const auto& t = snap.symbols();
    std::vector<Row> rows;
    if (spec.starts_with('#')) {
        rows = by_handle(snap, spec);
        rank_rows(snap.symbols(), rows);
        return rows;
    }
    std::string_view written = spec; // the name part, as typed
    std::string_view file;
    // `path:A.b`: the last lone `:` whose prefix is an indexed file, so the
    // longest such path wins (`lib:x.cpp:A.b` over `lib`). A `::` is a
    // qualifier. In `file:::A::b`, the file separator precedes a global `::`.
    for (auto colon = spec.find(':'); colon != std::string_view::npos;
         colon = spec.find(':', colon + 1)) {
        const auto prefix = spec.substr(0, colon);
        if (colon > 0 && (spec.substr(colon, 2) != "::" || spec.substr(colon, 3) == ":::") &&
            snap.file_index(prefix)) {
            file = prefix;
            written = spec.substr(colon + 1);
        } else if (spec.substr(colon, 2) == "::") {
            ++colon;
        }
    }
    const bool globally_qualified = written.starts_with("::");
    if (globally_qualified) {
        written.remove_prefix(2);
    }
    std::string exact(written);
    std::ranges::replace(exact, '#', '.'); // Ruby / Java docs: Class#method
    const std::string qualified = dotted(exact);
    const std::string name = last_segment(qualified);
    const bool is_qualified = globally_qualified || qualified != name;
    // Best first: the exact name after spec normalization; then the other spelling
    // of the qualifier (`app.Store` for a stored `app::Store`); then, for a
    // bare name, a case-insensitive match.
    std::vector<Row> respelled;
    std::vector<Row> loose;
    for (const Row r : snap.exact(name)) {
        if (!file.empty() && t.path(r) != file) {
            continue;
        }
        if (is_qualified) {
            if (t.qualified_name(r) == exact) {
                rows.push_back(r);
            } else if (dotted(t.qualified_name(r)) == qualified) {
                respelled.push_back(r);
            }
        } else if (t.name(r) == name || t.qualified_name(r) == name) {
            rows.push_back(r);
        } else if (analysis::search::normalize(t.name(r)) == analysis::search::normalize(name)) {
            loose.push_back(r);
        }
    }
    if (rows.empty()) {
        rows = respelled.empty() ? std::move(loose) : std::move(respelled);
    }
    rank_rows(snap.symbols(), rows);
    return rows;
}

std::vector<SearchHit> search(const IndexSnapshot& snap, std::string_view query,
                              std::size_t limit) {
    std::vector<SearchHit> out;
    for (const auto& hit : snap.search().search(query, {.limit = limit, .focus_path = {}})) {
        out.push_back({hit.row, hit.score});
    }
    return out;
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

Relations relations(const IndexSnapshot& snap, std::uint32_t node, bool allow_heuristic) {
    Relations out;
    out.subject = node;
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
        std::sort(into.begin(), into.end(), [&](const Related& a, const Related& b) {
            const NodeView va = view(snap, a.node);
            const NodeView vb = view(snap, b.node);
            return std::make_tuple(static_cast<int>(a.edge.kind), va.path, va.line, va.name) <
                   std::make_tuple(static_cast<int>(b.edge.kind), vb.path, vb.line, vb.name);
        });
    };
    collect(snap.graph().entity_in(node), out.incoming, out.uncertain_incoming);
    collect(snap.graph().entity_out(node), out.outgoing, out.uncertain_outgoing);
    return out;
}

} // namespace ulsp::indexer
