// `impact`: what breaks if this changes. The change is named by handles, a
// unified diff, or file ranges; all seeds walk together (one multi-source
// reverse BFS) over certain edges, the others counted (`+K`), listed under a symbol that
// nothing certain leads to, and followed only with allow_heuristic (ADR 0010), then the tests,
// those that only may run the change too (index/test_evidence.hpp), and a risk class. The
// dependents are paged; what they come to is on the first page. A long list of them is by file,
// each path once, after how many each file has.
#include "engine/index/test_evidence.hpp"
#include "engine/index/whole_sets.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/tests.hpp"
#include "mcp/tools/common.hpp"

#include <algorithm>
#include <charconv>
#include <functional>
#include <map>
#include <optional>
#include <ranges>
#include <set>
#include <span>
#include <utility>

namespace ulsp::mcp {
namespace {

constexpr std::size_t max_diff = std::size_t{8} << 20;
/// Possible tests that are listed; the others are counted.
constexpr std::size_t possible_shown = 20;

/// A list longer than this is told by file: a hub's names each path dozens of times.
constexpr std::size_t by_file_from = 20;
constexpr std::size_t files_shown = 40;

struct ImpactParams {
    std::vector<std::string> handles;
    std::string diff;
    indexer::LineRanges ranges;
    std::uint32_t depth = 3;
    std::size_t limit = 200;
    /// The first dependent of a page that goes on with the list; none: the whole answer.
    std::optional<std::size_t> offset;
    bool allow_heuristic = false;
};

/// `path`, `path:12`, or `path:12-40`.
void parse_range(const ToolArgs& args, std::string_view spec, indexer::LineRanges& out) {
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

/// `unexplained <name>: …` per changed symbol no certain edge leads to, after what may lead to
/// it, unless the dependents have that; and that the others were not looked at. How many of the
/// first the code still names.
std::size_t add_unexplained(const ToolEnv& env, const indexer::Impact& im, std::size_t cap,
                            std::string& body) {
    constexpr std::size_t symbols = 50; // a change larger than that is read by its tests
    constexpr std::size_t wanted = 20;
    const auto seeds = std::span(im.seeds).first(std::min(im.seeds.size(), symbols));
    std::size_t named = 0;
    std::string out;
    auto zeroes = indexer::unproven_zeroes(*env.snap, indexer::unproven_together(*env.snap, seeds),
                                           false, detail::name_scan(env, wanted));
    if (std::ranges::any_of(im.items, &indexer::ImpactItem::heuristic)) {
        for (auto& zero : zeroes) {
            zero.guesses.clear(); // among the dependents, marked
        }
    }
    const std::size_t shown = render::guesses_shown(zeroes);
    for (const auto& zero : zeroes) {
        named += zero.uses.unnamed() ? 0U : 1U;
        const std::string symbol = "- " + detail::node_line(*env.snap, zero.node);
        const bool room = out.size() < cap / 4; // the tests and the files come after
        out += zero.guesses.empty()
                   ? symbol + ": " + render::unexplained(*env.snap, zero.uses) + "\n"
                   : symbol + "\n" +
                         render::open_lines(*env.snap, zero,
                                            {.indent = "  ", .guesses = room ? shown : 0});
    }
    if (!out.empty()) {
        body += "\nunexplained (changed symbols with no proven dependents):\n" + out;
    }
    const auto others = render::not_looked_for(
        indexer::symbols_among(*env.snap, im.seeds) - zeroes.size(), !zeroes.empty());
    body += (out.empty() && !others.empty() ? "\n" : "") + others;
    return named;
}

constexpr std::size_t max_handles = 100;

/// The question again with `name` set to `json`. One asked by a diff is asked by the
/// symbols it changed, for a diff can be a megabyte; nullopt when they are too many to
/// name or one is a whole file.
std::optional<render::Call> asked_again(const ToolEnv& env, const ImpactParams& p,
                                        const std::vector<std::uint32_t>& seeds,
                                        std::string_view name, std::string json) {
    render::Call call = env.call.without("cursor");
    if (!p.diff.empty()) {
        std::vector<std::string> handles;
        for (const auto seed : seeds) {
            const auto row = env.snap->graph().ref(seed).row;
            if (row == indexer::kNoIndex || handles.size() == max_handles) {
                return std::nullopt;
            }
            handles.push_back(indexer::symbol_handle(*env.snap, row));
        }
        call = call.without("diff").without("files_ranges").with("handles", render::quote(handles));
    }
    return call.with(name, std::move(json));
}

/// The files of the change and of what depends on it. Of a long list the first, those with the
/// most dependents, and how many each has.
std::string file_lines(const indexer::IndexSnapshot& snap, const indexer::Impact& im) {
    std::string out = "\nfiles (" + std::to_string(im.files.size()) + "):\n";
    if (im.items.size() <= by_file_from) {
        for (const auto& file : im.files) {
            out += "- " + file + "\n";
        }
        return out;
    }
    std::map<std::string_view, std::size_t> dependents;
    for (const auto& item : im.items) {
        ++dependents[snap.files()[snap.graph().ref(item.node).file]->path];
    }
    std::vector<std::pair<std::string_view, std::size_t>> most(dependents.begin(),
                                                               dependents.end());
    std::ranges::stable_sort(most, std::greater<>{}, [](const auto& file) { return file.second; });
    for (const auto& [path, count] : most | std::views::take(files_shown)) {
        out += "- " + std::string(path) + " (" + std::to_string(count) + ")\n";
    }
    return most.size() <= files_shown
               ? out
               : out + "- +" + std::to_string(most.size() - files_shown) + " more\n";
}

/// The dependents as the answer lists them, the certain ones first.
class Dependents {
public:
    Dependents(const indexer::IndexSnapshot& snap, const indexer::Impact& im)
        : snap_(snap), items_(im.items), by_file_(im.items.size() > by_file_from) {
        const auto guesses = std::ranges::stable_partition(
            items_, [](const indexer::ImpactItem& item) { return !item.heuristic; });
        certain_ = items_.size() - guesses.size();
        if (by_file_) {
            // A file stands where its nearest dependent does.
            std::map<std::pair<bool, std::uint32_t>, std::size_t> place;
            for (const auto& item : items_) {
                place.try_emplace(group(item), place.size());
                ++count_[group(item)];
            }
            std::ranges::stable_sort(items_, {},
                                     [&](const auto& item) { return place[group(item)]; });
        }
    }

    std::size_t size() const noexcept { return items_.size(); }

    std::size_t certain() const noexcept { return certain_; }

    /// The line of item `at`, on a page that starts at `begin`.
    std::string line(std::size_t at, std::size_t begin) const {
        const auto& item = items_[at];
        const std::string end =
            (item.heuristic ? " (uncertain)" : "") + render::whole_set(item.whole_set) + "\n";
        const std::string start = "  " + std::to_string(item.depth) + " " +
                                  std::string(analysis::graph::to_string(item.via)) + "  ";
        if (!by_file_) {
            return start + detail::node_line(snap_, item.node) + end;
        }
        const auto v = indexer::view(snap_, item.node);
        const std::string head =
            at == begin || group(items_[at - 1]) != group(item)
                ? v.path + " (" + std::to_string(count_.at(group(item))) + ")\n"
                : "";
        return head + start +
               (v.row ? v.kind + " " + v.name + " :" + std::to_string(v.line) + " " +
                            indexer::symbol_handle(snap_, *v.row)
                      : "file") +
               end;
    }

private:
    std::pair<bool, std::uint32_t> group(const indexer::ImpactItem& item) const {
        return {item.heuristic, snap_.graph().ref(item.node).file};
    }

    const indexer::IndexSnapshot& snap_;
    std::vector<indexer::ImpactItem> items_;
    bool by_file_;
    std::size_t certain_ = 0;
    std::map<std::pair<bool, std::uint32_t>, std::size_t> count_;
};

/// What the change comes to, before what depends on it: the changed symbols, the risk,
/// `unproven` of them still named by code no edge explains, the tests and the files.
std::string verdict(const ToolEnv& env, const indexer::Impact& im,
                    const indexer::TestEvidence& tests, const std::string& several,
                    const std::vector<std::string>& unknown, std::size_t cap,
                    std::size_t& unproven) {
    std::string out = "changed (" + std::to_string(im.seeds.size()) + "):\n";
    for (const auto s : im.seeds) {
        out += "- " + detail::node_line(*env.snap, s) + "\n" + render::overrides(*env.snap, s);
    }
    out += several;
    out += "\nrisk: " + indexer::risk(*env.snap, im, tests).describe() + "\n";
    out += "\ntests (" + tests.describe() + "):\n";
    for (const auto& t : tests.proven) {
        out += "- " + t + "\n";
    }
    out += render::test_lines(*env.snap, tests, "- ", possible_shown);
    unproven = add_unexplained(env, im, cap, out);
    out += file_lines(*env.snap, im);
    for (const auto& u : unknown) {
        out += "not indexed: " + u + "\n";
    }
    return out;
}

render::Frame impact(const ToolEnv& env, const ImpactParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    std::vector<std::uint32_t> seeds;
    std::vector<std::string> unknown;
    std::string several;
    for (const auto& h : p.handles) {
        const auto symbols = detail::named(snap, h);
        if (symbols.empty()) {
            unknown.push_back(h);
        }
        std::set<std::uint32_t> declared; // a C++ declaration and its definition are one
        for (const auto& rows : symbols) {
            for (const auto row : rows) {
                if (declared.insert(snap.graph().canonical(snap.row_node(row))).second) {
                    seeds.push_back(snap.row_node(row));
                }
            }
        }
        if (symbols.size() > 1) {
            several += "\"" + h + "\" names " + std::to_string(symbols.size()) +
                       " symbols: every one is taken as changed\n";
        }
    }
    if (!p.diff.empty()) {
        const auto changes = indexer::parse_unified_diff(p.diff);
        if (changes.empty()) {
            throw BadArgument("impact", "'diff' holds no file of a unified diff",
                              "pass `git diff` output, or file ranges in files_ranges");
        }
        auto more = indexer::seeds_for_changes(snap, changes, unknown);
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
        if (!unknown.empty()) {
            f.next.push_back({"search", {{"query", render::quote(unknown.front())}}});
        }
        return f;
    }
    const auto im = indexer::impact(snap, std::move(seeds), p.depth, p.allow_heuristic,
                                    [&] { return env.deadline.passed(); });
    if (im.cut) {
        f.status = "partial";
        f.retry_after_s = 1;
    }
    const auto tests = indexer::test_evidence(snap, im, detail::name_scan(env, 0));
    const Dependents items(snap, im);
    std::size_t unproven = 0;
    if (!p.offset) {
        // Dependents last: a long list is what the size cap cuts, never the verdict.
        f.body = verdict(env, im, tests, several, unknown, f.cap, unproven);
    }
    // A verdict that fills the answer leaves the dependents to the next page.
    const bool crowded = f.body.size() > f.cap / 2;
    auto pg = detail::page(items.size(), p.offset.value_or(0), crowded ? 0 : p.limit);
    f.body +=
        std::string(p.offset ? "" : "\n") + "dependents (" + std::to_string(items.certain()) +
        " certain" +
        (p.allow_heuristic   ? ", " + std::to_string(items.size() - items.certain()) + " uncertain"
         : im.uncertain != 0 ? ", +" + std::to_string(im.uncertain) + " uncertain not followed"
                             : "") +
        "; depth ≤ " + std::to_string(p.depth) + "):\n";
    for (std::size_t i = pg.begin; i < pg.end; ++i) {
        const std::string line = items.line(i, pg.begin);
        if (!pg.takes(i, f, line)) {
            break;
        }
        f.body += line;
    }
    f.body += p.offset ? "" : render::whole_set_note(im);
    const std::size_t listed = pg.end - pg.begin;
    std::optional<render::Call> rest;
    if (const auto cursor = pg.next_cursor) {
        rest = asked_again(env, p, im.seeds, "cursor", render::quote(*cursor));
        f.body += "  ... " + std::to_string(items.size() - pg.end) + " more" +
                  (rest ? "" : " (the same call with cursor " + render::quote(*cursor) + ")") +
                  "\n";
    }
    f.summary =
        std::to_string(im.seeds.size()) + " changed → " + std::to_string(items.size()) +
        " dependents in " + std::to_string(im.files.size()) + " files; tests: " + tests.describe() +
        (listed == items.size() ? ""
         : pg.begin == 0        ? " (" + std::to_string(listed) + " listed)"
         : listed == 0
             ? " (the cursor is past the last one)"
             : " (" + std::to_string(pg.begin + 1) + "-" + std::to_string(pg.end) + " listed)") +
        (im.deeper ? "; more past depth " + std::to_string(p.depth) : "") +
        (im.cut ? "; the deadline stopped the walk, there may be more" : "") +
        (im.uncertain == 0 ? "" : ", +" + std::to_string(im.uncertain) + " uncertain") +
        (unproven == 0
             ? ""
             : "; uses of " + std::to_string(unproven) + " changed names no edge explains") +
        (unknown.empty() ? ""
                         : "; " + std::to_string(unknown.size()) + " not indexed: " +
                               unknown.front() + (unknown.size() > 1 ? ", …" : ""));
    if (im.uncertain != 0) {
        if (auto call = asked_again(env, p, im.seeds, "allow_heuristic", "true")) {
            f.next.push_back(std::move(*call));
        }
    }
    if (rest) {
        f.next.push_back(std::move(*rest));
    }
    return f;
}

} // namespace

ToolSpec impact_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "impact",
        .description =
            "What a change affects, before it is made. Takes #handles, a unified diff or file "
            "ranges; returns the changed symbols, everything that depends on them, the tests they "
            "reach and a risk class. Guessed edges are counted, and listed where nothing is "
            "proven; allow_heuristic follows them.",
        .arguments = {arg::list("handles", max_handles, "#handles or names"),
                      arg::text("diff", "Output of git diff", max_diff),
                      arg::list("files_ranges", 500, "path, path:12 or path:12-40"),
                      arg::integer("depth", 1, 8, 3, "Hops"), detail::limit_argument(200, 200),
                      detail::cursor_argument(), detail::heuristic_argument()},
        .read_only = true,
        .destructive = false,
        .handler =
            [ctx](const ToolArgs& args, rpc::RequestContext& request) {
                return run_tool(ctx, args, request, [&](const ToolEnv& env) {
                    ImpactParams p;
                    p.handles = args.list("handles");
                    p.diff = args.text("diff");
                    for (const auto& r : args.list("files_ranges")) {
                        parse_range(args, r, p.ranges);
                    }
                    if (p.handles.empty() && p.diff.empty() && p.ranges.empty()) {
                        args.fail("nothing names the change", "pass handles, diff or files_ranges");
                    }
                    p.depth = static_cast<std::uint32_t>(args.integer("depth"));
                    p.limit = args.count("limit");
                    if (args.has("cursor")) {
                        p.offset = args.cursor();
                    }
                    p.allow_heuristic = args.flag("allow_heuristic");
                    return impact(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
