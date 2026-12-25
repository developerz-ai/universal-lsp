#include "index/affected_doubts.hpp"

#include "analysis/index/beside_code.hpp"
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "index/entrypoints.hpp"
#include "index/program_starts.hpp"
#include "index/same_name.hpp"
#include "index/test_files.hpp"

#include <algorithm>
#include <map>
#include <ranges>
#include <set>
#include <tuple>

namespace ulsp::indexer {
namespace {

using analysis::graph::NodeKind;
using analysis::index::SymbolTable;
using Row = analysis::index::Row;

bool holds_value(NodeKind kind) {
    const auto def = analysis::graph::def_kind(kind);
    return def && analysis::extract::holds_value(*def);
}

std::vector<std::uint32_t> members_in(const IndexSnapshot& snap,
                                      std::span<const std::uint32_t> reached, std::uint32_t file) {
    std::vector<std::uint32_t> members;
    const auto& table = snap.symbols();
    for (const auto node : reached) {
        const NodeRef& ref = snap.graph().ref(node);
        if (ref.file != file || ref.row == kNoIndex) {
            continue;
        }
        const Row owner = member_of(snap, ref.row);
        const Row parent = owner != SymbolTable::kNoRow ? owner : table.parent[ref.row];
        if (parent != SymbolTable::kNoRow && (analysis::graph::names_type(table.kind[parent]) ||
                                              table.kind[ref.row] == NodeKind::method)) {
            members.push_back(node);
        }
    }
    return members;
}

/// Whether a place outside `file`, reached or not, may use a member of it.
bool leaves(const IndexSnapshot& snap, std::span<const std::uint32_t> reached, std::uint32_t file) {
    const auto members = members_in(snap, reached, file);
    const auto uses =
        unexplained_uses(snap, members, {.root = {}, .limit = 200, .indexed_words = true});
    return std::ranges::any_of(uses, [&](const NameUses& each) {
        return std::ranges::any_of(each.unexplained,
                                   [&](const NameUse& use) { return use.file != file; });
    });
}

/// By path, then line, as the CLI reports them.
void sort_doubts(const IndexSnapshot& snap, std::vector<Doubt>& doubts) {
    const auto& table = snap.symbols();
    std::ranges::sort(doubts, {}, [&](const Doubt& doubt) {
        const NodeRef& ref = snap.graph().ref(doubt.node);
        return std::tuple(ref.file, ref.row == kNoIndex ? 0U : table.start_line[ref.row] + 1,
                          doubt.kind, doubt.node);
    });
}

} // namespace

std::vector<Doubt> among_reached(const IndexSnapshot& snap, ProgramStarts&, const TestFiles& tests,
                                 std::span<const std::uint32_t> reached, std::size_t from,
                                 std::span<const std::uint32_t> guessed,
                                 const std::function<bool(std::uint32_t)>& doubted) {
    const auto& graph = snap.graph();
    std::vector<Doubt> out;
    std::set<std::uint32_t> files;
    for (const bool file_nodes : {false, true}) {
        for (const auto node : reached | std::views::drop(from)) {
            const NodeRef ref = graph.ref(node);
            const bool beside_tests = tests.by_path(ref.file);
            if ((ref.row == kNoIndex) != file_nodes || (file_nodes && files.contains(ref.file)) ||
                (beside_tests && tests.has(ref.file)) || !doubted(node)) {
                continue;
            }
            files.insert(ref.file);
            out.push_back({.node = node,
                           .kind = beside_tests ? DoubtKind::test_support : DoubtKind::entry_point,
                           .guessed = guessed[node]});
        }
    }
    sort_doubts(snap, out);
    return out;
}

bool started_outside(const IndexSnapshot& snap, ProgramStarts& starts, const TestFiles& tests,
                     std::uint32_t node, const std::vector<bool>& used) {
    const auto& graph = snap.graph();
    const NodeRef ref = graph.ref(node);
    const auto starts_at = [&] {
        return ref.row == kNoIndex ? starts.at_file(ref.file) : starts.at(ref.row);
    };
    if (starts_at()) {
        return true; // a test may run the program, whoever else calls its `main`
    }
    if (ref.row == kNoIndex || analysis::index::beside_code(snap.symbols(), ref.row)) {
        return false;
    }
    const auto& table = snap.symbols();
    const NodeKind kind = table.kind[ref.row];
    const Row owner = member_of(snap, ref.row);
    const Row parent = owner != SymbolTable::kNoRow ? owner : table.parent[ref.row];
    const bool type = analysis::graph::names_type(kind);
    if (used[node] || starts.loaded(ref.file) || kind == NodeKind::module ||
        (parent != SymbolTable::kNoRow && table.kind[parent] != NodeKind::module) ||
        (type && std::ranges::any_of(of_the_name(snap, ref.row),
                                     [&](std::uint32_t part) { return used[part]; }))) {
        return false; // who uses it, loads it or holds it was reached
    }
    const auto self = snap.row_node(ref.row);
    const bool in_test = tests.any(snap.row_file(ref.row), [&](std::uint32_t test) {
        if (test == kNoIndex || test == self) {
            return false;
        }
        const Row outer = graph.ref(self).row;
        for (Row row = graph.ref(test).row; row != kNoIndex; row = table.parent[row]) {
            if (row == outer) {
                return outer != kNoIndex;
            }
        }
        return false;
    });
    return (type || holds_value(kind) || starts.found_by_place(ref.row) ||
            starts.decorated(ref.row)) &&
           !in_test;
}

std::vector<Doubt> all_doubts(const IndexSnapshot& snap, ProgramStarts& starts,
                              const TestFiles& tests, std::span<const std::uint32_t> reached,
                              std::span<const std::uint32_t> changed, const std::vector<bool>& used,
                              const std::vector<bool>& left, std::span<const std::uint32_t> guessed,
                              const std::vector<Doubt>& unread_names) {
    auto out = among_reached(snap, starts, tests, reached, 0, guessed, [&](std::uint32_t node) {
        return started_outside(snap, starts, tests, node, used);
    });
    std::set<std::uint32_t> doubted;
    for (const Doubt& doubt : out) {
        doubted.insert(snap.graph().ref(doubt.node).file);
    }
    for (const auto node : changed) {
        const auto file = node == kNoIndex ? kNoIndex : snap.graph().ref(node).file;
        if (file == kNoIndex || doubted.contains(file) || left[file] || tests.has(file) ||
            analysis::index::is_document(snap.files()[file]->language()) ||
            leaves(snap, reached, file)) {
            continue;
        }
        doubted.insert(file);
        out.push_back({snap.file_node(file),
                       tests.by_path(file) ? DoubtKind::test_support : DoubtKind::unused_file});
    }
    out.insert(out.end(), unread_names.begin(), unread_names.end());
    sort_doubts(snap, out);
    return out;
}

} // namespace ulsp::indexer
