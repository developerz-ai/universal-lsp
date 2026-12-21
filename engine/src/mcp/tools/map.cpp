// `map`: the repo at a glance, under a budget.
//   repo_map      signatures of the highest-ranked symbols (personalised
//                 PageRank from `focus`, else the session's focus history),
//                 binary-searched to the most that fit (aider's repo map)
//   architecture  file communities, hubs, import cycles, layer violations
//   file_tree     indexed files by directory with language and symbol counts
//   unreferenced  definitions with no static references (never "dead":
//                 reflection and outside callers are invisible)
#include "engine/index/architecture.hpp"
#include "engine/index/doc_mentions.hpp"
#include "engine/index/history.hpp"
#include "engine/index/repo_map.hpp"
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <map>
#include <numeric>

namespace ulsp::mcp {
namespace {

using indexer::IndexSnapshot;

constexpr std::size_t map_candidates = 600;

std::vector<std::uint32_t> focus_nodes(const IndexSnapshot& snap,
                                       const std::vector<std::string>& focus) {
    std::vector<std::uint32_t> out;
    for (const auto& f : focus) {
        if (const auto file = snap.file_index(f)) {
            if (snap.file_node(*file) != indexer::kNoIndex) {
                out.push_back(snap.file_node(*file));
            }
            for (const auto r : snap.rows_of_file(*file)) {
                out.push_back(snap.row_node(r));
            }
            continue;
        }
        for (const auto r : detail::lookup(snap, f)) {
            out.push_back(snap.row_node(r));
        }
    }
    return out;
}

std::string repo_map(const ToolEnv& env, const std::vector<std::string>& focus, std::size_t budget,
                     std::string& summary) {
    const auto& snap = *env.snap;
    const auto nodes = focus_nodes(snap, focus);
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
    std::vector<std::string> violations;
    const auto& g = snap.graph();
    for (std::uint32_t v = 0; v < g.size(); ++v) {
        const auto& from = snap.files()[g.ref(v).file]->path;
        if (detail::is_test_path(from)) {
            continue;
        }
        for (const auto& e : g.out(v)) {
            const auto& to = snap.files()[g.ref(e.node).file]->path;
            if (detail::dependency(e.kind) && detail::is_test_path(to)) {
                violations.push_back(detail::node_line(snap, v) + " → " +
                                     detail::node_line(snap, e.node));
            }
        }
    }
    out += "\n## layer violations: production code depending on test code (" +
           std::to_string(violations.size()) + ")\n";
    for (std::size_t i = 0; i < violations.size() && i < shown; ++i) {
        out += "- " + violations[i] + "\n";
    }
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
              std::to_string(violations.size() + declared.size()) + " layer violations, " +
              std::to_string(drift.size()) + " stale doc references";
    return out;
}

std::string unreferenced(const ToolEnv& env, const std::vector<std::string>& focus,
                         std::size_t budget, std::string& summary) {
    const auto& snap = *env.snap;
    const auto rows = indexer::unreferenced(snap, snap.languages(), {false, focus});
    std::string out;
    std::size_t listed = 0;
    for (const auto r : rows) {
        std::string line = "- " + detail::node_line(snap, snap.row_node(r)) + "\n";
        if (out.size() + line.size() > budget) {
            break;
        }
        out += line;
        ++listed;
    }
    if (listed < rows.size()) {
        out += "... " + std::to_string(rows.size() - listed) + " more (narrow with focus paths)\n";
    }
    summary = std::to_string(rows.size()) +
              " definitions with no static references (not exported, not entrypoints, not "
              "tests); verify before deleting: reflection and outside callers are invisible";
    return out;
}

std::string file_tree(const ToolEnv& env, const std::vector<std::string>& focus,
                      std::string& summary) {
    const auto& snap = *env.snap;
    std::string out;
    std::string last_dir;
    std::size_t count = 0;
    for (std::uint32_t f = 0; f < snap.files().size(); ++f) {
        const auto& rec = *snap.files()[f];
        if (!focus.empty() && std::none_of(focus.begin(), focus.end(), [&](const std::string& p) {
                return rec.path.starts_with(p);
            })) {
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
    summary =
        std::to_string(count) + " indexed files" + (focus.empty() ? "" : " under the focus paths");
    return out;
}

} // namespace

render::Frame map(const ToolEnv& env, const MapParams& params) {
    render::Frame f;
    const std::size_t budget = render::resolve_budget(params.budget_chars, env.tier());
    f.cap = budget;
    std::vector<std::string> focus = params.focus;
    if (focus.empty() && env.session != nullptr && params.mode == "repo_map") {
        focus = env.session->focus();
    }
    if (focus.empty() && params.mode == "repo_map" && !env.cache_dir.empty()) {
        // An ingested profile: rank around where the time goes (F14).
        focus = indexer::History::load(env.cache_dir, indexer::History::Part::samples).hottest(20);
    }
    if (params.mode == "architecture") {
        bool partial = false;
        f.body = architecture(env, f.summary, partial);
        if (partial) {
            f.status = "partial";
            f.retry_after_s = 1;
        }
    } else if (params.mode == "file_tree") {
        f.body = file_tree(env, params.focus, f.summary);
    } else if (params.mode == "unreferenced") {
        f.body = unreferenced(env, params.focus, budget > 600 ? budget - 600 : 0, f.summary);
    } else {
        f.body = repo_map(env, focus, budget > 600 ? budget - 600 : 0, f.summary);
        f.next.push_back("symbol " + detail::json_args({{"handle", "\"#<handle from the map>\""}}));
    }
    return f;
}

ToolSpec map_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "map",
        .description = "The repository at a glance within a size budget. repo_map: signatures "
                       "of the most central symbols, ranked around `focus` (paths or handles) "
                       "when given; architecture: file communities, hubs, import cycles, layer "
                       "violations (declared in ulsp.toml [layers.*]); file_tree: indexed files "
                       "with language and symbol counts; unreferenced: definitions nothing in the "
                       "workspace references (`focus`: path prefixes).",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("mode":{"type":"string","enum":["repo_map","architecture","file_tree","unreferenced"]},)j"
            R"j("focus":{"type":"array","items":{"type":"string"},"maxItems":50,"description":"Paths or #handles to rank around (file_tree: path prefixes)"},)j"
            R"j("budget_chars":{"type":"integer","minimum":2000,"maximum":24000},)j"
            R"j("projectPath":{"type":"string"}},"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(arguments, "map", {"mode", "focus", "budget_chars"});
                    MapParams p;
                    p.mode = args.choice("mode",
                                         {"repo_map", "architecture", "file_tree", "unreferenced"},
                                         "repo_map");
                    p.focus = args.strings("focus", 50, 4096);
                    if (const auto n = args.integer("budget_chars", 1, 1'000'000)) {
                        p.budget_chars = static_cast<std::size_t>(*n);
                    }
                    return map(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
