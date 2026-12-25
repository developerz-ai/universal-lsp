#include "engine/render/answers.hpp"

#include "engine/core/count.hpp"
#include "engine/core/one_line.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/render/choices.hpp"
#include "engine/render/source_block.hpp"
#include "engine/render/tests.hpp"
#include "engine/render/uses.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <iterator>
#include <map>
#include <ranges>
#include <set>
#include <tuple>

namespace ulsp::render {
namespace {

using indexer::IndexSnapshot;
using indexer::NodeView;

/// Possible tests that the text lists; `--json` has them all.
constexpr std::size_t possible_shown = 50;

std::string location(const NodeView& v) {
    return v.line == 0 ? v.path : v.path + ":" + std::to_string(v.line);
}

std::string pad(std::string s, std::size_t width) {
    if (s.size() < width) {
        s.append(width - s.size(), ' ');
    }
    return s;
}

/// `proven_by` of a use that can mean several definitions, all of them asked about.
constexpr std::string_view whole_set_name = "every_candidate";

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
    return std::string(analysis::graph::to_string(e.kind)) + provenance(e);
}

std::ptrdiff_t as_count(std::size_t limit) {
    return static_cast<std::ptrdiff_t>(std::min<std::size_t>(limit, PTRDIFF_MAX));
}

rpc::MutVal edges_json(rpc::MutDoc& doc, const IndexSnapshot& snap,
                       const std::vector<indexer::Related>& related, std::size_t limit) {
    const auto arr = doc.array();
    for (const auto& r : related | std::views::take(as_count(limit))) {
        const auto item = edge_json(doc, snap, r.node, r.edge);
        if (!r.lines.empty()) {
            const auto lines = doc.array();
            for (const auto line : r.lines) {
                doc.push(lines, doc.integer(line));
            }
            doc.set(item, "use_lines", lines);
        }
        doc.push(arr, item);
    }
    return arr;
}

/// "7", or "20 of 137" when a limit cuts the list.
std::string shown_of(std::size_t total, std::size_t limit) {
    return total > limit ? std::to_string(limit) + " of " + std::to_string(total)
                         : std::to_string(total);
}

/// Each of `total` things on a line of its own.
std::vector<std::vector<std::size_t>> singly(std::size_t total) {
    std::vector<std::vector<std::size_t>> out(total);
    for (std::size_t i = 0; i < total; ++i) {
        out[i] = {i};
    }
    return out;
}

void set_total(JsonOut out, std::size_t total, std::size_t limit) {
    out.doc.set(out.data, "total", out.doc.integer(static_cast<std::int64_t>(total)));
    out.doc.set(out.data, "truncated", out.doc.boolean(total > limit));
}

} // namespace

bool by_whole_set(const indexer::QueryEdge& e) {
    return e.candidates != 0 && !analysis::graph::is_candidate(e.kind);
}

std::string whole_set(std::size_t candidates) {
    return candidates == 0 ? "" : " (any of its " + std::to_string(candidates) + ")";
}

std::string provenance(const indexer::QueryEdge& edge) {
    using analysis::graph::Provenance;
    if (by_whole_set(edge)) {
        return whole_set(edge.candidates);
    }
    if (edge.candidates != 0 || analysis::graph::is_candidate(edge.kind)) {
        return " (candidate" +
               (edge.candidates != 0 ? " 1 of " + std::to_string(edge.candidates) : "") + ")";
    }
    return edge.provenance == Provenance::resolved
               ? ""
               : " (" + std::string(analysis::graph::to_string(edge.provenance)) + ")";
}

std::string whole_set_note(const indexer::Impact& impact) {
    const bool any = std::ranges::any_of(
        impact.items, [](const indexer::ImpactItem& item) { return item.whole_set != 0; });
    return any ? "any of its N: the use can mean N definitions, and each of them is changed or "
                 "depends on the change, so it is proven whichever it means\n"
               : "";
}

