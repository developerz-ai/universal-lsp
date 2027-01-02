// Question verbs: search, symbol, relations, impact, cycles, check-layers, check-docs
// (`path` is in verbs_path.cpp, `affected` in verbs_affected.cpp).
// Each opens the index read-only, reconciles with the disk (answers carry
// the files pending since the last sync), asks engine/index/queries and
// prints through engine/render.
#include "cli/changed_input.hpp"
#include "cli/command_line.hpp"
#include "cli/verbs.hpp"
#include "engine/core/count.hpp"
#include "engine/core/thread_pool.hpp"
#include "engine/index/architecture.hpp"
#include "engine/index/doc_mentions.hpp"
#include "engine/index/history.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/test_evidence.hpp"
#include "engine/index/use_lines.hpp"
#include "engine/index/whole_sets.hpp"
#include "engine/mcp/tool_env.hpp"
#include "engine/render/answers.hpp"
#include "engine/render/choices.hpp"
#include "engine/render/uses.hpp"

#include <algorithm>
#include <functional>
#include <set>
#include <span>

namespace ulsp::cli {
namespace {

using indexer::IndexSnapshot;

struct Query {
    indexer::SnapshotPtr snap;
    render::JsonOut out;
};

Query over(Session& s, const indexer::WorkspaceIndex& index) {
    auto snap = index.snapshot();
    s.attach_index(*snap);
    return {std::move(snap), {s.doc(), s.data()}};
}

/// About the index as it was saved: a gate says no to one that is behind.
Query open(Session& s) {
    return over(s, s.open_for_query());
}

/// About the code as it is.
Query ask(Session& s) {
    return over(s, s.open_for_question(s.operands()));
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
            .threads = core::default_thread_count(),
            .expired = [deadline = mcp::Deadline(
                            s.env().clock, mcp::default_deadline)] { return deadline.passed(); },
            .indexed_words = true,
            .imports_told = true};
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
        if (const auto places = indexer::places_of(snap, symbols[i]); !places.empty()) {
            out += " and " + core::counted(places.size() - 1, "more place", "more places");
        }
    }
    if (symbols.size() > max_listed_symbols) {
        out += ", +" + std::to_string(symbols.size() - max_listed_symbols) + " more";
    }
    return out;
}

/// What a name that names nothing may have been meant to be: a line each for a person, the
/// same as `data.nearest`, and a command line for each of the first ones.
struct Nearest {
    VerbFailure::Details details;
    std::vector<std::string> next;
    std::string first; // its name; "" when nothing here is like it
};

/// `again(handle)`: the command line about that one.
Nearest nearest(const IndexSnapshot& snap, const std::string& spec,
                const std::function<std::string(const std::string&)>& again) {
    constexpr std::size_t offered = 3;
    const auto rows = indexer::nearest_symbols(snap, spec, max_listed_symbols);
    Nearest out;
    Symbols symbols;
    std::vector<std::pair<indexer::NodeView, std::string>> all; // the snapshot is gone by then
    for (const auto row : rows) {
        symbols.push_back({row});
        const auto handle = indexer::symbol_handle(snap, row);
        all.emplace_back(indexer::view(snap, snap.row_node(row)), handle);
        if (out.next.size() < offered) {
            out.next.push_back(again(handle));
        }
    }
    if (!all.empty()) {
        out.first = all.front().first.name;
        out.details.text =
            "Nearest names:\n" + render::candidates(snap, symbols, max_listed_symbols);
    }
    out.details.fill = [all = std::move(all)](rpc::MutDoc& doc, rpc::MutVal data) {
        const auto list = doc.array();
        for (const auto& [view, handle] : all) {
            doc.push(list, render::node_json(doc, view, handle));
        }
        doc.set(data, "nearest", list);
    };
    return out;
}

/// A failure prints no notes under it, so it says itself where it did not look.
VerbFailure no_symbol(const Session& s, const IndexSnapshot& snap, std::size_t at) {
    const std::string& spec = s.args().positional[at];
    std::string problem = "no symbol matches \"" + spec + "\"";
    for (const std::string& note : s.unseen()) {
        problem += "; " + note;
    }
    auto near = nearest(
        snap, spec, [&](const std::string& handle) { return asked_again(s.args(), at, handle); });
    if (near.first.empty()) {
        near.next = {as_command({"map", {}}, s.args())};
    }
    const std::string fix = near.first.empty()
                                ? "nothing here is spelled like it: `" + near.next.front() +
                                      "` shows the names that matter most"
                                : "did you mean `" + near.first + "`? " + near.next.front();
    return {Exit::verdict_false, std::move(problem), fix, std::move(near.next),
            std::move(near.details)};
}

