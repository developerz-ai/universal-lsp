#include "mcp/tools/explore_blast.hpp"

#include "engine/index/callers.hpp"

#include <map>
#include <set>

namespace ulsp::mcp::detail {
namespace {

using indexer::IndexSnapshot;
using indexer::Row;

constexpr std::size_t caller_files_shown = 3;
constexpr std::size_t tests_shown = 3;
constexpr std::uint32_t test_hops = 3;
/// Unexplained uses looked for beside a "0 callers".
constexpr std::size_t unexplained_wanted = 20;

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
    bool in_tests = false;
};

Callers callers_of(const IndexSnapshot& snap, std::uint32_t node) {
    Callers out;
    std::map<std::uint32_t, bool> tests; // the files met, by index: what each path says
    for (const auto& e : indexer::uses_of(snap, node)) {
        if (!analysis::graph::is_call(e.kind) || e.node == node) {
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

/// `uses`: what was found of the name when nothing calls it.
std::string blast_line(const ToolEnv& env, Row row, const Callers& callers,
                       const indexer::NameUses& uses, bool& cut) {
    const IndexSnapshot& snap = *env.snap;
    const auto node = snap.row_node(row);
    const indexer::NodeView v = indexer::view(snap, node);
    std::string out = "- `" + v.name + "` (" + v.path + ":" + std::to_string(v.line) + ") — ";
    if (callers.nodes.empty()) {
        out += std::string("0 callers proven") + (callers.in_tests ? " outside tests" : "") +
               ", unexplained: " + render::unexplained(snap, uses, caller_files_shown);
    } else {
        out += std::to_string(callers.nodes.size()) +
               (callers.nodes.size() == 1 ? " caller in " : " callers in ") +
               backticked(callers.files, caller_files_shown);
        if (callers.uncertain != 0) {
            out += " (" + std::to_string(callers.uncertain) + " uncertain)";
        }
    }
    // Test discovery: a test that maybe calls this still names one to run.
    const auto tests =
        indexer::tests_reaching(snap, node, test_hops, [&] { return env.deadline.passed(); });
    cut = cut || tests.cut;
    out += tests.files.empty() ? "; no tests found within 3 caller hops"
                               : "; tests: " + backticked(tests.files, tests_shown);
    out += tests.cut ? " (the deadline stopped the search)" : "";
    return out + "  " + indexer::symbol_handle(snap, row) + "\n";
}

} // namespace

std::string blast_radius(const ToolEnv& env, const std::vector<Row>& rows, bool& cut) {
    const IndexSnapshot& snap = *env.snap;
    std::vector<Callers> callers;
    std::vector<std::uint32_t> uncalled;
    for (const Row r : rows) {
        callers.push_back(callers_of(snap, snap.row_node(r)));
        if (callers.back().nodes.empty()) {
            uncalled.push_back(snap.row_node(r));
        }
    }
    const auto uses = indexer::unexplained_uses(snap, uncalled, name_scan(env, unexplained_wanted));
    std::string out = "**Blast radius — what depends on these (update/verify before editing)**\n\n";
    const indexer::NameUses none;
    std::size_t zero = 0;
    for (std::size_t i = 0; i < rows.size(); ++i) {
        const bool called = !callers[i].nodes.empty();
        out += blast_line(env, rows[i], callers[i], called ? none : uses[zero], cut);
        zero += called ? 0U : 1U;
    }
    return out;
}

} // namespace ulsp::mcp::detail