std::string other_matches(const IndexSnapshot& snap, std::string_view spec,
                          const std::vector<indexer::Row>& rows,
                          std::span<const indexer::Row> places) {
    constexpr std::size_t shown = 8;
    if (rows.empty()) {
        return {};
    }
    const auto& g = snap.graph();
    std::set<std::uint32_t> seen{g.canonical(snap.row_node(rows.front()))};
    for (const auto place : places) {
        seen.insert(g.canonical(snap.row_node(place)));
    }
    const std::size_t about = seen.size();
    std::string lines;
    for (const auto row : rows) {
        const auto node = snap.row_node(row);
        if (seen.insert(g.canonical(node)).second && seen.size() <= shown + about) {
            const NodeView v = view(snap, node);
            lines += "- " + v.kind + " " + v.name + " (" + location(v) + ") " +
                     indexer::symbol_handle(snap, row) + "\n";
        }
    }
    const std::size_t others = seen.size() - about;
    if (others == 0) {
        return {};
    }
    return "\"" + std::string(spec) + "\" also names " + std::to_string(others) + " other symbol" +
           (others == 1 ? "" : "s") + ", not answered for here:\n" + lines +
           (others > shown ? "- +" + std::to_string(others - shown) + " more\n" : "");
}

rpc::MutVal node_json(rpc::MutDoc& doc, const IndexSnapshot& snap, std::uint32_t node) {
    const NodeView v = view(snap, node);
    return node_json(doc, v, v.row ? indexer::symbol_handle(snap, *v.row) : std::string());
}

rpc::MutVal node_json(rpc::MutDoc& doc, const NodeView& v, std::string_view handle) {
    const auto obj = doc.object();
    doc.set(obj, "path", doc.string(v.path));
    doc.set(obj, "kind", doc.string(v.kind));
    if (v.row) {
        doc.set(obj, "name", doc.string(v.name));
        doc.set(obj, "line", doc.integer(v.line));
        doc.set(obj, "end_line", doc.integer(v.end_line));
        doc.set(obj, "handle", doc.string(handle));
    }
    return obj;
}

rpc::MutVal edge_json(rpc::MutDoc& doc, const IndexSnapshot& snap, std::uint32_t node,
                      const indexer::QueryEdge& edge) {
    const auto item = node_json(doc, snap, node);
    doc.set(item, "edge", doc.string(analysis::graph::to_string(edge.kind)));
    doc.set(item, "provenance",
            doc.string(analysis::graph::to_string(
                analysis::graph::told_provenance(edge.kind, edge.provenance))));
    doc.set(item, "candidates", doc.integer(edge.candidates));
    if (by_whole_set(edge)) {
        doc.set(item, "proven_by", doc.string(whole_set_name));
    }
    return item;
}

Rendered search(const IndexSnapshot& snap, std::string_view query,
                const std::vector<indexer::SearchHit>& hits, std::size_t limit, JsonOut out) {
    Rendered r;
    r.summary = shown_of(hits.size(), limit) + " matches for \"" + std::string(query) + "\"";
    r.text = r.summary + "\n";
    const auto arr = out.doc.array();
    for (const auto& hit : hits | std::views::take(as_count(limit))) {
        const auto node = snap.row_node(hit.row);
        r.text += "  " + node_line(snap, node) + "\n";
        const auto item = node_json(out.doc, snap, node);
        out.doc.set(item, "score", out.doc.number(static_cast<double>(hit.score)));
        out.doc.push(arr, item);
    }
    out.doc.set(out.data, "query", out.doc.string(query));
    out.doc.set(out.data, "hits", arr);
    set_total(out, hits.size(), limit);
    return r;
}

