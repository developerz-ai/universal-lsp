#include "mcp/tools/explore_blast.hpp"

#include "engine/core/count.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/test_evidence.hpp"
#include "engine/render/tests.hpp"
#include "mcp/tools/explore_source.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>

namespace ulsp::mcp::detail {
namespace {

using analysis::graph::EdgeKind;
using indexer::IndexSnapshot;
using indexer::Row;

constexpr std::size_t symbols_shown = 8;
constexpr std::size_t user_files_shown = 3;
constexpr std::size_t tests_shown = 3;
/// Of the one symbol an answer is about.
constexpr std::size_t tests_shown_alone = 20;
/// Over guesses; over proven edges they are looked for to the end.
constexpr std::uint32_t test_hops = 3;
/// Unexplained uses looked for of each symbol.
constexpr std::size_t unexplained_wanted = 4;

std::string backticked(const std::vector<std::string>& items, std::size_t shown) {
    std::string out;
    for (std::size_t i = 0; i < items.size() && i < shown; ++i) {
        out += (i == 0 ? "`" : ", `") + items[i] + "`";
    }
    if (items.size() > shown) {
        out += " +" + std::to_string(items.size() - shown) + " more";
    }
    return out;
}

/// Some of who uses a symbol, but its tests: those are the `tests:` part of its line.
struct Users {
    std::set<std::uint32_t> nodes;
    std::set<std::uint32_t> met;    // files, by index
    std::vector<std::string> files; // their paths, in the order they were met

    /// `3 callers in `pkg/a.py`, `pkg/b.py``: what a reader of the line looks for.
    std::string told(std::string_view noun) const {
        return core::counted(nodes.size(), noun) + " in " + backticked(files, user_files_shown);
    }
};

struct UsersOfOne {
    Users callers;
    std::size_t uncertain = 0; // of the callers
    /// Who uses it for certain and does not call it. Of a type they are told as references: an
    /// enum has no callers, however much code names it.
    Users others;
    std::size_t guessed_others = 0;
    bool type = false;
    bool in_tests = false;

