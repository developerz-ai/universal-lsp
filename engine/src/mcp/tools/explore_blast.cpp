#include "mcp/tools/explore_blast.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/test_evidence.hpp"
#include "engine/render/tests.hpp"

#include <map>
#include <set>

namespace ulsp::mcp::detail {
namespace {

using indexer::IndexSnapshot;
using indexer::Row;

constexpr std::size_t caller_files_shown = 3;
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

/// Who calls a symbol, tests apart: those are the `tests:` part of its line.
struct Callers {
    std::set<std::uint32_t> nodes;
    std::vector<std::string> files; // in the order they were met
    std::size_t uncertain = 0;
    std::size_t others = 0; // guessed uses that are no calls
    bool in_tests = false;
};

Callers callers_of(const IndexSnapshot& snap, std::uint32_t node) {
    Callers out;
    std::map<std::uint32_t, bool> tests; // the files met, by index: what each path says
    for (const auto& e : indexer::uses_of(snap, node)) {
        if (!analysis::graph::is_call(e.kind) || e.node == node) {
            out.others += indexer::guesses_other_use(e) && e.node != node ? 1U : 0U;
            continue;
        }
        const auto file = snap.graph().ref(e.node).file;
        const std::string& path = snap.files()[file]->path;
        const auto [test, first] = tests.try_emplace(file, false);
        if (first) {
            test->second = is_test_path(path);
            if (!test->second) {
                out.files.push_back(path);
            }
        }
        if (test->second) {
            out.in_tests = true;
            continue;
        }
        if (out.nodes.insert(e.node).second && !render::provenance(e).empty()) {
            ++out.uncertain;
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
std::string blast_line(const IndexSnapshot& snap, Row row, const Callers& callers,
                       const indexer::NameUses& uses, const indexer::TestEvidence& tests,
                       std::size_t tests_listed) {
    const auto node = snap.row_node(row);
    const indexer::NodeView v = indexer::view(snap, node);
    std::string out = "- `" + v.name + "` (" + v.path + ":" + std::to_string(v.line) + ") — ";
    if (callers.nodes.empty()) {
        out += std::string("0 callers proven") + (callers.in_tests ? " outside tests" : "") +
               (callers.others == 0 ? "" : ", " + render::uncertain_others(callers.others)) +
               ", unexplained: " + render::unexplained(snap, uses, caller_files_shown);
    } else {
        out += std::to_string(callers.nodes.size()) +
               (callers.nodes.size() == 1 ? " caller in " : " callers in ") +
               backticked(callers.files, caller_files_shown);
        if (callers.uncertain != 0) {
            const auto why = render::guessed_through(snap, uses);
            out += " (" + std::to_string(callers.uncertain) + " uncertain" +
                   (why.empty() ? "" : "; ") + why + ")";
        }
        if (!uses.none() || !uses.complete) { // one caller proven says nothing of the others
            out += "; unexplained: " + render::unexplained(snap, uses, caller_files_shown);
        }
    }
    return out + "; " + tests_part(snap, tests, tests_listed) + "  " +
           indexer::symbol_handle(snap, row) + "\n";
}

} // namespace

std::string blast_radius(const ToolEnv& env, const std::vector<Row>& rows, bool& cut) {
    const IndexSnapshot& snap = *env.snap;
    std::vector<Callers> callers;
    std::vector<std::uint32_t> nodes;
    for (const Row r : rows) {
        nodes.push_back(snap.row_node(r));
        callers.push_back(callers_of(snap, snap.row_node(r)));
    }
    auto scan = name_scan(env, unexplained_wanted);
    scan.most_parsed = indexer::named_parses;
    // One pass, and one budget, for all of them.
    auto uses = indexer::unexplained_uses(snap, nodes, scan);
    const auto tests = indexer::test_evidence(snap, nodes, test_hops, scan);
    std::string out = "**Blast radius — what depends on these (update/verify before editing)**\n\n";
    for (std::size_t i = 0; i < rows.size(); ++i) {
        indexer::drop_guessed(snap, nodes[i], uses[i]);
        if (!callers[i].nodes.empty()) {
            indexer::drop_explained(snap, nodes[i], uses[i].aliases);
        }
        out += blast_line(snap, rows[i], callers[i], uses[i], tests[i],
                          rows.size() == 1 ? tests_shown_alone : tests_shown);
        cut = cut || tests[i].cut;
    }
    return out;
}

} // namespace ulsp::mcp::detail