/// What the second call needs is in the first one's answer: the handles, how much each is
/// used, and the command line.
VerbFailure several_symbols(const Session& s, const IndexSnapshot& snap, std::size_t at,
                            const Symbols& symbols) {
    std::vector<std::string> next;
    for (std::size_t i = 0; i < std::min(symbols.size(), max_listed_symbols); ++i) {
        next.push_back(asked_again(s.args(), at, indexer::symbol_handle(snap, symbols[i].front())));
    }
    return {Exit::usage,
            "\"" + s.args().positional[at] + "\" names " + std::to_string(symbols.size()) +
                " symbols, and this is about one",
            "ask again with its handle: " + next.front(),
            std::move(next),
            {render::candidates(snap, symbols, max_listed_symbols),
             // The snapshot is gone by then.
             [all = render::choices(snap, symbols)](rpc::MutDoc& doc, rpc::MutVal data) {
                 doc.set(data, "candidates", render::choices_json(doc, all));
             }}};
}

} // namespace

void set_read_as(Session& s, const IndexSnapshot& snap, std::string_view spec,
                 const std::vector<indexer::Row>& rows, std::string_view field) {
    if (!rows.empty() && indexer::other_side(snap, spec, rows.front())) {
        s.doc().set(s.data(), field, s.doc().string(indexer::method_notation(snap, rows.front())));
    }
}

indexer::Meant one_symbol(const Session& s, const IndexSnapshot& snap, std::size_t at) {
    const auto& spec = s.args().positional[at];
    auto meant = indexer::meant_symbol(snap, spec);
    if (meant.rows.empty()) {
        throw meant.others.empty() ? no_symbol(s, snap, at)
                                   : several_symbols(s, snap, at, meant.others);
    }
    return meant;
}

Answer verb_search(Session& s) {
    auto q = ask(s);
    const std::string query = join(s.args().positional);
    // Not the best --limit alone: an answer the limit cuts says out of how many.
    const auto hits = indexer::every_match(*q.snap, query);
    Answer a = from(render::search(*q.snap, query, hits, s.args().number("--limit"), q.out));
    if (hits.empty()) {
        auto near = nearest(*q.snap, query, [&](const std::string& handle) {
            return as_command({"symbol", {{"handle", render::quote(handle)}}}, s.args());
        });
        a.text += near.details.text;
        near.details.fill(s.doc(), s.data());
        a.next = std::move(near.next);
    }
    return a;
}

Answer verb_symbol(Session& s) {
    auto q = ask(s);
    const std::string spec = s.args().positional.front();
    const auto [rows, named, others] = indexer::meant_symbol(*q.snap, spec);
    if (rows.empty() && !others.empty()) {
        throw several_symbols(s, *q.snap, 0, others);
    }
    const std::vector shown(rows.begin(), rows.begin() + static_cast<std::ptrdiff_t>(named));
    const auto history = indexer::History::for_symbols(s.cache_dir(), *q.snap, shown);
    const std::size_t limit = s.args().number("--limit");
    // Once for a container, whatever files open it; for each overload.
    const auto places = indexer::places_of(*q.snap, rows);
    auto r = render::symbols(*q.snap, s.root(), spec, shown, limit, q.out, &history, places);
    const auto listed = indexer::nodes_of(
        *q.snap, places.empty() ? std::span(shown).first(std::min(limit, shown.size())) : places);
    const auto scan = name_scan(s);
    render::add_unexplained(
        r, *q.snap,
        places.empty()
            ? indexer::open_uses(*q.snap, listed, true, scan, indexer::beside_parses)
            : indexer::open_uses_of_one(*q.snap, listed, true, scan, indexer::beside_parses),
        q.out);
    r.text = render::other_side(*q.snap, spec, rows) +
             render::which_arity(*q.snap, spec, rows, render::About::all) +
             render::passed_over(*q.snap, spec, others) + r.text;
    set_read_as(s, *q.snap, spec, rows, "read_as");
    s.doc().set(s.data(), "passed_over", render::symbols_json(s.doc(), *q.snap, others));
    Answer a = from(r, rows.empty() ? Exit::verdict_false : Exit::ok);
    if (rows.empty()) {
        const auto miss = no_symbol(s, *q.snap, 0);
        a.next = miss.next();
        a.text += miss.fix() + "\n" + miss.details().text;
        miss.details().fill(s.doc(), s.data());
    }
    return a;
}