    bool proven() const { return !callers.nodes.empty() || (type && !others.nodes.empty()); }
};

UsersOfOne users_of(const IndexSnapshot& snap, const RankedOne& symbol) {
    UsersOfOne out;
    out.type = analysis::graph::names_type(snap.symbols().kind[symbol.row]);
    std::map<std::uint32_t, bool> tests; // the files met, by index: what each path says
    const auto add = [&](Users& users, const indexer::QueryEdge& e) {
        const auto file = snap.graph().ref(e.node).file;
        const std::string& path = snap.files()[file]->path;
        const auto [test, first] = tests.try_emplace(file, false);
        test->second = first ? is_test_path(path) : test->second;
        if (test->second) {
            out.in_tests = true;
            return false;
        }
        if (users.met.insert(file).second) {
            users.files.push_back(path);
        }
        return users.nodes.insert(e.node).second;
    };
    std::vector<indexer::QueryEdge> others;
    for (const auto& e : indexer::uses_of(snap, symbol.nodes)) {
        if (symbol.nodes.size() == 1 && e.node == symbol.nodes.front()) {
            continue; // of several, uses_of() has left them out
        }
        if (analysis::graph::is_call(e.kind)) {
            const bool doubt = !render::provenance(e).empty() && !render::by_whole_set(e);
            out.uncertain += add(out.callers, e) && doubt ? 1U : 0U;
        } else if (indexer::guesses_other_use(e)) {
            ++out.guessed_others;
        } else if (indexer::is_dependency(e.kind) && e.kind != EdgeKind::imports &&
                   e.kind != EdgeKind::exports && e.kind != EdgeKind::tests) {
            others.push_back(e);
        }
    }
    for (const auto& e : others) {
        if (!out.callers.nodes.contains(e.node)) {
            add(out.others, e);
        }
    }
    return out;
}

/// The tests it has, and those that may be: the last part of its line, so that a reader of the
/// callers stops before it.
///
///   tests: `test/desk_test.rb`, +1 possible: `test/line_test.rb:22, 58, 96`
///   tests: none proven, 1 possible: `test/line_test.rb:22, 58, 96`
///   tests unknown: no proven call leads to one, and none in the index writes the name
///   tests unknown: no proven call leads to one; not read: 12 test files that may write the name
///   tests: as above
std::string tests_part(const IndexSnapshot& snap, const indexer::TestEvidence& tests,
                       std::size_t shown, AsAbove& said) {
    const auto known = tests.known();
    const std::string cut = tests.complete() ? "" : render::tests_open(tests);
    if (known == indexer::TestsKnown::none_indexed) {
        return cut.empty() ? "no test file in the index" : "no test file in the index; " + cut;
    }
    if (known == indexer::TestsKnown::unknown) {
        const std::string near = "no proven call leads to one";
        return "tests unknown: " + said(tests.cut ? cut
                                        : cut.empty()
                                            ? near + ", and none in the index writes the name"
                                            : near + "; " + cut);
    }
    std::string out = tests.proven.empty() ? "none proven" : backticked(tests.proven, shown);
    if (!tests.possible.empty()) {
        std::vector<std::string> places;
        places.reserve(tests.possible.size());
        for (const auto& test : tests.possible) {
            places.push_back(render::possible_test(snap, test) +
                             (test.clue == indexer::TestClue::bounded_prefix
                                  ? " (too large to be indexed)"
                                  : ""));
        }
        out += (tests.proven.empty() ? ", " : ", +") + std::to_string(places.size()) +
               " possible: " + backticked(places, shown);
    }
    return "tests: " + said(out + (cut.empty() ? "" : " (" + cut + ")"));
}

/// What the lines before this one said.
struct SaidAbove {
    AsAbove unexplained;
    AsAbove tests;
};

/// `uses`: what was found of the name where no edge says why.
std::string blast_line(const IndexSnapshot& snap, Row row, const UsersOfOne& users,
                       const indexer::NameUses& uses, const indexer::TestEvidence& tests,
                       std::size_t tests_listed, SaidAbove& said) {
    const auto node = snap.row_node(row);
    const indexer::NodeView v = indexer::view(snap, node);
    std::string out = "- `" + v.name + "` (" + v.path + ":" + std::to_string(v.line) + ") — ";
    if (!users.proven()) {
        const std::size_t others = users.others.nodes.size();
        out +=
            std::string(users.type ? "0 references" : "0 callers") + " proven" +
            (users.in_tests ? " outside tests" : "") +
            (others == 0 ? "" : ", " + core::counted(others, "other use")) +
            (users.guessed_others == 0 ? ""
                                       : ", " + render::uncertain_others(users.guessed_others)) +
            ", unexplained: " + said.unexplained(render::unexplained(snap, uses, user_files_shown));
    } else {
        // The callers first: that is where dz reads the files that use it.
        const bool called = !users.callers.nodes.empty();
        out += called ? users.callers.told("caller") : "";
        if (users.uncertain != 0) {
            const auto why = render::guessed_through(snap, uses);
            out += " (" + std::to_string(users.uncertain) + " uncertain" +
                   (why.empty() ? "" : "; ") + why + ")";
        }
        if (users.type && !users.others.nodes.empty()) {
            out += (called ? ", " : "") + users.others.told("reference");
        }
        // One proven says nothing of the others. An import that takes it is one more of those.
        if (!uses.unnamed() || !uses.passed_over.empty() || !uses.complete ||
            uses.through != uses.through_guessed || uses.overrides_unseen || uses.implicit) {
            out += "; unexplained: " +
                   said.unexplained(render::unexplained(snap, uses, user_files_shown));
        }
    }
    return out + "; " + tests_part(snap, tests, tests_listed, said.tests) + "  " +
           indexer::symbol_handle(snap, row) + "\n";
}

/// The tests of each: of those that are one definition with one walk, and of a container's places
/// together what `impact` says of them.
std::vector<indexer::TestEvidence> tests_of(const IndexSnapshot& snap,
                                            const std::vector<RankedOne>& symbols,
                                            const indexer::NameScan& scan) {
    std::vector<std::uint32_t> alone;
    for (const auto& symbol : symbols) {
        if (symbol.nodes.size() == 1) {
            alone.push_back(symbol.nodes.front());
        }
    }
    auto each = indexer::test_evidence(snap, alone, test_hops, scan);
    std::vector<indexer::TestEvidence> out;
    out.reserve(symbols.size());
    std::size_t next = 0;
    for (const auto& symbol : symbols) {
        out.push_back(symbol.nodes.size() == 1
                          ? std::move(each[next++])
                          : indexer::test_evidence(
                                snap,
                                indexer::impact(snap, symbol.nodes, test_hops, true, scan.expired),
                                scan));
    }
    return out;
}

} // namespace

std::string blast_radius(const ToolEnv& env, const std::vector<Row>& rows, std::atomic<bool>& cut) {
    const IndexSnapshot& snap = *env.snap;
    auto symbols = symbols_of(snap, rows);
    symbols.resize(std::min(symbols.size(), symbols_shown));
    std::vector<UsersOfOne> users;
    std::vector<std::uint32_t> nodes; // the first of each: a scan knows the other places
    for (const auto& symbol : symbols) {
        nodes.push_back(symbol.nodes.front());
        users.push_back(users_of(snap, symbol));
    }
    auto scan = name_scan_step(env, unexplained_wanted, cut);
    scan.most_parsed = indexer::named_parses;
    // One pass, and one budget, for all of them.
    auto uses = indexer::unexplained_uses(snap, nodes, scan);
    const auto tests = tests_of(snap, symbols, scan);
    std::string out = "**Blast radius — what depends on these (update/verify before editing)**\n\n";
    SaidAbove said;
    for (std::size_t i = 0; i < symbols.size(); ++i) {
        indexer::drop_guessed(snap, symbols[i].nodes, uses[i]);
        if (users[i].proven()) {
            indexer::drop_explained(snap, symbols[i].nodes, uses[i].aliases);
        }
        out += blast_line(snap, symbols[i].row, users[i], uses[i], tests[i],
                          symbols.size() == 1 ? tests_shown_alone : tests_shown, said);
    }
    return out;
}

} // namespace ulsp::mcp::detail
