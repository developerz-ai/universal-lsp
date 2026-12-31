// What an answer says beside what the edges prove: which symbols a zero would be claimed of,
// their guessed edges, and what else the code may do with any of them, no place in both. It asks
// one scan (unexplained_uses), so every answer and every write has the same verdict on a use.
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "index/name_syntax.hpp"
#include "index/reopened.hpp"

#include <algorithm>
#include <iterator>
#include <numeric>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace ulsp::indexer {

namespace {

/// Of several, uses_of() leaves out what one of them says of another.
bool itself(SymbolNodes symbol, std::uint32_t node) {
    return symbol.size() == 1 && symbol.front() == node;
}

} // namespace

ProvenUses proven_uses(const IndexSnapshot& snap, SymbolNodes symbol) {
    ProvenUses out;
    for (const QueryEdge& e : uses_of(snap, symbol)) {
        if (is_dependency(e.kind) && certain(e) && !itself(symbol, e.node)) {
            ++(analysis::graph::is_call(e.kind) ? out.calls : out.others);
        }
    }
    return out;
}

ProvenUses proven_uses(const IndexSnapshot& snap, std::uint32_t node) {
    return proven_uses(snap, SymbolNodes(&node, 1));
}

bool guesses_other_use(const QueryEdge& e) noexcept {
    return is_dependency(e.kind) && !analysis::graph::is_call(e.kind) &&
           e.kind != analysis::graph::EdgeKind::tests && !certain(e);
}

namespace {

/// Whether an answer tells of the guess `e`: of every one where nothing is proven, else of a call.
bool told_as_guess(const ProvenUses& proven, const QueryEdge& e) {
    return !certain(e) &&
           (proven.none() ? is_dependency(e.kind) : analysis::graph::is_call(e.kind));
}

} // namespace

std::vector<QueryEdge> guessed_uses(const IndexSnapshot& snap, SymbolNodes symbol) {
    const ProvenUses proven = proven_uses(snap, symbol);
    if (proven.calls != 0) {
        return {};
    }
    auto out = uses_of(snap, symbol);
    std::erase_if(out, [&](const QueryEdge& e) {
        return !told_as_guess(proven, e) || itself(symbol, e.node);
    });
    // The likeliest first, for a list may be cut: one of two before one of thirty, and the code
    // before its tests. Files are in the order of their paths.
    const auto& t = snap.symbols();
    std::ranges::stable_sort(out, {}, [&](const QueryEdge& e) {
        const NodeRef& ref = snap.graph().ref(e.node);
        const bool row = ref.row != kNoIndex;
        const bool test = row && (t.flags[ref.row] & analysis::index::symbol_flags::test) != 0;
        return std::tuple(e.candidates, test, ref.file, row ? t.start_line[ref.row] + 1U : 0U);
    });
    return out;
}

std::vector<QueryEdge> guessed_uses(const IndexSnapshot& snap, std::uint32_t node) {
    return guessed_uses(snap, SymbolNodes(&node, 1));
}

namespace {

/// A file is imported, not named.
bool named(const IndexSnapshot& snap, SymbolNodes symbol) {
    return snap.graph().ref(symbol.front()).row != kNoIndex;
}

bool claims_zero(const IndexSnapshot& snap, SymbolNodes symbol, bool calls_only) {
    const ProvenUses proven = proven_uses(snap, symbol);
    return calls_only ? proven.calls == 0 : proven.none();
}

/// Whether `use` is the name in a definition or a declaration of `node`.
bool defined_at(const IndexSnapshot& snap, std::uint32_t node, const NameUse& use) {
    return std::ranges::any_of(snap.graph().entity(node), [&](std::uint32_t part) {
        const NodeRef& ref = snap.graph().ref(part);
        if (ref.file != use.file) {
            return false;
        }
        const auto& defs = snap.files()[ref.file]->extracted->surface().defs;
        const auto name = defs.name_range[snap.row_def(ref.row)].bytes;
        return name.begin <= use.begin && use.begin < name.end;
    });
}

} // namespace

