// `impact`: what breaks if this changes. The change is named by handles, a
// unified diff, or file ranges; all seeds walk together (one multi-source
// reverse BFS) over certain edges, the others counted (`+K`), listed under a symbol that
// nothing certain leads to, and followed only with allow_heuristic (ADR 0010), then the tests,
// the nearest first, those that only may run the change too (index/test_evidence.hpp), and a risk
// class. The dependents are paged; what they come to is on the first page. A long list of them is
// by file, each path once, after how many each file has. Each list of that page has a share of the
// answer, and says how many more there are: a hundred tests must not take the room of what the
// question was about.
//
// `list: "tests"` answers with the test files to run instead (mcp/tools/impact_tests.hpp).
#include "engine/index/test_evidence.hpp"
#include "engine/index/whole_sets.hpp"
#include "engine/mcp/code_tools.hpp"
#include "engine/render/choices.hpp"
#include "engine/render/tests.hpp"
#include "mcp/tools/common.hpp"
#include "mcp/tools/impact_tests.hpp"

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

struct ImpactParams {
    std::vector<std::string> handles;
    std::string diff;
    indexer::LineRanges ranges;
    std::uint32_t depth = 3;
    std::size_t limit = 200;
    /// The first dependent of a page that goes on with the list; none: the whole answer.
    std::optional<std::size_t> offset;
    bool allow_heuristic = false;
    /// The tests to run are asked for, and not the dependents.
    bool tests = false;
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
std::size_t add_unexplained(const ToolEnv& env, std::span<const std::vector<std::uint32_t>> changed,
                            const indexer::Impact& im, std::size_t cap, std::string& body) {
    constexpr std::size_t symbols = 50; // a change larger than that is read by its tests
    constexpr std::size_t wanted = 20;
    std::vector<std::uint32_t> seeds; // a symbol of many places with all of them
    for (const auto& symbol : changed.first(std::min(changed.size(), symbols))) {
        seeds.insert(seeds.end(), symbol.begin(), symbol.end());
    }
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
    std::size_t left = 0;
    for (const auto& zero : zeroes) {
        named += zero.uses.unnamed() ? 0U : 1U;
        if (out.size() > cap) {
            ++left;
            continue;
        }
        const std::string symbol = "- " + detail::node_line(*env.snap, zero.node);
        const bool room = out.size() < cap / 2;
        out += zero.guesses.empty()
                   ? symbol + ": " + render::unexplained(*env.snap, zero.uses) + "\n"
                   : symbol + "\n" +
                         render::open_lines(*env.snap, zero,
                                            {.indent = "  ", .guesses = room ? shown : 0});
    }
    if (left != 0) {
        out += "- ... " + std::to_string(left) + " more\n";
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
/// name, one is a whole file, or one is some places of a container: its handle asks about all.
std::optional<render::Call> asked_again(const ToolEnv& env, const ImpactParams& p,
                                        const std::vector<std::uint32_t>& seeds,
                                        std::string_view name, std::string json) {
    render::Call call = env.call.without("cursor");
    if (!p.diff.empty()) {
        std::vector<std::string> handles;
        for (const auto& symbol : indexer::by_symbol(*env.snap, seeds)) {
            const auto row = env.snap->graph().ref(symbol.front()).row;
            if (row == indexer::kNoIndex || handles.size() == max_handles ||
                indexer::whole_symbol(*env.snap, {row}).size() != symbol.size()) {
                return std::nullopt;
            }
            handles.push_back(indexer::symbol_handle(*env.snap, row));
        }
        call = call.without("diff").without("files_ranges").with("handles", render::quote(handles));
    }
    return call.with(name, std::move(json));
}

/// The same for the tests to run. A changed path that is not indexed decides what they are, and no
/// symbol names it: with one in a diff only the diff itself asks the same.
std::optional<render::Call> tests_asked_again(const ToolEnv& env, const ImpactParams& p,
                                              const std::vector<std::uint32_t>& seeds,
                                              const std::vector<std::string>& unknown,
                                              std::string_view name, std::string json) {
    if (!p.diff.empty() && !unknown.empty()) {
        return std::nullopt;
    }
    return asked_again(env, p, seeds, name, std::move(json));
}

/// A line for each of `items` while they take at most `room` bytes, and then how many more there
/// are, with `rest`: how to get them.
template <class Items, class Line>
std::string some_of(const Items& items, std::size_t room, const std::string& rest, Line&& line) {
    std::string out;
    std::size_t listed = 0;
    for (const auto& item : items) {
        const std::string next = "- " + line(item) + "\n";
        if (out.size() + next.size() > room) {
            out.append("- ... ").append(std::to_string(items.size() - listed));
            return out.append(" more").append(rest).append("\n");
        }
        out += next;
        ++listed;
    }
    return out;
}

/// The files of the change and of what depends on it, in `room` bytes. Of a long list those with
/// the most dependents come first, with how many each has.
std::string file_lines(const indexer::IndexSnapshot& snap, const indexer::Impact& im,
                       std::size_t room) {
    const std::string head = "\nfiles (" + std::to_string(im.files.size()) + "):\n";
    if (im.items.size() <= by_file_from) {
        return head + some_of(im.files, room, "", [](const std::string& path) { return path; });
    }
    std::map<std::string_view, std::size_t> dependents;
    for (const std::string& path : im.files) {
        dependents.emplace(path, 0); // a changed file may have none
    }
    for (const auto& item : im.items) {
        ++dependents[snap.files()[snap.graph().ref(item.node).file]->path];
    }
    std::vector<std::pair<std::string_view, std::size_t>> most(dependents.begin(),
                                                               dependents.end());
    std::ranges::stable_sort(most, std::greater<>{}, [](const auto& file) { return file.second; });
    return head + some_of(most, room, "", [](const auto& file) {
               return std::string(file.first) + " (" + std::to_string(file.second) + ")";
           });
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

/// What stands before the dependents: the `changed` symbols, and the risk.
std::string change(const ToolEnv& env, std::span<const std::vector<std::uint32_t>> changed,
                   const indexer::Impact& im, const indexer::TestEvidence& tests,
                   const std::string& several, std::size_t cap) {
    return "changed (" + std::to_string(changed.size()) + "):\n" +
           some_of(changed, cap / 6, "",
                   [&](const std::vector<std::uint32_t>& symbol) {
                       std::string lines = render::changed_lines(
                           *env.snap, std::span(&symbol, 1), "",
                           [&](std::uint32_t node) { return detail::node_line(*env.snap, node); });
                       lines.pop_back(); // the last one ends once
                       return lines;
                   }) +
           several + "\nrisk: " + indexer::risk(*env.snap, im, tests).describe() + "\n";
}

/// How to get the tests that have no room.
constexpr std::string_view all_tests = R"( (the same call with "list":"tests" has every one))";

/// What stands after them: the tests, `unproven` of the changed symbols that code no edge
/// explains still names, and the files.
std::string reached(const ToolEnv& env, std::span<const std::vector<std::uint32_t>> changed,
                    const indexer::Impact& im, const indexer::TestEvidence& tests,
                    const std::vector<std::string>& unknown, std::size_t cap,
                    std::size_t& unproven) {
    const auto as_it_is = [](const std::string& text) { return text; };
    std::string out = "\ntests (" + tests.describe() + "):\n" +
                      some_of(tests.proven, cap / 6, std::string(all_tests), as_it_is) +
                      render::test_lines(*env.snap, tests, "- ", possible_shown);
    unproven = add_unexplained(env, changed, im, cap / 8, out);
    out += file_lines(*env.snap, im, cap / 12);
    if (!unknown.empty()) {
        out += "not indexed (" + std::to_string(unknown.size()) + "):\n" +
               some_of(unknown, cap / 12, "", as_it_is);
    }
    return out;
}

render::Frame impact(const ToolEnv& env, const ImpactParams& p) {
    const auto& snap = *env.snap;
    render::Frame f;
    std::vector<std::uint32_t> seeds;
    std::vector<std::string> unknown;
    std::string several;
    std::vector<std::string> meant; // the handles, the nearest for one that names nothing
    for (const auto& h : p.handles) {
        auto symbols = detail::named(snap, h);
        for (auto& symbol : symbols) {
            symbol = indexer::whole_symbol(snap, std::move(symbol));
        }
        meant.push_back(h);
        if (symbols.empty()) {
            unknown.push_back(h);
            if (const auto nearest = indexer::nearest_symbols(snap, h, detail::nearest_shown);
                !nearest.empty()) {
                several += "\"" + h + "\" names nothing; nearest names:\n" +
                           detail::nearest_lines(snap, nearest);
                meant.back() = indexer::symbol_handle(snap, nearest.front());
            }
        }
        for (const auto& rows : symbols) {
            several += render::other_side(snap, h, rows) +
                       render::which_arity(snap, h, rows, render::About::all);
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
    // Of a lockfile alone the tests are known, and nothing else.
    if (p.tests && !(seeds.empty() && p.diff.empty() && p.ranges.empty())) {
        auto run = tests_to_run(env, seeds, unknown, p.offset.value_or(0), p.limit);
        if (run.next_cursor || run.cut) {
            if (auto call = tests_asked_again(
                    env, p, seeds, unknown, run.cut ? "list" : "cursor",
                    render::quote(run.cut ? std::string("tests") : *run.next_cursor))) {
                run.frame.next.push_back(std::move(*call));
            }
        }
        return std::move(run.frame);
    }
    if (seeds.empty()) {
        f.status = "not_found";
        f.summary = "the change names nothing indexed";
        for (const auto& u : unknown) {
            f.body += "- not indexed: " + u + "\n";
        }
        f.body += several;
        if (meant != p.handles) {
            f.next.push_back(env.call.with("handles", render::quote(meant)));
        } else if (!unknown.empty()) {
            f.next.push_back({"search", {{"query", render::quote(unknown.front())}}});
        }
        return f;
    }
    const auto im = indexer::impact(snap, indexer::with_every_place(snap, seeds), p.depth,
                                    p.allow_heuristic, [&] { return env.deadline.passed(); });
    const auto changed = indexer::by_symbol(snap, im.seeds);
    if (im.cut) {
        f.status = "partial";
        f.retry_after_s = 1;
    }
    const auto tests = indexer::test_evidence(snap, im, detail::name_scan(env, 0));
    const Dependents items(snap, im);
    std::size_t unproven = 0;
    std::string after;
    if (!p.offset) {
        f.body = change(env, changed, im, tests, several, f.cap);
        after = reached(env, changed, im, tests, unknown, f.cap, unproven);
    }
    auto pg = detail::page(items.size(), p.offset.value_or(0), p.limit);
    pg.after = after.size(); // the list ends where the rest still has its room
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
        if (!im.cut) { // else the list is another one the next time
            rest = asked_again(env, p, im.seeds, "cursor", render::quote(*cursor));
        }
        f.body += "  ... " + std::to_string(items.size() - pg.end) + " more" +
                  (rest     ? ""
                   : im.cut ? " (the deadline cut the walk: ask again, without a cursor)"
                            : " (the same call with cursor " + render::quote(*cursor) + ")") +
                  "\n";
    }
    f.body += after;
    f.summary =
        std::to_string(changed.size()) + " changed → " + std::to_string(items.size()) +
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
    if (meant != p.handles && !p.offset) {
        f.next.push_back(env.call.with("handles", render::quote(meant)));
    }
    if (im.uncertain != 0) {
        if (auto call = asked_again(env, p, im.seeds, "allow_heuristic", "true")) {
            f.next.push_back(std::move(*call));
        }
    }
    if (rest) {
        f.next.push_back(std::move(*rest));
    }
    if (after.find(all_tests) != std::string::npos) {
        if (auto call = tests_asked_again(env, p, seeds, unknown, "list", render::quote("tests"))) {
            f.next.push_back(std::move(*call));
        }
    }
    return f;
}

} // namespace

ToolSpec impact_tool(const ToolContext& ctx) {
    return ToolSpec{
        .name = "impact",
        .description =
            "What breaks if this changes, and which tests run it, through other files too. Takes "
            "#handles or names, a unified diff or file ranges; returns what depends on them, the "
            "tests and a risk class. Guessed edges are counted; allow_heuristic follows them.",
        .arguments = {arg::list("handles", max_handles, "#handles or names"),
                      arg::text("diff", "Output of git diff", max_diff),
                      arg::list("files_ranges", 500, "path, path:12 or path:12-40"),
                      arg::integer("depth", 1, 8, 3, "Hops; tests have no limit"),
                      detail::limit_argument(200, 200), detail::cursor_argument(),
                      detail::heuristic_argument(),
                      arg::choice("list", {"tests"}, "", "The test files to run instead")},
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
                    p.tests = args.text("list") == "tests";
                    return impact(env, p);
                });
            },
        .meta = {},
    };
}

} // namespace ulsp::mcp
