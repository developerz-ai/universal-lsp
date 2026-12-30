// `map`: the repo at a glance, under a budget.
//   repo_map      signatures of the highest-ranked symbols (personalised
//                 PageRank from `focus`, else the session's focus history),
//                 binary-searched to the most that fit (aider's repo map)
//   architecture  file communities, hubs, import cycles, layer violations
//   file_tree     indexed files by directory with language and symbol counts
//   unreferenced  definitions with no static references whose name the code
//                 does not use either (never "dead": outside callers are invisible)
#include "analysis/index/beside_code.hpp"
#include "engine/index/architecture.hpp"
#include "engine/index/doc_mentions.hpp"
#include "engine/index/history.hpp"
#include "engine/index/path_scope.hpp"
#include "engine/index/repo_map.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/uses.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <map>
#include <numeric>

namespace ulsp::mcp {
namespace {

constexpr std::size_t map_candidates = 600;

/// The nodes of each file, directory or symbol of `focus`. `asked`: the caller named them,
/// and a name of nothing fails the call; else they are what the session or a profile
/// remembers, and what is gone since is skipped.
std::vector<std::uint32_t> focus_nodes(const ToolEnv& env, const std::vector<std::string>& focus,
                                       bool asked) {
    const auto& snap = *env.snap;
    std::vector<std::uint32_t> out;
    const auto add_file = [&](std::uint32_t file) {
        if (snap.file_node(file) != indexer::kNoIndex) {
            out.push_back(snap.file_node(file));
        }
        for (const auto r : snap.rows_of_file(file)) {
            out.push_back(snap.row_node(r));
        }
    };
    for (const auto& f : focus) {
        const std::size_t before = out.size();
        if (const auto path = indexer::path_below(env.root, f); path && !f.starts_with('#')) {
            const auto& below = *path;
            if (const auto file = snap.file_index(below)) {
                add_file(*file);
                continue;
            }
            for (std::uint32_t file = 0; file < snap.files().size(); ++file) {
                if (indexer::is_within(snap.files()[file]->path, below)) {
                    add_file(file);
                }
            }
        }
        if (out.size() == before) {
            for (const auto r : detail::lookup(snap, f)) {
                out.push_back(snap.row_node(r));
            }
        }
        if (asked && out.size() == before) {
            const bool path = f.find('/') != std::string::npos && f.find(':') == std::string::npos;
            const auto nearest =
                path ? std::vector<indexer::Row>{} : indexer::nearest_symbols(snap, f, 1);
            throw indexer::PathScopeError(
                "'" + f + "' is no indexed file or directory, and no symbol",
                (nearest.empty()
                     ? ""
                     : "nearest: " + detail::node_line(snap, snap.row_node(nearest[0])) + "; ") +
                    "check the path (mode file_tree lists the indexed files), or pass a #handle");
        }
    }
    return out;
}

/// `top`: the handle of the first symbol by rank, "" when none is shown.
std::string repo_map(const ToolEnv& env, const std::vector<std::uint32_t>& nodes,
                     std::size_t budget, std::string& summary, std::string& top) {
    const auto& snap = *env.snap;
    const auto rank = indexer::personalized_pagerank(snap, nodes);
    // Every row, tombstones included (an edit appends a file's new rows and
    // tombstones its old ones until compaction), then the live ones.
    std::vector<indexer::Row> rows(snap.symbols().size());
    std::iota(rows.begin(), rows.end(), 0U);
    std::erase_if(rows, [&](indexer::Row r) { return !snap.symbols().live(r); });
    // Ranked at float precision, ties in row order: symbols the graph ranks
    // equally differ only by summation rounding, which FMA contraction changes
    // per platform (arm64 macOS fused what x86-64 did not, and swapped them).
    const auto score = [&](indexer::Row r) { return static_cast<float>(rank[snap.row_node(r)]); };
    std::stable_sort(rows.begin(), rows.end(),
                     [&](indexer::Row a, indexer::Row b) { return score(a) > score(b); });
    if (rows.size() > map_candidates) {
        rows.resize(map_candidates);
    }
    detail::SourceCache sources(snap, env.root);
    std::vector<std::string> lines;
    for (const auto r : rows) {
        const auto v = indexer::view(snap, snap.row_node(r));
        lines.push_back("  " + std::to_string(v.line) + "  " +
                        sources.signature(r).value_or(v.kind + " " + v.name) + "  " +
                        indexer::symbol_handle(snap, r) + "\n");
    }
    const auto render_top = [&](std::size_t n) {
        std::map<std::string, std::vector<std::size_t>> by_file;
        std::vector<std::string> order;
        for (std::size_t i = 0; i < n; ++i) {
            const std::string path(snap.symbols().path(rows[i]));
            if (!by_file.contains(path)) {
                order.push_back(path);
            }
            by_file[path].push_back(i);
        }
        std::string out;
        for (const auto& path : order) {
            out += path + ":\n";
            auto& idx = by_file[path];
            std::sort(idx.begin(), idx.end(), [&](std::size_t a, std::size_t b) {
                return snap.symbols().start_line[rows[a]] < snap.symbols().start_line[rows[b]];
            });
            for (const auto i : idx) {
                out += lines[i];
            }
        }
        return out;
    };
    std::size_t lo = 0;
    std::size_t hi = rows.size();
    while (lo < hi) { // the largest n whose map fits
        const std::size_t mid = (lo + hi + 1) / 2;
        if (render_top(mid).size() <= budget) {
            lo = mid;
        } else {
            hi = mid - 1;
        }
    }
    top = lo == 0 ? "" : indexer::symbol_handle(snap, rows.front());
    summary = "repo map: top " + std::to_string(lo) + " of " + std::to_string(snap.symbol_count()) +
              " symbols by " + (nodes.empty() ? "PageRank" : "PageRank around the focus");
    return render_top(lo);
}

std::string architecture(const ToolEnv& env, std::string& summary, bool& partial) {
    const auto& snap = *env.snap;
    const auto communities = indexer::file_communities(snap);
    const auto fan = indexer::fan_in(snap);
    std::string out = "## communities\n";
    constexpr std::size_t shown = 12;
    constexpr std::size_t files_shown = 6;
    for (std::size_t c = 0; c < communities.size() && c < shown; ++c) {
        const auto& com = communities[c];
        out += "- " + std::to_string(com.files.size()) + " files, " +
               std::to_string(com.internal_edges) + " internal / " +
               std::to_string(com.external_edges) + " external edges: ";
        for (std::size_t i = 0; i < com.files.size() && i < files_shown; ++i) {
            out += (i == 0 ? "" : ", ") + snap.files()[com.files[i]]->path;
        }
        out += com.files.size() > files_shown
                   ? " +" + std::to_string(com.files.size() - files_shown) + " more\n"
                   : "\n";
    }
    std::vector<std::uint32_t> hubs;
    for (std::uint32_t v = 0; v < fan.size(); ++v) {
        if (snap.graph().ref(v).row != indexer::kNoIndex && fan[v] != 0) {
            hubs.push_back(v);
        }
    }
    std::stable_sort(hubs.begin(), hubs.end(),
                     [&](std::uint32_t a, std::uint32_t b) { return fan[a] > fan[b]; });
    out += "\n## hubs (fan-in)\n";
    for (std::size_t i = 0; i < hubs.size() && i < shown; ++i) {
        out +=
            "- " + detail::node_line(snap, hubs[i]) + " — " + std::to_string(fan[hubs[i]]) + "\n";
    }
    const auto cycles = indexer::import_cycles(snap);
    out += "\n## import cycles (" + std::to_string(cycles.size()) + ")\n";
    for (std::size_t i = 0; i < cycles.size() && i < shown; ++i) {
        std::string line;
        for (const auto& f : cycles[i]) {
            line += (line.empty() ? "" : " ↔ ") + f;
        }
        out += "- " + line + "\n";
    }
    const auto& g = snap.graph();
    std::vector<bool> tests; // by file: asked of both ends of every edge
    std::ranges::transform(snap.files(), std::back_inserter(tests),
                           [](const auto& file) { return detail::is_test_path(file->path); });
    std::size_t violations = 0;
    std::string listed;
    for (std::uint32_t v = 0; v < g.size(); ++v) {
        if (tests[g.ref(v).file]) {
            continue;
        }
        for (const auto& e : g.out_beside_sets(v)) {
            if (tests[g.ref(e.node).file] && indexer::is_dependency(e.kind) &&
                indexer::certain(e) && ++violations <= shown) {
                listed += "- " + detail::node_line(snap, v) + " → " +
                          detail::node_line(snap, e.node) + "\n";
            }
        }
    }
    out += "\n## layer violations: production code depending on test code (" +
           std::to_string(violations) + ")\n" + listed;
    const auto config = workspace::Config::load(env.root, "");
    const auto declared = indexer::layer_violations(snap, config);
    out += "\n## declared layer violations (" + std::to_string(declared.size()) + ")\n";
    if (config.layers().empty()) {
        out += "- no [layers.<name>] tables in ulsp.toml (docs/engine/config.md)\n";
    }
    for (std::size_t i = 0; i < declared.size() && i < shown; ++i) {
        const auto& v = declared[i];
        out += "- " + v.from_layer + " → " + v.to_layer + ": " + detail::node_line(snap, v.from) +
               " → " + detail::node_line(snap, v.to) + "\n";
    }
    const auto docs = indexer::doc_drift(snap, [&] { return env.deadline.passed(); });
    partial = partial || !docs.complete;
    const auto& drift = docs.found;
    out +=
        "\n## docs drift: code spans naming no definition (" + std::to_string(drift.size()) + ")\n";
    if (!docs.complete) {
        out += "- (the deadline stopped the docs scan: retry for the rest)\n";
    }
    for (std::size_t i = 0; i < drift.size() && i < shown; ++i) {
        out += "- " + drift[i].path + ":" + std::to_string(drift[i].line) + " `" + drift[i].span +
               "`\n";
    }
    summary = std::to_string(communities.size()) + " communities, " +
              std::to_string(cycles.size()) + " import cycles, " +
              std::to_string(violations + declared.size()) + " layer violations, " +
              std::to_string(drift.size()) + " stale doc references";
    return out;
}

/// Leaves of `rows` one for each name that style sheets define, however many rules it has, and
/// tells how many definitions each of those left stands for.
std::vector<std::size_t> one_for_each_class(const indexer::IndexSnapshot& snap,
                                            std::vector<indexer::Row>& rows) {
    const auto& t = snap.symbols();
    std::map<std::pair<analysis::graph::NodeKind, std::string_view>, std::size_t> known;
    std::vector<std::size_t> out;
    std::erase_if(rows, [&](indexer::Row r) {
        const bool first = !analysis::index::is_style_sheet(t.language(r)) ||
                           known.try_emplace({t.kind[r], t.qualified_name(r)}, out.size()).second;
        if (first) {
            out.push_back(1);
        } else {
            ++out[known.at({t.kind[r], t.qualified_name(r)})];
        }
        return !first;
    });
    return out;
}

/// Definitions no edge reaches and whose name the code does not use either. One
/// whose name has a use nothing explains, that a string spells or that is imported
/// under another name is not shown unused: it is counted, never listed. That a name has no use
/// is known when the last file was read. Until then the answer tells of the others, and the same
/// call goes on where this one stopped (NameScan::progress).
std::string unreferenced(const ToolEnv& env, const indexer::PathScope& focus, std::size_t budget,
                         std::string& summary, bool& partial) {
    const auto& snap = *env.snap;
    auto rows = indexer::unreferenced(snap, snap.languages(), {false, focus.paths()});
    const auto rules = one_for_each_class(snap, rows);
    std::vector<std::uint32_t> nodes;
    nodes.reserve(rows.size());
    for (const auto r : rows) {
        nodes.push_back(snap.row_node(r));
    }
    auto scan = detail::name_scan(env, 1);
    scan.strings_count = true; // a name in a string is as little proven unused
    const auto uses = indexer::unexplained_uses(snap, nodes, scan);
    std::string out;
    std::size_t unused = 0;
    std::size_t listed = 0;
    std::size_t named = 0;
    std::size_t unread = 0;
    const indexer::NameUses* cut = nullptr;
    bool full = false;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (!uses[i].none() || !uses[i].quoted.empty()) {
            ++named;
            continue;
        }
        if (!uses[i].complete) {
            ++unread;
            cut = cut != nullptr && cut->unread >= uses[i].unread ? cut : &uses[i];
            continue;
        }
        ++unused;
        if (full) {
            continue;
        }
        const auto more = rules.at(i) - 1;
        const std::string line =
            "- " + detail::node_line(snap, nodes[i]) +
            (more == 0 ? "" : ", and " + std::to_string(more) + " more rules") + "\n";
        full = out.size() + line.size() > budget;
        if (!full) {
            out += line;
            ++listed;
        }
    }
    if (listed < unused) {
        out += "... " + std::to_string(unused - listed) + " more (narrow with focus paths)\n";
    }
    if (named != 0) {
        out += "left out: " + std::to_string(named) +
               " more no edge reaches, but the code uses their name, or imports them under "
               "another, where no edge explains it, a file that was not read may use it, or they "
               "override what is not indexed "
               "(relations on one says which)\n";
    }
    const std::string beside = std::to_string(named) +
                               " left out as not proven unused; callers outside the "
                               "workspace and names built at run time are invisible";
    if (unread == 0) {
        summary = std::to_string(unused) +
                  " definitions with no use found in the indexed files (not exported, not "
                  "entrypoints, not tests); " +
                  beside;
        return out;
    }
    partial = true;
    out += "not decided: " + std::to_string(unread) + " more, " + render::cut_short(*cut) +
           (env.session == nullptr ? "" : "; the same call goes on from there") + "\n";
    summary = "unfinished: " + std::to_string(unread) + " of " + std::to_string(rows.size()) +
              " definitions no edge reaches are not decided yet; " +
              (unused == 0 ? "" : std::to_string(unused) + " with no use found; ") + beside;
    return out;
}

std::string file_tree(const ToolEnv& env, const indexer::PathScope& focus, std::string& summary) {
    const auto& snap = *env.snap;
    std::string out;
    std::string last_dir;
    std::size_t count = 0;
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        const auto& rec = *snap.files()[f];
        if (!focus.covers(rec.path)) {
            continue;
        }
        const auto slash = rec.path.rfind('/');
        const std::string dir = slash == std::string::npos ? "" : rec.path.substr(0, slash + 1);
        if (dir != last_dir || count == 0) {
            out += (dir.empty() ? "./" : dir) + "\n";
            last_dir = dir;
        }
        out += "  " + rec.path.substr(dir.size()) + "  " +
               (rec.extracted ? rec.extracted->summary().language : "config") + "  " +
               std::to_string(snap.rows_of_file(f).size()) + " symbols\n";
        ++count;
    }
    summary = std::to_string(count) + " indexed files" +
              (focus.paths().empty() ? "" : " under the focus paths");
    return out;
}

} // namespace

