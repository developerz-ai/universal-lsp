// Question verbs: search, symbol, relations, impact, affected, cycles,
// check-layers, check-docs (`path` is in verbs_path.cpp).
// Each opens the index read-only, reconciles with the disk (answers carry
// the files pending since the last sync), asks engine/index/queries and
// prints through engine/render.
#include "cli/verbs.hpp"
#include "engine/core/count.hpp"
#include "engine/core/path_encoding.hpp"
#include "engine/core/shell_word.hpp"
#include "engine/index/affected.hpp"
#include "engine/index/architecture.hpp"
#include "engine/index/doc_mentions.hpp"
#include "engine/index/history.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/mcp/tool_env.hpp"
#include "engine/render/answers.hpp"
#include "engine/render/uses.hpp"

#include <algorithm>
#include <set>
#include <span>

namespace ulsp::cli {
namespace {

using indexer::IndexSnapshot;

struct Query {
    indexer::SnapshotPtr snap;
    render::JsonOut out;
};

Query open(Session& s) {
    auto snap = s.open_for_query().snapshot();
    s.attach_index(*snap);
    return {std::move(snap), {s.doc(), s.data()}};
}

Answer from(const render::Rendered& r, Exit exit = Exit::ok) {
    Answer a;
    a.exit = exit;
    a.summary = r.summary;
    a.text = r.text;
    return a;
}

std::string join(const std::vector<std::string>& words) {
    std::string out;
    for (const auto& w : words) {
        out += (out.empty() ? "" : " ") + w;
    }
    return out;
}

constexpr std::size_t uses_wanted = 20;

/// How far a question looks for uses of a name (index/name_uses.hpp): from now, as long as an
/// MCP tool does. It opens each file of the language, which takes minutes from a busy disk;
/// the answer says how many it did not read.
indexer::NameScan name_scan(const Session& s) {
    return {.root = s.root(),
            .limit = uses_wanted,
            .expired = [deadline = mcp::Deadline(
                            s.env().clock, mcp::default_deadline)] { return deadline.passed(); },
            .indexed_words = true};
}

/// `open` as this answer tells of it: without the guesses where --allow-heuristic has put them
/// among its edges.
std::vector<indexer::Unproven> beside(const Session& s, std::vector<indexer::Unproven> open) {
    for (auto& each : open) {
        if (s.args().has("--allow-heuristic")) {
            each.guesses.clear();
        }
    }
    return open;
}

/// Paths as given (relative to cwd or absolute) made workspace-relative.
std::vector<std::string> workspace_paths(const Session& s, const std::vector<std::string>& in) {
    std::vector<std::string> out;
    out.reserve(in.size());
    for (const auto& p : in) {
        out.push_back(s.workspace_path(p));
    }
    return out;
}

/// The lines of `--stdin`, workspace-relative. They are relative to the root, as
/// `git diff --name-only` writes them wherever it runs and as `--diff` reads them. One that
/// names an indexed file from the current directory was perhaps meant so (`--relative`):
/// that is said, for the tests of the wrong file look like those of the right one.
std::vector<std::string> read_paths(const Session& s, const IndexSnapshot& snap) {
    std::vector<std::string> out;
    std::size_t doubted = 0;
    std::string first;
    std::string line;
    while (std::getline(s.env().in, line)) {
        if (line.ends_with('\r')) {
            line.pop_back(); // no indexed path ends in one: core::has_control
        }
        if (line.empty()) {
            continue;
        }
        const auto path = core::path_from_utf8(line);
        out.push_back(s.workspace_path(s.root() / path)); // an absolute one stays itself
        if (const auto here = s.workspace_path(path);
            here != out.back() && snap.file_index(here) && doubted++ == 0) {
            first.append(line).append(" is read as ").append(out.back());
            first.append(", not as ").append(here);
        }
    }
    if (doubted != 0) {
        s.env().err << "ulsp: --stdin takes paths from the root of the workspace: " << first
                    << (doubted == 1 ? "" : " (and " + std::to_string(doubted - 1) + " more)")
                    << "; for paths from here, drop --relative or pass them as operands\n";
    }
    return out;
}

/// The changed lines `--diff <from>` names. No diff at all (a file list, an error
/// message piped in) is a usage error, never "nothing changed".
indexer::LineRanges read_diff(const Session& s, const std::string& from) {
    const std::string text = s.read_input(from);
    auto changes = indexer::parse_unified_diff(text);
    if (changes.empty() && text.find_first_not_of(" \t\r\n") != std::string::npos) {
        throw VerbFailure(Exit::usage, "the input of --diff is no unified diff",
                          "pipe `git diff`, or pass paths: `ulsp affected <path>...`");
    }
    return changes;
}

/// The files of the change the index does not hold. Nothing is known of what
/// depends on them, so the answer is not whole: exit 1, each one on stderr.
Exit note_unknown(Session& s, const std::vector<std::string>& unknown) {
    auto& d = s.doc();
    const auto arr = d.array();
    for (const auto& u : unknown) {
        d.push(arr, d.string(u));
        s.env().err << "ulsp: not indexed, so what depends on it is unknown: " << u << '\n';
    }
    d.set(s.data(), "not_indexed", arr);
    return unknown.empty() ? Exit::ok : Exit::verdict_false;
}

/// What a doubt of the test list is about, for whoever reads why the step failed.
std::string_view reason(indexer::DoubtKind kind) {
    switch (kind) {
    case indexer::DoubtKind::entry_point:
        return "started from outside the code: by a request, as a process, by a framework";
    case indexer::DoubtKind::test_support:
        return "a test framework loads it, and no test names it";
    case indexer::DoubtKind::unused_file:
        return "nothing indexed uses it";
    case indexer::DoubtKind::unread_uses:
        return "more places spell its name than were read";
    }
    return "";
}

/// The places past which nothing tells what test there is, on stderr and in `doubts`.
void note_doubts(Session& s, const IndexSnapshot& snap, const std::vector<indexer::Doubt>& doubts) {
    constexpr std::size_t shown = 8;
    auto& d = s.doc();
    const auto arr = d.array();
    if (!doubts.empty()) {
        s.env().err << "ulsp: a test may be missing from this list. No code here shows all that "
                       "leads to "
                    << core::counted(doubts.size(), "place") << " the change reaches:\n";
    }
    for (std::size_t i = 0; i < doubts.size(); ++i) {
        const auto& [node, kind] = doubts[i];
        const auto item = render::node_json(d, snap, node);
        d.set(item, "why", d.string(indexer::to_string(kind)));
        d.push(arr, item);
        if (i < shown) {
            const auto v = indexer::view(snap, node);
            s.env().err << "  " << v.kind << (v.name.empty() ? "" : " " + v.name) << " (" << v.path
                        << (v.row ? ":" + std::to_string(v.line) : "") << "): " << reason(kind)
                        << '\n';
        }
    }
    if (doubts.size() > shown) {
        s.env().err << "  and " << doubts.size() - shown << " more: `--json` has them all\n";
    }
    d.set(s.data(), "doubts", arr);
}

using Symbols = std::vector<std::vector<indexer::Row>>;

constexpr std::size_t max_listed_symbols = 8;

/// `"main" names 2 symbols: function main (go/main.go:7) #a1b2c3, ...`
std::string names_several(const IndexSnapshot& snap, const std::string& spec,
                          const Symbols& symbols) {
    std::string out = "\"" + spec + "\" names " + std::to_string(symbols.size()) + " symbols: ";
    for (std::size_t i = 0; i < std::min(symbols.size(), max_listed_symbols); ++i) {
        const auto v = indexer::view(snap, snap.row_node(symbols[i].front()));
        out += (i == 0 ? "" : ", ") + v.kind + " " + v.name + " (" + v.path + ":" +
               std::to_string(v.line) + ") " + indexer::symbol_handle(snap, symbols[i].front());
    }
    if (symbols.size() > max_listed_symbols) {
        out += ", +" + std::to_string(symbols.size() - max_listed_symbols) + " more";
    }
    return out;
}

/// This command line with `operand` for operand `at`.
std::string asked_again(const Parsed& parsed, std::size_t at, const std::string& operand) {
    std::string out = "ulsp " + parsed.command->name();
    for (const auto& [flag, values] : parsed.flags) {
        if (values.empty()) {
            out += " " + flag;
        }
        for (const auto& value : values) {
            out += " " + flag + "=" + core::shell_word(value);
        }
    }
    out += " --";
    for (std::size_t i = 0; i < parsed.positional.size(); ++i) {
        out += " " + core::shell_word(i == at ? operand : parsed.positional[i]);
    }
    return out;
}

/// A failure prints no notes under it, so it says itself where it did not look.
VerbFailure no_symbol(const Session& s, const std::string& spec) {
    const std::string search = "ulsp search -- " + core::shell_word(spec);
    std::string problem = "no symbol matches \"" + spec + "\"";
    for (const std::string& note : s.unseen()) {
        problem += "; " + note;
    }
    return {Exit::verdict_false,
            std::move(problem),
            "run `" + search + "` and pass a handle (#xxxxxx)",
            {search}};
}

VerbFailure several_symbols(const Session& s, const IndexSnapshot& snap, std::size_t at,
                            const Symbols& symbols) {
    std::vector<std::string> next;
    for (std::size_t i = 0; i < std::min(symbols.size(), max_listed_symbols); ++i) {
        next.push_back(asked_again(s.args(), at, indexer::symbol_handle(snap, symbols[i].front())));
    }
    return {Exit::usage, names_several(snap, s.args().positional[at], symbols),
            "pass the handle of one, or path:name", std::move(next)};
}

} // namespace

std::vector<indexer::Row> one_symbol(const Session& s, const IndexSnapshot& snap, std::size_t at) {
    const auto& spec = s.args().positional[at];
    auto symbols = indexer::named_symbols(snap, spec);
    if (symbols.empty()) {
        throw no_symbol(s, spec);
    }
    if (symbols.size() > 1) {
        throw several_symbols(s, snap, at, symbols);
    }
    return std::move(symbols.front());
}

Answer verb_search(Session& s) {
    auto q = open(s);
    const std::string query = join(s.args().positional);
    // Not the best --limit alone: an answer the limit cuts says out of how many.
    const auto hits = indexer::every_match(*q.snap, query);
    return from(render::search(*q.snap, query, hits, s.args().number("--limit"), q.out));
}

Answer verb_symbol(Session& s) {
    auto q = open(s);
    const std::string spec = s.args().positional.front();
    const auto symbols = indexer::named_symbols(*q.snap, spec);
    if (symbols.size() > 1) {
        throw several_symbols(s, *q.snap, 0, symbols);
    }
    const auto rows = symbols.empty() ? std::vector<indexer::Row>{} : symbols.front();
    const auto history = indexer::History::for_symbols(s.cache_dir(), *q.snap, rows);
    const std::size_t limit = s.args().number("--limit");
    auto r = render::symbols(*q.snap, s.root(), spec, rows, limit, q.out, &history);
    std::vector<std::uint32_t> listed;
    for (std::size_t i = 0; i < std::min(limit, rows.size()); ++i) {
        listed.push_back(q.snap->row_node(rows[i]));
    }
    render::add_unexplained(
        r, *q.snap, indexer::open_uses(*q.snap, listed, true, name_scan(s), indexer::beside_parses),
        q.out);
    Answer a = from(r, rows.empty() ? Exit::verdict_false : Exit::ok);
    if (rows.empty()) {
        a.next = no_symbol(s, spec).next();
    }
    return a;
}

Answer verb_relations(Session& s) {
    auto q = open(s);
    const auto rows = one_symbol(s, *q.snap, 0);
    const std::uint32_t node = q.snap->row_node(rows.front());
    auto r = render::relations(*q.snap,
                               indexer::relations(*q.snap, node, s.args().has("--allow-heuristic")),
                               s.args().number("--limit"), q.out);
    const auto scan = name_scan(s);
    render::add_unexplained(
        r, *q.snap,
        beside(s, indexer::open_uses(*q.snap, std::span(&node, 1), true, scan, scan.most_parsed)),
        q.out);
    // Edges are one definition's: the other overloads of its name are named beside it.
    r.text += render::other_matches(*q.snap, s.args().positional.front(), rows);
    const auto overloads = s.doc().array();
    std::set<std::uint32_t> named{q.snap->graph().canonical(node)};
    for (const auto row : rows) {
        const auto other = q.snap->row_node(row);
        if (named.insert(q.snap->graph().canonical(other)).second) {
            s.doc().push(overloads, render::node_json(s.doc(), *q.snap, other));
        }
    }
    s.doc().set(s.data(), "overloads", overloads);
    return from(r);
}

Answer verb_impact(Session& s) {
    const auto& args = s.args();
    if (!args.has("--diff") && args.positional.empty()) {
        throw UsageError("`impact` needs a symbol or --diff <file>",
                         "run `ulsp impact <symbol>` or `git diff | ulsp impact --diff -`");
    }
    auto q = open(s);
    const auto depth = static_cast<std::uint32_t>(args.number("--depth"));
    std::vector<std::uint32_t> seeds;
    std::vector<std::string> unknown;
    if (const auto diff = args.value("--diff")) {
        seeds = indexer::seeds_for_changes(*q.snap, read_diff(s, *diff), unknown);
    }
    // Every symbol a name may mean: too wide a blast radius is seen, a missed one is not.
    std::string several;
    for (const auto& spec : args.positional) {
        const auto symbols = indexer::named_symbols(*q.snap, spec);
        if (symbols.empty()) {
            throw no_symbol(s, spec);
        }
        for (const auto& rows : symbols) {
            for (const auto row : rows) {
                seeds.push_back(q.snap->graph().canonical(q.snap->row_node(row)));
            }
        }
        if (symbols.size() > 1) {
            several += names_several(*q.snap, spec, symbols) + "; this is the impact of them all\n";
        }
    }
    const auto im =
        indexer::impact(*q.snap, std::move(seeds), depth, args.has("--allow-heuristic"));
    auto r = render::impact(*q.snap, im, depth, args.number("--limit"), q.out);
    const auto zeroes = beside(s, indexer::unproven_zeroes(*q.snap, im.seeds, false, name_scan(s)));
    render::add_unexplained(r, *q.snap, zeroes, q.out);
    const std::size_t unchecked = indexer::symbols_among(*q.snap, im.seeds) - zeroes.size();
    r.text += render::not_looked_for(unchecked, !zeroes.empty());
    s.doc().set(s.data(), "names_not_checked",
                s.doc().integer(static_cast<std::int64_t>(unchecked)));
    r.text += several;
    return from(r, note_unknown(s, unknown));
}

Answer verb_affected(Session& s) {
    auto q = open(s);
    const auto& args = s.args();
    std::vector<std::string> files = workspace_paths(s, args.positional);
    if (args.has("--stdin")) {
        const auto listed = read_paths(s, *q.snap);
        files.insert(files.end(), listed.begin(), listed.end());
    }
    std::vector<std::uint32_t> seeds;
    std::vector<std::string> unknown;
    if (const auto diff = args.value("--diff")) {
        seeds = indexer::seeds_for_changes(*q.snap, read_diff(s, *diff), unknown);
    }
    auto more = indexer::seeds_for_files(*q.snap, files, unknown);
    seeds.insert(seeds.end(), more.begin(), more.end());
    // Test selection over-selects on purpose: a test that maybe depends on
    // the change runs (a skipped one is a red build nobody saw).
    const auto depth = args.has("--depth") ? static_cast<std::uint32_t>(args.number("--depth"))
                                           : indexer::kAnyDepth;
    const auto tests = indexer::affected_tests(*q.snap, seeds, depth, s.root());
    const std::size_t limit = args.number("--limit");
    Answer a = from(render::path_list("affected tests", tests.files, limit, q.out),
                    note_unknown(s, unknown));
    a.raw = true;
    s.doc().set(s.data(), "deeper", s.doc().boolean(tests.deeper));
    // stdout is a list for a test runner: what is not on it is said beside it.
    if (tests.files.size() > limit) {
        s.env().err << "ulsp: " << limit << " of " << tests.files.size()
                    << " test files are listed: --limit cut the others\n";
    }
    if (tests.deeper) {
        s.env().err << "ulsp: more depends on the change beyond --depth " << args.text("--depth")
                    << ": a test there is not listed\n";
    }
    note_doubts(s, *q.snap, tests.doubts);
    // Whoever skips the other tests does it on this exit code. A changed file that is not
    // indexed yet may be a test, or lead to one.
    if (tests.files.size() > limit || tests.deeper || !tests.doubts.empty() ||
        q.snap->status().pending != 0) {
        a.exit = Exit::verdict_false;
    }
    return a;
}

Answer verb_cycles(Session& s) {
    auto q = open(s);
    const auto cycles = indexer::import_cycles(*q.snap);
    return from(render::cycles(cycles, q.out), cycles.empty() ? Exit::ok : Exit::verdict_false);
}

Answer verb_check_docs(Session& s) {
    auto q = open(s);
    Session::require_fresh(*q.snap);
    const auto drift = indexer::doc_drift(*q.snap).found;
    auto& d = s.doc();
    const auto list = d.array();
    std::string text;
    for (const auto& x : drift) {
        text += x.path + ":" + std::to_string(x.line) + ": `" + x.span +
                "` names no definition in the index\n";
        const auto item = d.object();
        d.set(item, "path", d.string(x.path));
        d.set(item, "line", d.integer(x.line));
        d.set(item, "span", d.string(x.span));
        d.push(list, item);
    }
    d.set(s.data(), "drift", list);
    Answer a;
    a.exit = drift.empty() ? Exit::ok : Exit::verdict_false;
    a.summary = std::to_string(drift.size()) + " stale code references in the docs";
    a.text = text + a.summary + "\n";
    return a;
}

Answer verb_check_layers(Session& s) {
    const auto config = workspace::Config::load(s.root(), "");
    if (config.layers().empty()) {
        throw VerbFailure(Exit::unusable, "no layers declared for " + s.root().string(),
                          "add [layers.<name>] tables with paths and may_use to ulsp.toml "
                          "(docs/engine/config.md)");
    }
    auto q = open(s);
    Session::require_fresh(*q.snap);
    const auto violations = indexer::layer_violations(*q.snap, config);
    auto& d = s.doc();
    const auto list = d.array();
    std::string text;
    for (const auto& v : violations) {
        const auto from = indexer::view(*q.snap, v.from);
        const auto to = indexer::view(*q.snap, v.to);
        const auto at = [](const indexer::NodeView& n) {
            return n.line == 0 ? n.path : n.path + ":" + std::to_string(n.line);
        };
        const auto name = [](const indexer::NodeView& n) {
            return n.name.empty() ? n.path : n.name;
        };
        text += at(from) + ": " + v.from_layer + " may not use " + v.to_layer + ": `" + name(from) +
                "` " + std::string(analysis::graph::to_string(v.edge.kind)) + " `" + name(to) +
                "` (" + at(to) + ")\n";
        const auto item = d.object();
        d.set(item, "from", render::node_json(d, *q.snap, v.from));
        d.set(item, "from_layer", d.string(v.from_layer));
        d.set(item, "to", render::node_json(d, *q.snap, v.to));
        d.set(item, "to_layer", d.string(v.to_layer));
        d.set(item, "edge", d.string(analysis::graph::to_string(v.edge.kind)));
        d.push(list, item);
    }
    d.set(s.data(), "violations", list);
    Answer a;
    a.exit = violations.empty() ? Exit::ok : Exit::verdict_false;
    a.summary = std::to_string(violations.size()) + " layer violations across " +
                std::to_string(config.layers().size()) + " declared layers";
    a.text = text + a.summary + "\n";
    return a;
}

} // namespace ulsp::cli
