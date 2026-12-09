// `impact`: what breaks if this changes. The change is named by handles, a
// unified diff, or file ranges; all seeds walk together (one multi-source
// reverse BFS) over certain edges, the others counted (`+K`) and followed only
// with allow_heuristic (ADR 0010), then the affected tests and a risk class.
#include "engine/mcp/code_tools.hpp"
#include "mcp/tools/common.hpp"

#include <charconv>
#include <map>

namespace ulsp::mcp {
namespace {

using Ranges = std::map<std::string, std::vector<std::pair<std::uint32_t, std::uint32_t>>>;

struct ImpactParams {
    std::vector<std::string> handles;
    std::string diff;
    Ranges ranges;
    std::uint32_t depth = 3;
    std::size_t limit = 200;
    bool allow_heuristic = false;
};

/// `path`, `path:12`, or `path:12-40`.
void parse_range(const ToolArgs& args, std::string_view spec, Ranges& out) {
    const auto colon = spec.rfind(':');
    if (colon == std::string_view::npos) {
        out[std::string(spec)].emplace_back(0, 0);
        return;
    }
    const std::string_view lines = spec.substr(colon + 1);
    const auto dash = lines.find('-');
    std::uint32_t first = 0;
    std::uint32_t last = 0;
    const std::string_view a = lines.substr(0, dash);
    const std::string_view b = dash == std::string_view::npos ? a : lines.substr(dash + 1);
    if (std::from_chars(a.data(), a.data() + a.size(), first).ptr != a.data() + a.size() ||
        std::from_chars(b.data(), b.data() + b.size(), last).ptr != b.data() + b.size() ||
        first == 0 || last < first) {
        args.fail("files_ranges entry \"" + std::string(spec) + "\" is not path[:first[-last]]",
                  "pass e.g. \"src/a.ts:10-24\" (1-based, inclusive) or a bare path");
    }
    out[std::string(spec.substr(0, colon))].emplace_back(first, last);
}

std::string risk(const indexer::IndexSnapshot& snap, const indexer::Impact& im) {
    std::size_t fan_in = 0;
    for (const auto& item : im.items) {
        fan_in += item.depth == 1 ? 1 : 0;
    }
    bool exported = false;
    for (const auto s : im.seeds) {
        const auto& ref = snap.graph().ref(s);
        exported = exported ||
                   (ref.row != indexer::kNoIndex &&
                    (snap.symbols().flags[ref.row] & analysis::index::symbol_flags::exported) != 0);
    }
    const bool untested = im.tests.empty();
    constexpr std::size_t wide = 10;
    constexpr std::size_t some = 3;
    const char* level = ((fan_in >= wide || exported) && untested) ? "high"
                        : (fan_in >= some || exported || untested) ? "medium"
                                                                   : "low";
    return std::string(level) + " (fan-in " + std::to_string(fan_in) + ", public API " +
           (exported ? "yes" : "no") + ", tests " + std::to_string(im.tests.size()) + ")";
}

render::Frame impact(const ToolEnv& env, const ImpactParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    std::vector<std::uint32_t> seeds;
    std::vector<std::string> unknown;
    for (const auto& h : p.handles) {
        const auto rows = detail::lookup(snap, h);
        if (rows.empty()) {
            unknown.push_back(h);
            continue;
        }
        seeds.push_back(snap.row_node(rows.front()));
    }
    if (!p.diff.empty()) {
        auto more = indexer::seeds_for_changes(snap, indexer::parse_unified_diff(p.diff), unknown);
        seeds.insert(seeds.end(), more.begin(), more.end());
    }
    if (!p.ranges.empty()) {
        auto more = indexer::seeds_for_changes(snap, p.ranges, unknown);
        seeds.insert(seeds.end(), more.begin(), more.end());
    }
    if (seeds.empty()) {
        f.status = "not_found";
        f.summary = "the change names nothing indexed";
        for (const auto& u : unknown) {
            f.body += "- not indexed: " + u + "\n";
        }
        f.next.push_back(
            "search " +
            detail::json_args({{"query", render::quote(unknown.empty() ? "" : unknown.front())}}));
        return f;
    }
    const auto im = indexer::impact(snap, std::move(seeds), p.depth, p.limit, p.allow_heuristic);
    std::size_t guessed = 0;
    for (const auto& item : im.items) {
        guessed += item.heuristic ? 1 : 0;
    }
    f.body = "changed (" + std::to_string(im.seeds.size()) + "):\n";
    for (const auto s : im.seeds) {
        f.body += "- " + detail::node_line(snap, s) + "\n";
    }
    // Dependents last: a long list is what the size cap cuts, never the verdict.
    f.body += "\nrisk: " + risk(snap, im) + "\n";
    f.body += "\ntests (" + std::to_string(im.tests.size()) + "):\n";
    for (const auto& t : im.tests) {
        f.body += "- " + t + "\n";
    }
    f.body += "\nfiles (" + std::to_string(im.files.size()) + "):\n";
    for (const auto& file : im.files) {
        f.body += "- " + file + "\n";
    }
    for (const auto& u : unknown) {
        f.body += "not indexed: " + u + "\n";
    }
    std::string guesses;
    if (p.allow_heuristic) {
        guesses = ", " + std::to_string(guessed) + " uncertain";
    } else if (im.uncertain != 0) {
        guesses = ", +" + std::to_string(im.uncertain) + " uncertain not followed";
    }
    f.body += "\ndependents (" + std::to_string(im.items.size() - guessed) + " certain" + guesses +
              "; depth ≤ " + std::to_string(p.depth) + "):\n";
    for (const bool uncertain : {false, true}) {
        for (const auto& item : im.items) {
            if (item.heuristic != uncertain) {
                continue;
            }
            f.body += "  " + std::to_string(item.depth) + " " +
                      std::string(analysis::graph::to_string(item.via)) + "  " +
                      detail::node_line(snap, item.node) + (uncertain ? " (uncertain)" : "") + "\n";
        }
    }
    f.summary = std::to_string(im.seeds.size()) + " changed → " + std::to_string(im.items.size()) +
                " dependents in " + std::to_string(im.files.size()) + " files, " +
                std::to_string(im.tests.size()) + " tests" + (im.truncated ? " (truncated)" : "") +
                (im.uncertain == 0 ? "" : ", +" + std::to_string(im.uncertain) + " uncertain");
    if (im.uncertain != 0) {
        f.next.push_back("impact with allow_heuristic:true to follow the " +
                         std::to_string(im.uncertain) + " uncertain dependents");
    }
    if (im.truncated) {
        f.next.push_back("impact with a smaller depth, or relations on one dependent");
    }
    if (!im.tests.empty()) {
        f.next.push_back("run the tests listed above");
    }
    return f;
}

} // namespace

ToolSpec impact_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "impact",
        .description =
            "What depends on a change, transitively: give #handles, a unified diff "
            "(git diff output) or file ranges. Returns the changed symbols, their "
            "dependents over certain edges (heuristic, candidate and synthesized ones "
            "counted, followed only with allow_heuristic:true), affected tests and a risk class "
            "(fan-in, public API, untested).",
        .input_schema =
            R"j({"type":"object","properties":{)j"
            R"j("handles":{"type":"array","items":{"type":"string"},"maxItems":100},)j"
            R"j("diff":{"type":"string","description":"Unified diff text"},)j"
            R"j("files_ranges":{"type":"array","items":{"type":"string"},"maxItems":500,"description":"path, path:12 or path:12-40"},)j"
            R"j("depth":{"type":"integer","minimum":1,"maximum":8},)j"
            R"j("limit":{"type":"integer","minimum":1,"maximum":5000},)j"
            R"j("allow_heuristic":{"type":"boolean","description":"Also follow edges that are not certain (heuristic, candidate, synthesized); default false"},)j"
            R"j("projectPath":{"type":"string"}},"additionalProperties":false})j",
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const rpc::JsonValue& arguments, rpc::RequestContext& request) {
                return run_tool(ctx, request, [&](const ToolEnv& env) {
                    const ToolArgs args(
                        arguments, "impact",
                        {"handles", "diff", "files_ranges", "depth", "limit", "allow_heuristic"});
                    ImpactParams p;
                    p.handles = args.strings("handles", 100, 1000);
                    constexpr std::size_t max_diff = std::size_t{8} << 20;
                    p.diff = args.string("diff", max_diff).value_or("");
                    for (const auto& r : args.strings("files_ranges", 500, 4096)) {
                        parse_range(args, r, p.ranges);
                    }
                    if (p.handles.empty() && p.diff.empty() && p.ranges.empty()) {
                        args.fail("nothing names the change", "pass handles, diff or files_ranges");
                    }
                    p.depth = static_cast<std::uint32_t>(args.integer("depth", 1, 8).value_or(3));
                    p.limit =
                        static_cast<std::size_t>(args.integer("limit", 1, 5000).value_or(200));
                    p.allow_heuristic = args.boolean("allow_heuristic", false);
                    return impact(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