Rendered symbols(const IndexSnapshot& snap, const std::filesystem::path& root,
                 std::string_view spec, std::vector<indexer::Row> rows, std::size_t limit,
                 JsonOut out, const indexer::History* history,
                 std::span<const indexer::Row> places) {
    Rendered r;
    const std::size_t shown = std::min(rows.size(), limit);
    r.summary = rows.empty() ? "no symbol matches \"" + std::string(spec) + "\""
                : !places.empty()
                    ? opened_in(snap, places) +
                          (shown < places.size() ? ", " + std::to_string(shown) + " shown" : "")
                    : shown_of(rows.size(), limit) + " " +
                          core::plural(rows.size(), "symbol matches", "symbols match") + " \"" +
                          std::string(spec) + "\"";
    set_total(out, rows.size(), limit);
    rows.resize(shown);
    r.text = places.empty() ? r.summary + "\n" : place_lines(snap, places);
    set_places(out.doc, out.data, snap, places);
    const auto arr = out.doc.array();
    const auto docs = indexer::doc_mentions(snap, rows, 5); // once for every overload
    analysis::index::DocReader doc_heads(snap.symbols());
    std::map<std::uint32_t, SourceFile> sources;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const auto row = rows[i];
        const auto node = snap.row_node(row);
        const NodeView v = view(snap, node);
        const auto& t = snap.symbols();
        r.text += "\n" + v.kind + " " + v.name + "  " + v.path + ":" + std::to_string(v.line) +
                  "-" + std::to_string(v.end_line) + "  " + indexer::symbol_handle(snap, row) +
                  "\n";
        const auto item = node_json(out.doc, snap, node);
        const auto file = snap.row_file(row);
        const auto& record = *snap.files()[file];
        const auto source = sources.contains(file)
                                ? sources.find(file)
                                : sources.emplace(file, SourceFile::read(root, record)).first;
        if (const auto sig = signature(source->second, record, snap.row_def(row))) {
            r.text += "  " + *sig + "\n";
            out.doc.set(item, "signature", out.doc.string(*sig));
        }
        if (const auto doc = doc_heads.of(row); !doc.empty()) {
            r.text += "  doc: " + core::one_line(std::string(doc)) + "\n";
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

std::string use_lines(const std::vector<std::uint32_t>& lines, bool of_the_subject) {
    constexpr std::size_t shown = 5;
    if (lines.empty()) {
        return {};
    }
    std::string out = lines.size() == 1 ? "  at line " : "  at lines ";
    for (std::size_t i = 0; i < std::min(lines.size(), shown); ++i) {
        out += (i == 0 ? "" : ", ") + std::to_string(lines[i]);
    }
    out += lines.size() > shown ? ", +" + std::to_string(lines.size() - shown) + " more" : "";
    return of_the_subject ? out + " of the subject" : out;
}

Rendered relations(const IndexSnapshot& snap, const indexer::Relations& rel, std::size_t limit,
                   JsonOut out, std::span<const indexer::Row> places) {
    Rendered r;
    const std::string subject =
        places.empty() ? node_line(snap, rel.subject) : opened_in(snap, places);
    // With nothing certain to it, add_unexplained() lists what is not.
    const auto more = [&](std::size_t uncertain, const std::vector<indexer::Related>& list) {
        const bool below = &list == &rel.incoming && list.empty();
        return uncertain == 0 ? std::string()
                              : ", +" + std::to_string(uncertain) + " uncertain" +
                                    (below ? ", below" : " (--allow-heuristic lists them)");
    };
    r.summary = subject + ": " + std::to_string(rel.incoming.size()) + " incoming, " +
                std::to_string(rel.outgoing.size()) + " outgoing" +
                (rel.uncertain_incoming + rel.uncertain_outgoing == 0
                     ? ""
                     : " (+" + std::to_string(rel.uncertain_incoming + rel.uncertain_outgoing) +
                           " uncertain)");
    r.text = places.empty() ? subject + "\n" : place_lines(snap, places);
    for (const auto& [title, list, uncertain] :
         {std::tuple{"incoming", &rel.incoming, rel.uncertain_incoming},
          std::tuple{"outgoing", &rel.outgoing, rel.uncertain_outgoing}}) {
        // Each edge in is a user of its own; one guess out is an edge to all it may mean.
        const auto lines =
            list == &rel.outgoing ? by_guess(snap, *list) : singly(std::min(limit, list->size()));
        std::string body;
        std::size_t told = 0;
        for (const auto& line : lines | std::views::take(as_count(limit))) {
            std::vector<std::uint32_t> nodes;
            nodes.reserve(line.size());
            for (const auto at : line) {
                nodes.push_back((*list)[at].node);
            }
            told += nodes.size();
            body +=
                "  " + pad(edge_label((*list)[line.front()].edge), 22) + " " +
                (nodes.size() == 1 ? node_line(snap, nodes.front()) : guess_line(snap, nodes)) +
                (nodes.size() == 1 ? use_lines((*list)[line.front()].lines, list == &rel.outgoing)
                                   : "") +
                "\n";
        }
        r.text += std::string(title) + " (" + shown_of(list->size(), told) +
                  more(uncertain, *list) + ")\n" + body;
    }
    out.doc.set(out.data, "subject", node_json(out.doc, snap, rel.subject));
    set_places(out.doc, out.data, snap, places);
    out.doc.set(out.data, "incoming", edges_json(out.doc, snap, rel.incoming, limit));
    out.doc.set(out.data, "outgoing", edges_json(out.doc, snap, rel.outgoing, limit));
    out.doc.set(out.data, "total_incoming",
                out.doc.integer(static_cast<std::int64_t>(rel.incoming.size())));
    out.doc.set(out.data, "total_outgoing",
                out.doc.integer(static_cast<std::int64_t>(rel.outgoing.size())));
    out.doc.set(out.data, "truncated",
                out.doc.boolean(rel.incoming.size() > limit || rel.outgoing.size() > limit));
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
    out.doc.set(out.data, "callers", edges_json(out.doc, snap, calls(rel.incoming), limit));
    out.doc.set(out.data, "callees", edges_json(out.doc, snap, calls(rel.outgoing), limit));
    return r;
}

Rendered impact(const IndexSnapshot& snap, const indexer::Impact& im,
                const indexer::TestEvidence& tests, std::uint32_t depth, std::size_t limit,
                JsonOut out) {
    Rendered r;
    const auto changed = indexer::by_symbol(snap, im.seeds);
    r.summary =
        "impact of " + core::counted(changed.size(), "changed symbol") + " (depth " +
        std::to_string(depth) + "): " + core::counted(im.items.size(), "dependent") + " in " +
        core::counted(im.files.size(), "file") + "; tests: " + tests.describe() +
        (im.deeper ? "; deeper ones exist (--depth)" : "") +
        (im.items.size() > limit ? "; the first " + std::to_string(limit) + " listed" : "") +
        (im.uncertain == 0 ? ""
                           : ", +" + core::counted(im.uncertain, "uncertain dependent") +
                                 " (--allow-heuristic follows them)");
    r.text = r.summary + "\n" +
             changed_lines(snap, changed, "  changed  ",
                           [&](std::uint32_t node) { return node_line(snap, node); });
    const auto seeds = out.doc.array();
    for (const auto s : im.seeds) {
        out.doc.push(seeds, node_json(out.doc, snap, s));
    }
    const auto items = out.doc.array();
    for (const auto& item : im.items | std::views::take(as_count(limit))) {
        r.text += "  " + std::to_string(item.depth) + " " +
                  pad(std::string(analysis::graph::to_string(item.via)), 22) + " " +
                  node_line(snap, item.node) + (item.heuristic ? "  (uncertain)" : "") +
                  whole_set(item.whole_set) + "\n";
        const auto obj = node_json(out.doc, snap, item.node);
        out.doc.set(obj, "depth", out.doc.integer(item.depth));
        out.doc.set(obj, "via", out.doc.string(analysis::graph::to_string(item.via)));
        out.doc.set(obj, "heuristic", out.doc.boolean(item.heuristic));
        if (item.whole_set != 0) {
            out.doc.set(obj, "proven_by", out.doc.string(whole_set_name));
            out.doc.set(obj, "candidates", out.doc.integer(item.whole_set));
        }
        out.doc.push(items, obj);
    }
    r.text += whole_set_note(im);
    const auto strings = [&](const std::vector<std::string>& list) {
        const auto arr = out.doc.array();
        for (const auto& s : list) {
            out.doc.push(arr, out.doc.string(s));
        }
        return arr;
    };
    const auto risk = indexer::risk(snap, im, tests);
    r.text += "risk: " + risk.describe() + "\n";
    const auto risk_json = out.doc.object();
    out.doc.set(risk_json, "level", out.doc.string(risk.level));
    out.doc.set(risk_json, "fan_in", out.doc.integer(static_cast<std::int64_t>(risk.fan_in)));
    out.doc.set(risk_json, "exported", out.doc.boolean(risk.exported));
    out.doc.set(risk_json, "tests", out.doc.integer(static_cast<std::int64_t>(risk.tests)));
    out.doc.set(out.data, "risk", risk_json);
    r.text += "files:\n";
    for (const auto& f : im.files) {
        r.text += "  " + f + "\n";
    }
    r.text += "tests: " + tests.describe() + "\n";
    for (const auto& f : tests.proven) {
        r.text += "  " + f + "\n";
    }
    r.text += test_lines(snap, tests, "  ", possible_shown);
    out.doc.set(out.data, "depth", out.doc.integer(depth));
    out.doc.set(out.data, "changed", seeds);
    out.doc.set(out.data, "dependents", items);
    out.doc.set(out.data, "files", strings(im.files));
    out.doc.set(out.data, "tests", strings(indexer::tests_told(im, tests)));
    add_tests(snap, tests, out);
    set_total(out, im.items.size(), limit);
    out.doc.set(out.data, "deeper", out.doc.boolean(im.deeper));
    out.doc.set(out.data, "uncertain", out.doc.integer(static_cast<std::int64_t>(im.uncertain)));
    return r;
}

std::string route(const IndexSnapshot& snap, const indexer::DependencyPath& path, JsonOut out) {
    std::string text;
    const auto nodes = out.doc.array();
    for (std::size_t i = 0; i < path.nodes.size(); ++i) {
        const auto item = node_json(out.doc, snap, path.nodes[i]);
        std::string label;
        if (i != 0) {
            const auto& e = path.edges[i - 1];
            label = edge_label(e);
            out.doc.set(item, "edge", out.doc.string(analysis::graph::to_string(e.kind)));
            out.doc.set(item, "provenance",
                        out.doc.string(analysis::graph::to_string(
                            analysis::graph::told_provenance(e.kind, e.provenance))));
            out.doc.set(item, "candidates", out.doc.integer(e.candidates));
            out.doc.set(item, "certain", out.doc.boolean(indexer::certain(e)));
        }
        text += "  " + pad(std::move(label), 22) + " " + node_line(snap, path.nodes[i]) + "\n";
        out.doc.push(nodes, item);
    }
    out.doc.set(out.data, "hops", out.doc.integer(static_cast<std::int64_t>(path.edges.size())));
    out.doc.set(out.data, "uncertain", out.doc.integer(static_cast<std::int64_t>(path.uncertain)));
    out.doc.set(out.data, "nodes", nodes);
    return text;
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

Rendered path_list(std::string_view what, const std::vector<std::string>& paths, std::size_t limit,
                   JsonOut out) {
    Rendered r;
    r.summary = shown_of(paths.size(), limit) + " " + std::string(what);
    const auto arr = out.doc.array();
    for (const auto& p : paths | std::views::take(as_count(limit))) {
        r.text += p + "\n";
        out.doc.push(arr, out.doc.string(p));
    }
    out.doc.set(out.data, "paths", arr);
    set_total(out, paths.size(), limit);
    return r;
}

} // namespace ulsp::render