Answer verb_relations(Session& s) {
    auto q = ask(s);
    const auto [rows, named_rows, others] = one_symbol(s, *q.snap, 0);
    const auto places = indexer::places_of(*q.snap, rows);
    const auto nodes =
        indexer::nodes_of(*q.snap, places.empty() ? std::span(rows).first(1) : places);
    const auto scan = name_scan(s);
    const auto limit = s.args().number("--limit");
    const auto group = indexer::nodes_of(*q.snap, rows);
    auto rel = indexer::relations(*q.snap, nodes, s.args().has("--allow-heuristic"), group);
    if (places.empty()) { // of several, which one a line uses is not told
        indexer::tell_lines(*q.snap, rel, limit, scan, group);
    }
    auto r = render::relations(*q.snap, rel, limit, q.out, places);
    auto open = beside(s, indexer::open_uses_of_one(*q.snap, nodes, true, scan, scan.most_parsed));
    if (std::ranges::any_of(rel.incoming,
                            [](const auto& e) { return render::by_whole_set(e.edge); })) {
        // Guesses for one of them alone, and proven for them all: they are among the edges.
        std::erase_if(open, [](indexer::Unproven& each) {
            each.guesses.clear();
            return each.uses.nothing_told() && each.uses.complete;
        });
        r.text += std::string(render::whole_group_note);
    }
    render::add_unexplained(r, *q.snap, open, q.out);
    // Edges are one definition's, or those of every place of a container: the other overloads of
    // the name are named beside it.
    const auto& spec = s.args().positional.front();
    r.text = render::other_side(*q.snap, spec, rows) +
             render::which_arity(*q.snap, spec, rows, render::About::the_first) +
             render::passed_over(*q.snap, spec, others) + r.text +
             render::other_matches(*q.snap, spec, rows, places);
    s.doc().set(s.data(), "passed_over", render::symbols_json(s.doc(), *q.snap, others));
    set_read_as(s, *q.snap, spec, rows, "read_as");
    if (const auto names = indexer::arities(*q.snap, rows); names.size() > 1) {
        s.doc().set(s.data(), "read_as", s.doc().string(names.front()));
    }
    const auto overloads = s.doc().array();
    std::set<std::uint32_t> named;
    for (const auto node : nodes) {
        named.insert(q.snap->graph().canonical(node));
    }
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
    // What a diff deleted is in the index as it was saved.
    auto q = args.has("--diff") ? open(s) : ask(s);
    const auto depth = static_cast<std::uint32_t>(args.number("--depth"));
    const auto diff = args.value("--diff");
    const auto changed = diff ? read_diff(s, *q.snap, *diff) : indexer::DiffSeeds{};
    auto seeds = indexer::with_every_place(*q.snap, changed.nodes);
    // Every symbol a name may mean: too wide a blast radius is seen, a missed one is not.
    std::string several;
    for (std::size_t at = 0; at < args.positional.size(); ++at) {
        const auto& spec = args.positional[at];
        const auto symbols = indexer::named_symbols(*q.snap, spec);
        if (symbols.empty()) {
            throw no_symbol(s, *q.snap, at);
        }
        for (const auto& symbol : symbols) {
            several += render::other_side(*q.snap, spec, symbol) +
                       render::which_arity(*q.snap, spec, symbol, render::About::all);
            for (const auto row : indexer::whole_symbol(*q.snap, symbol)) {
                seeds.push_back(q.snap->graph().canonical(q.snap->row_node(row)));
            }
        }
        if (symbols.size() > 1) {
            several += names_several(*q.snap, spec, symbols) + "; this is the impact of them all\n";
        }
    }
    const auto im = indexer::impact(*q.snap, std::move(seeds), depth, args.has("--allow-heuristic"),
                                    nullptr, changed.gone.definitions);
    const auto scan = name_scan(s);
    const auto tests = indexer::test_evidence(*q.snap, im, scan);
    auto r = render::impact(*q.snap, im, tests, depth, args.number("--limit"), q.out);
    const auto zeroes =
        beside(s, indexer::unproven_zeroes(*q.snap, indexer::unproven_together(*q.snap, im.seeds),
                                           false, scan));
    render::add_unexplained(r, *q.snap, zeroes, q.out);
    const std::size_t unchecked = indexer::symbols_among(*q.snap, im.seeds) - zeroes.size();
    r.text += render::not_looked_for(unchecked, !zeroes.empty());
    s.doc().set(s.data(), "names_not_checked",
                s.doc().integer(static_cast<std::int64_t>(unchecked)));
    r.text += several + note_taken_whole(s, changed.taken_whole);
    note_gone(s, *q.snap, changed, r);
    const auto exit = note_unknown(s, changed.unknown);
    const auto cut = note_cut(s, changed.cut);
    if (cut.empty()) {
        return from(r, tests.over_limit.empty() ? exit : Exit::verdict_false);
    }
    r.text.insert(r.summary.size(), "; " + cut); // the text begins with it
    r.summary += "; " + cut;
    return from(r, Exit::verdict_false);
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