void drop_guessed(const IndexSnapshot& snap, SymbolNodes symbol, NameUses& uses) {
    if (!named(snap, symbol)) {
        return;
    }
    const auto& g = snap.graph();
    std::set<std::uint32_t> open;
    for (const NameUse& use : uses.unexplained) {
        open.insert(use.file);
    }
    const auto name = snap.symbols().name(g.ref(symbol.front()).row);
    const ProvenUses proven = proven_uses(snap, symbol);
    std::set<std::uint32_t> told;       // who uses it, proven or a guess
    std::vector<std::uint32_t> guesses; // of those, in a file with an open place
    for (const QueryEdge& e : uses_of(snap, symbol)) {
        const bool guess = told_as_guess(proven, e);
        if (itself(symbol, e.node) || !is_dependency(e.kind) || (!guess && !certain(e))) {
            continue;
        }
        told.insert(e.node);
        uses.guessed = uses.guessed || guess;
        if (guess && open.contains(g.ref(e.node).file)) {
            guesses.push_back(e.node);
        }
    }
    std::vector<ReferenceSite> sites;
    sites_in_sources(snap, guesses, name, false, sites);
    std::erase_if(uses.unexplained, [&](const NameUse& use) {
        return std::ranges::any_of(sites, [&](const ReferenceSite& site) {
            return site.file == use.file && site.begin <= use.begin && use.begin < site.end;
        });
    });
    std::set<std::uint32_t> left;
    for (const auto base : uses.overridden) {
        for (const QueryEdge& e : g.entity_in(base)) {
            if (is_dependency(e.kind) && g.canonical(e.node) != g.canonical(symbol.front()) &&
                !told.contains(e.node)) {
                left.insert(e.node);
            }
        }
    }
    uses.through_guessed = uses.through - left.size();
    if (uses.through != 0) { // its users are told with where it stands: that place is explained
        std::erase_if(uses.unexplained, [&](const NameUse& use) {
            return std::ranges::any_of(
                uses.overridden, [&](std::uint32_t base) { return defined_at(snap, base, use); });
        });
    }
}

void drop_guessed(const IndexSnapshot& snap, std::uint32_t node, NameUses& uses) {
    drop_guessed(snap, SymbolNodes(&node, 1), uses);
}

void drop_explained(const IndexSnapshot& snap, SymbolNodes symbol, std::vector<NameUse>& aliases) {
    if (aliases.empty()) {
        return;
    }
    const auto name = snap.symbols().name(snap.graph().ref(symbol.front()).row);
    std::set<std::uint32_t> from;
    for (const QueryEdge& e : uses_of(snap, symbol)) {
        if (is_dependency(e.kind) && certain(e)) {
            from.insert(snap.graph().ref(e.node).file);
        }
    }
    std::erase_if(aliases, [&](const NameUse& use) {
        return from.contains(use.file) && has_word(use.code, name);
    });
}

void drop_explained(const IndexSnapshot& snap, std::uint32_t node, std::vector<NameUse>& aliases) {
    drop_explained(snap, SymbolNodes(&node, 1), aliases);
}