render::Frame map(const ToolEnv& env, const MapParams& params) {
    render::Frame f;
    const std::size_t budget = render::resolve_budget(params.budget_chars, env.tier());
    f.cap = budget;
    // Time ran out before the index had every file: what it lacks may be there.
    const bool whole = !env.cut_short;
    bool partial = false;
    if (params.mode == "architecture") {
        f.body = architecture(env, f.summary, partial);
    } else if (params.mode == "repo_map") {
        std::vector<std::string> focus = params.focus;
        if (focus.empty() && env.session != nullptr) {
            focus = env.session->focus();
        }
        if (focus.empty() && !env.cache_dir.empty()) {
            // An ingested profile: rank around where the time goes (F14).
            focus =
                indexer::History::load(env.cache_dir, indexer::History::Part::samples).hottest(20);
        }
        const auto nodes = focus_nodes(env, focus, whole && !params.focus.empty());
        std::string top;
        f.body = repo_map(env, nodes, budget > 600 ? budget - 600 : 0, f.summary, top);
        if (!top.empty()) {
            f.next.push_back({"symbol", {{"handle", render::quote(top)}}});
        }
    } else {
        const indexer::PathScope focus(env.root, params.focus);
        if (whole) {
            focus.require_files(*env.snap);
        }
        f.body =
            params.mode == "file_tree"
                ? file_tree(env, focus, f.summary)
                : unreferenced(env, focus, budget > 1000 ? budget - 1000 : 0, f.summary, partial);
    }
    if (partial) {
        f.status = "partial";
        f.retry_after_s = 1;
        if (params.mode == "unreferenced" && env.session != nullptr) {
            f.next.push_back(env.call);
        }
    }
    return f;
}

ToolSpec map_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "map",
        .description = "repo_map: signatures of the most central symbols, around `focus` if given. "
                       "architecture: file communities, hubs, "
                       "import cycles, layer violations. file_tree: files with language and symbol "
                       "count. unreferenced: definitions no use was found of, and how many others "
                       "are not proven unused.",
        .arguments = {arg::choice("mode", {"repo_map", "architecture", "file_tree", "unreferenced"},
                                  "repo_map"),
                      arg::list("focus", 50, "Files or directories; for repo_map #handles too"),
                      detail::budget_argument()},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    MapParams p;
                    p.mode = args.text("mode");
                    p.focus = args.list("focus");
                    p.budget_chars = args.optional_count("budget_chars");
                    return map(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
