// Which of the symbols a name has a question is about.
#include "analysis/index/beside_code.hpp"
#include "engine/index/queries.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::index::SymbolTable;
namespace symbol_flags = analysis::index::symbol_flags;

/// Whether `row` stands in a module that has a test of its own: a helper in Rust's `mod
/// tests`, whose file is the program's. A class is no such place: `Client.test_connection` may
/// be named like a test and be none.
bool in_test_module(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    const auto file = snap.row_file(row);
    const auto& record = *snap.files()[file];
    if (record.is_config()) {
        return false;
    }
    const auto& tests = record.extracted->surface().tests.def;
    const auto rows = snap.rows_of_file(file);
    const auto holds_a_test = [&](Row module) {
        return std::ranges::any_of(tests, [&](std::uint32_t def) {
            return def != analysis::extract::kNone && t.parent[rows[def]] == module;
        });
    };
    for (Row at = row; at != SymbolTable::kNoRow; at = t.parent[at]) {
        if (t.kind[at] == analysis::graph::NodeKind::module && holds_a_test(at)) {
            return true;
        }
    }
    return false;
}

/// Beside the program: a test, what helps one, a heading, a key of a data file.
bool aside(const IndexSnapshot& snap, const std::vector<Row>& symbol) {
    const auto& t = snap.symbols();
    return std::ranges::all_of(symbol, [&](Row r) {
        return (t.flags[r] & symbol_flags::test) != 0 || analysis::index::beside_code(t, r) ||
               in_test_module(snap, r);
    });
}

} // namespace

Meant meant_symbol(const IndexSnapshot& snap, std::string_view spec) {
    auto symbols = named_symbols(snap, spec);
    Meant out;
    const auto take = [&](std::vector<Row> symbol) {
        out.named = symbol.size();
        out.rows = whole_symbol(snap, std::move(symbol));
    };
    if (symbols.size() == 1) {
        take(std::move(symbols.front()));
        return out;
    }
    const auto beside = std::ranges::stable_partition(
        symbols, [&](const std::vector<Row>& symbol) { return !aside(snap, symbol); });
    const auto& t = snap.symbols();
    if (!spec.starts_with('#') && symbols.size() - beside.size() == 1 &&
        (t.flags[symbols.front().front()] & symbol_flags::vendored) == 0) {
        take(std::move(symbols.front()));
        symbols.erase(symbols.begin());
    }
    out.others = std::move(symbols);
    return out;
}

} // namespace ulsp::indexer
