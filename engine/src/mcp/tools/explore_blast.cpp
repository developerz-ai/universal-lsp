#include "mcp/tools/explore_blast.hpp"

#include "engine/core/count.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"
#include "engine/index/test_evidence.hpp"
#include "engine/render/tests.hpp"

#include <map>
#include <set>
#include <string_view>

namespace ulsp::mcp::detail {
namespace {

using analysis::graph::EdgeKind;
using indexer::IndexSnapshot;
using indexer::Row;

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

UsersOfOne users_of(const IndexSnapshot& snap, std::uint32_t node) {
    UsersOfOne out;
    out.type = analysis::graph::names_type(snap.symbols().kind[snap.graph().ref(node).row]);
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
    for (const auto& e : indexer::uses_of(snap, node)) {
        if (e.node == node) {
            continue;
        }
        if (analysis::graph::is_call(e.kind)) {
            out.uncertain += add(out.callers, e) && !render::provenance(e).empty() ? 1U : 0U;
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
///   tests unknown: no proven call leads to one, and none writes the name
///   tests unknown: no proven call leads to one; not read: 12 test files that may write the name
std::string tests_part(const IndexSnapshot& snap, const indexer::TestEvidence& tests,
                       std::size_t shown) {
    const auto known = tests.known();
    if (known == indexer::TestsKnown::none_indexed) {
        return "no test file in the index";
    }
    const std::string cut = tests.complete() ? "" : render::tests_open(tests);
    if (known == indexer::TestsKnown::unknown) {
        const std::string near = "no proven call leads to one";
        return "tests unknown: " + (tests.cut     ? cut
                                    : cut.empty() ? near + ", and none writes the name"
                                                  : near + "; " + cut);
    }
    std::string out =
        "tests: " + (tests.proven.empty() ? "none proven" : backticked(tests.proven, shown));
    if (!tests.possible.empty()) {
        std::vector<std::string> places;
        places.reserve(tests.possible.size());
        for (const auto& test : tests.possible) {
            places.push_back(render::possible_test(snap, test));
        }
        out += (tests.proven.empty() ? ", " : ", +") + std::to_string(places.size()) +
               " possible: " + backticked(places, shown);
    }
    return out + (cut.empty() ? "" : " (" + cut + ")");
}

/// `uses`: what was found of the name where no edge says why.
std::string blast_line(const IndexSnapshot& snap, Row row, const UsersOfOne& users,
                       const indexer::NameUses& uses, const indexer::TestEvidence& tests,
                       std::size_t tests_listed) {
    const auto node = snap.row_node(row);
    const indexer::NodeView v = indexer::view(snap, node);
    std::string out = "- `" + v.name + "` (" + v.path + ":" + std::to_string(v.line) + ") — ";
    if (!users.proven()) {
        const std::size_t others = users.others.nodes.size();
        out += std::string(users.type ? "0 references" : "0 callers") + " proven" +
               (users.in_tests ? " outside tests" : "") +
               (others == 0 ? "" : ", " + core::counted(others, "other use")) +
               (users.guessed_others == 0 ? ""
                                          : ", " + render::uncertain_others(users.guessed_others)) +
               ", unexplained: " + render::unexplained(snap, uses, user_files_shown);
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
        if (!uses.unnamed() || !uses.complete || uses.through != uses.through_guessed ||
            uses.overrides_unseen) {
            out += "; unexplained: " + render::unexplained(snap, uses, user_files_shown);
        }
    }
    return out + "; " + tests_part(snap, tests, tests_listed) + "  " +
           indexer::symbol_handle(snap, row) + "\n";
}

} // namespace

std::string blast_radius(const ToolEnv& env, const std::vector<Row>& rows, bool& cut) {
    const IndexSnapshot& snap = *env.snap;
    std::vector<UsersOfOne> users;
    std::vector<std::uint32_t> nodes;
    for (const Row r : rows) {
        nodes.push_back(snap.row_node(r));
        users.push_back(users_of(snap, snap.row_node(r)));
    }
    auto scan = name_scan(env, unexplained_wanted);
    scan.most_parsed = indexer::named_parses;
    // One pass, and one budget, for all of them.
    auto uses = indexer::unexplained_uses(snap, nodes, scan);
    const auto tests = indexer::test_evidence(snap, nodes, test_hops, scan);
    std::string out = "**Blast radius — what depends on these (update/verify before editing)**\n\n";
    for (std::size_t i = 0; i < rows.size(); ++i) {
        indexer::drop_guessed(snap, nodes[i], uses[i]);
        if (users[i].proven()) {
            indexer::drop_explained(snap, nodes[i], uses[i].aliases);
        }
        out += blast_line(snap, rows[i], users[i], uses[i], tests[i],
                          rows.size() == 1 ? tests_shown_alone : tests_shown);
        cut = cut || tests[i].cut;
    }
    return out;
}

} // namespace ulsp::mcp::detail
