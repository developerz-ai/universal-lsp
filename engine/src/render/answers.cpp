#include "engine/render/answers.hpp"

#include "engine/core/hash.hpp"
#include "engine/core/mapped_file.hpp"

#include <array>
#include <cstdio>
#include <map>
#include <tuple>

namespace ulsp::render {
namespace {

using indexer::IndexSnapshot;
using indexer::NodeView;

std::string location(const NodeView& v) {
    return v.line == 0 ? v.path : v.path + ":" + std::to_string(v.line);
}

std::string pad(std::string s, std::size_t width) {
    if (s.size() < width) {
        s.append(width - s.size(), ' ');
    }
    return s;
}

/// `kind  name  path:line  #handle`
std::string node_line(const IndexSnapshot& snap, std::uint32_t node) {
    const NodeView v = view(snap, node);
    std::string out = pad(v.kind, 10) + " ";
    if (!v.name.empty()) {
        out += pad(v.name, 28) + " ";
    }
    out += location(v);
    if (v.row) {
        out += "  " + indexer::symbol_handle(snap, *v.row);
    }
    return out;
}

std::string edge_label(const indexer::QueryEdge& e) {
    std::string label(analysis::graph::to_string(e.kind));
    if (e.candidates != 0) {
        label += " (1 of " + std::to_string(e.candidates) + ")";
    } else if (e.provenance == analysis::graph::Provenance::heuristic ||
               e.provenance == analysis::graph::Provenance::synthesized) {
        label += " (" + std::string(analysis::graph::to_string(e.provenance)) + ")";
    }
    return label;
}

/// One line of a definition's text: its signature, read from disk only when
/// the file still holds the indexed bytes.
std::optional<std::string> signature(const IndexSnapshot& snap, const std::filesystem::path& root,
                                     indexer::Row row) {
    const auto& record = *snap.files()[snap.row_file(row)];
    const auto& facts = record.extracted->facts();
    const auto span = facts.defs.signature[snap.row_def(row)];
    if (span.empty()) {
        return std::nullopt;
    }
    auto file = core::MappedFile::open(root / record.path);
    if (!file || core::hash128(file.value().view()) != record.content ||
        span.end > file.value().view().size()) {
        return std::nullopt;
    }
    std::string text(file.value().view().substr(span.begin, span.end - span.begin));
    for (char& c : text) {
        c = (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
    }
    constexpr std::size_t max_signature = 200;
    if (text.size() > max_signature) {
        text.resize(max_signature);
        text += "...";
    }
    return text;
}

rpc::MutVal edges_json(rpc::MutDoc& doc, const IndexSnapshot& snap,
                       const std::vector<indexer::Related>& related) {
    const auto arr = doc.array();
    for (const auto& r : related) {
        const auto item = node_json(doc, snap, r.node);
        doc.set(item, "edge", doc.string(analysis::graph::to_string(r.edge.kind)));
        doc.set(item, "provenance", doc.string(analysis::graph::to_string(r.edge.provenance)));
        doc.set(item, "candidates", doc.integer(r.edge.candidates));
        doc.push(arr, item);
    }
    return arr;
}

} // namespace

rpc::MutVal node_json(rpc::MutDoc& doc, const IndexSnapshot& snap, std::uint32_t node) {
    const NodeView v = view(snap, node);
    const auto obj = doc.object();
    doc.set(obj, "path", doc.string(v.path));
    doc.set(obj, "kind", doc.string(v.kind));
    if (v.row) {
        doc.set(obj, "name", doc.string(v.name));
        doc.set(obj, "line", doc.integer(v.line));
        doc.set(obj, "end_line", doc.integer(v.end_line));
        doc.set(obj, "handle", doc.string(indexer::symbol_handle(snap, *v.row)));
    }
    return obj;
}

Rendered search(const IndexSnapshot& snap, std::string_view query,
                const std::vector<indexer::SearchHit>& hits, JsonOut out) {
    Rendered r;
    r.summary = std::to_string(hits.size()) + " matches for \"" + std::string(query) + "\"";
    r.text = r.summary + "\n";
    const auto arr = out.doc.array();
    for (const auto& hit : hits) {
        const auto node = snap.row_node(hit.row);
        r.text += "  " + node_line(snap, node) + "\n";
        const auto item = node_json(out.doc, snap, node);
        out.doc.set(item, "score", out.doc.number(static_cast<double>(hit.score)));
        out.doc.push(arr, item);
    }
    out.doc.set(out.data, "query", out.doc.string(query));
    out.doc.set(out.data, "hits", arr);
    return r;
}

Rendered symbols(const IndexSnapshot& snap, const std::filesystem::path& root,
                 std::string_view spec, const std::vector<indexer::Row>& rows, JsonOut out,
                 const indexer::History* history) {
    Rendered r;
    r.summary = rows.empty()
                    ? "no symbol matches \"" + std::string(spec) + "\""
                    : std::to_string(rows.size()) + " symbols match \"" + std::string(spec) + "\"";
    r.text = r.summary + "\n";
    const auto arr = out.doc.array();
    const auto docs = indexer::doc_mentions(snap, root, rows, 5); // once for every overload
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto row = rows[i];
        const auto node = snap.row_node(row);
        const NodeView v = view(snap, node);
        const auto& t = snap.symbols();
        r.text += "\n" + v.kind + " " + v.name + "  " + v.path + ":" + std::to_string(v.line) +
                  "-" + std::to_string(v.end_line) + "  " + indexer::symbol_handle(snap, row) +
                  "\n";
        const auto item = node_json(out.doc, snap, node);
        if (const auto sig = signature(snap, root, row)) {
            r.text += "  " + *sig + "\n";
            out.doc.set(item, "signature", out.doc.string(*sig));
        }
        if (const auto doc = t.doc_head(row); !doc.empty()) {
            r.text += "  doc: " + std::string(doc) + "\n";
            out.doc.set(item, "doc", out.doc.string(doc));
        }
        const auto rel = indexer::relations(snap, node, true);
        std::array<char, 32> pr{};
        std::snprintf(pr.data(), pr.size(), "%.6f", static_cast<double>(t.pr_score[row]));
        r.text += "  in " + std::to_string(rel.incoming.size()) + ", out " +
                  std::to_string(rel.outgoing.size()) + ", pagerank " + pr.data() + "\n";
        if (history != nullptr) {
            const auto handle = indexer::symbol_handle(snap, row);
            r.text += history->describe(handle, v.path, "  ");
            if (const std::string lines = history->describe(handle, v.path, ""); !lines.empty()) {
                out.doc.set(item, "history", out.doc.string(lines.substr(0, lines.size() - 1)));
            }
        }
        const auto& mentions = docs.rows[i];
        r.text += indexer::describe_mentions(mentions, "  ");
        const auto docs_json = out.doc.array();
        for (const auto& m : mentions) {
            out.doc.push(docs_json, out.doc.string(m.path + ":" + std::to_string(m.line)));
        }
        out.doc.set(item, "docs", docs_json);
        out.doc.set(item, "incoming",
                    out.doc.integer(static_cast<std::int64_t>(rel.incoming.size())));
        out.doc.set(item, "outgoing",
                    out.doc.integer(static_cast<std::int64_t>(rel.outgoing.size())));
        out.doc.set(item, "pagerank", out.doc.number(static_cast<double>(t.pr_score[row])));
        out.doc.push(arr, item);
    }
    out.doc.set(out.data, "query", out.doc.string(spec));
    out.doc.set(out.data, "symbols", arr);
    return r;
}

Rendered relations(const IndexSnapshot& snap, const indexer::Relations& rel, JsonOut out) {
    Rendered r;
    const auto more = [](std::size_t uncertain) {
        return uncertain == 0 ? std::string()
                              : ", +" + std::to_string(uncertain) +
                                    " uncertain (--allow-heuristic lists them)";
    };
    r.summary = node_line(snap, rel.subject) + ": " + std::to_string(rel.incoming.size()) +
                " incoming, " + std::to_string(rel.outgoing.size()) + " outgoing" +
                (rel.uncertain_incoming + rel.uncertain_outgoing == 0
                     ? ""
                     : " (+" + std::to_string(rel.uncertain_incoming + rel.uncertain_outgoing) +
                           " uncertain)");
    r.text = node_line(snap, rel.subject) + "\n";
    for (const auto& [title, list, uncertain] :
         {std::tuple{"incoming", &rel.incoming, rel.uncertain_incoming},
          std::tuple{"outgoing", &rel.outgoing, rel.uncertain_outgoing}}) {
        r.text +=
            std::string(title) + " (" + std::to_string(list->size()) + more(uncertain) + ")\n";
        for (const auto& related : *list) {
            r.text += "  " + pad(edge_label(related.edge), 22) + " " +
                      node_line(snap, related.node) + "\n";
        }
    }
    out.doc.set(out.data, "subject", node_json(out.doc, snap, rel.subject));
    out.doc.set(out.data, "incoming", edges_json(out.doc, snap, rel.incoming));
    out.doc.set(out.data, "outgoing", edges_json(out.doc, snap, rel.outgoing));
    out.doc.set(out.data, "uncertain_incoming",
                out.doc.integer(static_cast<std::int64_t>(rel.uncertain_incoming)));
    out.doc.set(out.data, "uncertain_outgoing",
                out.doc.integer(static_cast<std::int64_t>(rel.uncertain_outgoing)));
    // Callers and callees are call edges only; every other relation stays
    // under its own kind in incoming / outgoing.
    const auto calls = [](const std::vector<indexer::Related>& all) {
        std::vector<indexer::Related> picked;
        std::copy_if(
            all.begin(), all.end(), std::back_inserter(picked),
            [](const indexer::Related& x) { return analysis::graph::is_call(x.edge.kind); });
        return picked;
    };
    out.doc.set(out.data, "callers", edges_json(out.doc, snap, calls(rel.incoming)));
    out.doc.set(out.data, "callees", edges_json(out.doc, snap, calls(rel.outgoing)));
    return r;
}

Rendered impact(const IndexSnapshot& snap, const indexer::Impact& im, std::uint32_t depth,
                JsonOut out) {
    Rendered r;
    r.summary = "impact of " + std::to_string(im.seeds.size()) + " changed symbols (depth " +
                std::to_string(depth) + "): " + std::to_string(im.items.size()) +
                " dependents in " + std::to_string(im.files.size()) + " files, " +
                std::to_string(im.tests.size()) + " tests" + (im.truncated ? " (truncated)" : "") +
                (im.uncertain == 0 ? ""
                                   : ", +" + std::to_string(im.uncertain) +
                                         " uncertain dependents (--allow-heuristic follows them)");
    r.text = r.summary + "\n";
    const auto seeds = out.doc.array();
    for (const auto s : im.seeds) {
        r.text += "  changed  " + node_line(snap, s) + "\n";
        out.doc.push(seeds, node_json(out.doc, snap, s));
    }
    const auto items = out.doc.array();
    for (const auto& item : im.items) {
        r.text += "  " + std::to_string(item.depth) + " " +
                  pad(std::string(analysis::graph::to_string(item.via)), 22) + " " +
                  node_line(snap, item.node) + (item.heuristic ? "  (uncertain)" : "") + "\n";
        const auto obj = node_json(out.doc, snap, item.node);
        out.doc.set(obj, "depth", out.doc.integer(item.depth));
        out.doc.set(obj, "via", out.doc.string(analysis::graph::to_string(item.via)));
        out.doc.set(obj, "heuristic", out.doc.boolean(item.heuristic));
        out.doc.push(items, obj);
    }
    const auto strings = [&](const std::vector<std::string>& list) {
        const auto arr = out.doc.array();
        for (const auto& s : list) {
            out.doc.push(arr, out.doc.string(s));
        }
        return arr;
    };
    r.text += "files:\n";
    for (const auto& f : im.files) {
        r.text += "  " + f + "\n";
    }
    r.text += "tests:\n";
    for (const auto& f : im.tests) {
        r.text += "  " + f + "\n";
    }
    out.doc.set(out.data, "depth", out.doc.integer(depth));
    out.doc.set(out.data, "changed", seeds);
    out.doc.set(out.data, "dependents", items);
    out.doc.set(out.data, "files", strings(im.files));
    out.doc.set(out.data, "tests", strings(im.tests));
    out.doc.set(out.data, "truncated", out.doc.boolean(im.truncated));
    out.doc.set(out.data, "uncertain", out.doc.integer(static_cast<std::int64_t>(im.uncertain)));
    return r;
}

Rendered path(const IndexSnapshot& snap, std::string_view from, std::string_view to,
              const indexer::PathResult& result, JsonOut out) {
    Rendered r;
    const auto arr = out.doc.array();
    const auto& path = result.path;
    if (!path) {
        r.summary = "no certain dependency path from " + std::string(from) + " to " +
                    std::string(to) +
                    (result.uncertain_exists
                         ? "; one exists through heuristic edges (--allow-heuristic shows it)"
                         : "");
        r.text = r.summary + "\n";
    } else {
        r.summary = std::to_string(path->edges.size()) + " hops from " + std::string(from) +
                    " to " + std::string(to) +
                    (path->uncertain == 0
                         ? ""
                         : " (" + std::to_string(path->uncertain) + " over heuristic edges)");
        r.text = r.summary + "\n";
        for (std::size_t i = 0; i < path->nodes.size(); ++i) {
            const auto node = path->nodes[i];
            const auto item = node_json(out.doc, snap, node);
            if (i == 0) {
                r.text += "  " + pad("", 22) + " " + node_line(snap, node) + "\n";
            } else {
                const auto& e = path->edges[i - 1];
                r.text += "  " + pad(edge_label(e), 22) + " " + node_line(snap, node) + "\n";
                out.doc.set(item, "edge", out.doc.string(analysis::graph::to_string(e.kind)));
                out.doc.set(item, "provenance",
                            out.doc.string(analysis::graph::to_string(e.provenance)));
                out.doc.set(item, "candidates", out.doc.integer(e.candidates));
                out.doc.set(item, "certain", out.doc.boolean(indexer::certain(e)));
            }
            out.doc.push(arr, item);
        }
    }
    out.doc.set(out.data, "found", out.doc.boolean(path.has_value()));
    out.doc.set(out.data, "uncertain_exists", out.doc.boolean(result.uncertain_exists));
    out.doc.set(out.data, "path", arr);
    return r;
}

Rendered cycles(const std::vector<std::vector<std::string>>& cycles, JsonOut out) {
    Rendered r;
    r.summary =
        cycles.empty() ? "no import cycles" : std::to_string(cycles.size()) + " import cycles";
    r.text = r.summary + "\n";
    const auto arr = out.doc.array();
    for (const auto& cycle : cycles) {
        const auto c = out.doc.array();
        r.text += "  cycle:";
        for (const auto& file : cycle) {
            r.text += " " + file;
            out.doc.push(c, out.doc.string(file));
        }
        r.text += "\n";
        out.doc.push(arr, c);
    }
    out.doc.set(out.data, "cycles", arr);
    return r;
}

Rendered path_list(std::string_view what, const std::vector<std::string>& paths, JsonOut out) {
    Rendered r;
    r.summary = std::to_string(paths.size()) + " " + std::string(what);
    const auto arr = out.doc.array();
    for (const auto& p : paths) {
        r.text += p + "\n";
        out.doc.push(arr, out.doc.string(p));
    }
    out.doc.set(out.data, "paths", arr);
    return r;
}

} // namespace ulsp::render
