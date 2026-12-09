// Question verbs: search, symbol, relations, impact, path, affected, cycles,
// check-layers.
// Each opens the index read-only, reconciles with the disk (answers carry
// the files pending since the last sync), asks engine/index/queries and
// prints through engine/render — the same calls the MCP tools make.
#include "cli/verbs.hpp"
#include "engine/index/architecture.hpp"
#include "engine/index/doc_mentions.hpp"
#include "engine/index/history.hpp"
#include "engine/render/answers.hpp"

#include <algorithm>

namespace ulsp::cli {
namespace {

namespace fs = std::filesystem;
using indexer::IndexSnapshot;

constexpr std::size_t default_limit = 20;
constexpr std::uint32_t default_depth = 3;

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

/// The one row a spec must name; an unknown spec is a verdict, not an error.
indexer::Row one_symbol(const IndexSnapshot& snap, const std::string& spec) {
    const auto rows = indexer::resolve_symbol(snap, spec);
    if (rows.empty()) {
        throw VerbFailure(Exit::verdict_false, "no symbol matches \"" + spec + "\"",
                          "run `ulsp search " + spec + "` and pass a handle (#xxxxxx)");
    }
    return rows.front();
}

/// Paths as given (relative to cwd or absolute) made workspace-relative.
std::vector<std::string> workspace_paths(const Session& s, const std::vector<std::string>& in) {
    std::vector<std::string> out;
    for (const auto& p : in) {
        fs::path path = p;
        if (path.is_relative()) {
            path = s.env().cwd / path;
        }
        const auto inside_root = [](const fs::path& relative) {
            return !relative.empty() && *relative.begin() != "..";
        };
        const auto lexical = path.lexically_normal().lexically_relative(s.root());
        if (inside_root(lexical)) {
            out.push_back(lexical.generic_string());
            continue;
        }
        std::error_code ec;
        // Resolve an alias of the checkout or its parents without following
        // a changed file's new symlink target.
        const auto parent = fs::weakly_canonical(path.parent_path(), ec);
        if (!ec) {
            const auto named = (parent / path.filename()).lexically_relative(s.root());
            if (inside_root(named)) {
                out.push_back(named.generic_string());
                continue;
            }
        }
        out.push_back((lexical.empty() ? path.lexically_normal() : lexical).generic_string());
    }
    return out;
}

void note_unknown(Session& s, const std::vector<std::string>& unknown) {
    auto& d = s.doc();
    const auto arr = d.array();
    for (const auto& u : unknown) {
        d.push(arr, d.string(u));
    }
    d.set(s.data(), "not_indexed", arr);
}

} // namespace

Answer verb_search(Session& s) {
    auto q = open(s);
    const std::string query = join(s.args().positional);
    const auto hits = indexer::search(*q.snap, query, s.args().number("--limit", default_limit));
    return from(render::search(*q.snap, query, hits, q.out));
}

Answer verb_symbol(Session& s) {
    auto q = open(s);
    const std::string spec = s.args().positional.front();
    auto rows = indexer::resolve_symbol(*q.snap, spec);
    const std::size_t limit = s.args().number("--limit", default_limit);
    if (rows.size() > limit) {
        rows.resize(limit);
    }
    const auto history = indexer::History::for_symbols(s.cache_dir(), *q.snap, rows);
    Answer a = from(render::symbols(*q.snap, s.root(), spec, rows, q.out, &history),
                    rows.empty() ? Exit::verdict_false : Exit::ok);
    if (rows.empty()) {
        a.next.push_back("ulsp search " + spec);
    }
    return a;
}

Answer verb_relations(Session& s) {
    auto q = open(s);
    const auto row = one_symbol(*q.snap, s.args().positional.front());
    return from(render::relations(
        *q.snap,
        indexer::relations(*q.snap, q.snap->row_node(row), s.args().has("--allow-heuristic")),
        q.out));
}

Answer verb_impact(Session& s) {
    auto q = open(s);
    const auto& args = s.args();
    const auto depth = static_cast<std::uint32_t>(args.number("--depth", default_depth));
    std::vector<std::uint32_t> seeds;
    std::vector<std::string> unknown;
    if (const auto diff = args.value("--diff")) {
        seeds = indexer::seeds_for_changes(
            *q.snap, indexer::parse_unified_diff(s.read_input(*diff)), unknown);
    }
    for (const auto& spec : args.positional) {
        seeds.push_back(q.snap->row_node(one_symbol(*q.snap, spec)));
    }
    if (!args.has("--diff") && args.positional.empty()) {
        throw VerbFailure(Exit::usage, "`impact` needs a symbol or --diff <file>",
                          "run `ulsp impact <symbol>` or `git diff | ulsp impact --diff -`");
    }
    const auto im = indexer::impact(*q.snap, std::move(seeds), depth, args.number("--limit", 200),
                                    args.has("--allow-heuristic"));
    note_unknown(s, unknown);
    return from(render::impact(*q.snap, im, depth, q.out));
}

Answer verb_path(Session& s) {
    auto q = open(s);
    const auto& from_spec = s.args().positional[0];
    const auto& to_spec = s.args().positional[1];
    const auto a = q.snap->row_node(one_symbol(*q.snap, from_spec));
    const auto b = q.snap->row_node(one_symbol(*q.snap, to_spec));
    const auto found = indexer::dependency_path(*q.snap, a, b, s.args().has("--allow-heuristic"));
    return from(render::path(*q.snap, from_spec, to_spec, found, q.out),
                found.path ? Exit::ok : Exit::verdict_false);
}

Answer verb_affected(Session& s) {
    auto q = open(s);
    const auto& args = s.args();
    std::vector<std::string> files = args.positional;
    if (args.has("--stdin")) {
        std::string line;
        while (std::getline(s.env().in, line)) {
            if (!line.empty()) {
                files.push_back(line);
            }
        }
    }
    std::vector<std::uint32_t> seeds;
    std::vector<std::string> unknown;
    if (const auto diff = args.value("--diff")) {
        seeds = indexer::seeds_for_changes(
            *q.snap, indexer::parse_unified_diff(s.read_input(*diff)), unknown);
    }
    auto paths = workspace_paths(s, files);
    const auto stdin_begin = paths.begin() + static_cast<std::ptrdiff_t>(args.positional.size());
    for (auto it = stdin_begin; it != paths.end(); ++it) {
        if (it->ends_with('\r') && !q.snap->file_index(*it)) {
            it->pop_back();
        }
    }
    paths.erase(std::remove(stdin_begin, paths.end(), std::string{}), paths.end());
    auto more = indexer::seeds_for_files(*q.snap, paths, unknown);
    seeds.insert(seeds.end(), more.begin(), more.end());
    // Test selection over-selects on purpose: a test that maybe depends on
    // the change runs (a skipped one is a red build nobody saw).
    const auto im = indexer::impact(*q.snap, std::move(seeds),
                                    static_cast<std::uint32_t>(args.number("--depth", 8)),
                                    args.number("--limit", 10000), true);
    note_unknown(s, unknown);
    Answer a = from(render::path_list("affected tests", im.tests, q.out));
    a.raw = true;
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
    const auto drift = indexer::doc_drift(indexer::load_doc_spans(*q.snap, s.root()), *q.snap);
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
        throw VerbFailure(Exit::usage, "no layers declared for " + s.root().string(),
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
        d.set(item, "from", d.string(at(from)));
        d.set(item, "from_symbol", d.string(from.name));
        d.set(item, "from_layer", d.string(v.from_layer));
        d.set(item, "to", d.string(at(to)));
        d.set(item, "to_symbol", d.string(to.name));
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