namespace {

/// Each node a symbol of its own.
std::vector<SymbolNodes> singly(std::span<const std::uint32_t> nodes) {
    std::vector<SymbolNodes> out;
    out.reserve(nodes.size());
    for (const auto& node : nodes) {
        out.emplace_back(&node, 1);
    }
    return out;
}

/// unexplained_uses() of each. A scan knows the other places of a symbol by itself
/// (symbol_parts.hpp), so the first is asked for them all.
std::vector<NameUses> scanned(const IndexSnapshot& snap, const std::vector<SymbolNodes>& symbols,
                              const NameScan& scan) {
    std::vector<std::uint32_t> first;
    first.reserve(symbols.size());
    std::ranges::transform(symbols, std::back_inserter(first),
                           [](SymbolNodes symbol) { return symbol.front(); });
    return unexplained_uses(snap, first, scan);
}

std::vector<Unproven> zeroes_of(const IndexSnapshot& snap, const std::vector<SymbolNodes>& symbols,
                                bool calls_only, const NameScan& scan) {
    std::vector<SymbolNodes> zero;
    std::ranges::copy_if(symbols, std::back_inserter(zero), [&](SymbolNodes symbol) {
        return named(snap, symbol) && claims_zero(snap, symbol, calls_only);
    });
    auto uses = scanned(snap, zero, scan);
    std::vector<Unproven> out;
    out.reserve(zero.size());
    for (std::size_t i = 0; i < zero.size(); ++i) {
        drop_guessed(snap, zero[i], uses[i]);
        out.push_back({zero[i].front(), std::move(uses[i]), guessed_uses(snap, zero[i])});
    }
    return out;
}

std::vector<Unproven> open_of(const IndexSnapshot& snap, const std::vector<SymbolNodes>& symbols,
                              bool calls_only, const NameScan& scan, std::size_t proven_parses) {
    auto out = zeroes_of(snap, symbols, calls_only, scan);
    std::vector<SymbolNodes> proven;
    std::ranges::copy_if(symbols, std::back_inserter(proven), [&](SymbolNodes symbol) {
        return named(snap, symbol) && !claims_zero(snap, symbol, calls_only);
    });
    NameScan beside = scan;
    beside.most_parsed = std::min(scan.most_parsed, proven_parses);
    auto uses = scanned(snap, proven, beside);
    for (std::size_t i = 0; i < proven.size(); ++i) {
        drop_guessed(snap, proven[i], uses[i]);
        drop_explained(snap, proven[i], uses[i].aliases);
        if (!uses[i].nothing_told() || !uses[i].complete) {
            out.push_back({proven[i].front(), std::move(uses[i])});
        }
    }
    std::ranges::stable_sort(out, {}, [&](const Unproven& each) {
        return std::ranges::find(symbols, each.node, &SymbolNodes::front) - symbols.begin();
    });
    return out;
}

} // namespace

std::vector<std::vector<std::uint32_t>> by_symbol(const IndexSnapshot& snap,
                                                  std::span<const std::uint32_t> nodes) {
    std::vector<Row> rows;
    std::vector<std::size_t> at; // in `nodes`, of each row
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        if (const auto row = snap.graph().ref(nodes[i]).row; row != kNoIndex) {
            rows.push_back(row);
            at.push_back(i);
        }
    }
    std::vector<std::size_t> first(nodes.size()); // of its symbol
    std::iota(first.begin(), first.end(), std::size_t{0});
    for (const auto& places : reopened(snap, rows)) {
        for (const std::size_t place : places) {
            first[at[place]] = at[std::ranges::min(places)];
        }
    }
    std::vector<std::vector<std::uint32_t>> out(nodes.size());
    for (std::size_t i = 0; i < nodes.size(); ++i) {
        out[first[i]].push_back(nodes[i]);
    }
    std::erase_if(out, [](const auto& symbol) { return symbol.empty(); });
    return out;
}

std::vector<Unproven> unproven_zeroes(const IndexSnapshot& snap,
                                      std::span<const std::uint32_t> nodes, bool calls_only,
                                      const NameScan& scan) {
    const auto symbols = by_symbol(snap, nodes);
    return zeroes_of(snap, {symbols.begin(), symbols.end()}, calls_only, scan);
}

std::size_t symbols_among(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes) {
    return static_cast<std::size_t>(
        std::ranges::count_if(by_symbol(snap, nodes), [&](const auto& symbol) {
            return snap.graph().ref(symbol.front()).row != kNoIndex;
        }));
}

std::vector<Unproven> open_uses(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                                bool calls_only, const NameScan& scan, std::size_t proven_parses) {
    return open_of(snap, singly(nodes), calls_only, scan, proven_parses);
}

std::vector<Unproven> open_uses_of_one(const IndexSnapshot& snap, SymbolNodes symbol,
                                       bool calls_only, const NameScan& scan,
                                       std::size_t proven_parses) {
    return open_of(snap, {symbol}, calls_only, scan, proven_parses);
}

} // namespace ulsp::indexer
