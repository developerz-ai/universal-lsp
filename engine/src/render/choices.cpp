#include "engine/render/choices.hpp"

#include "analysis/index/beside_code.hpp"
#include "engine/render/answers.hpp"

#include <algorithm>
#include <map>
#include <ranges>
#include <tuple>

namespace ulsp::render {
namespace {

using indexer::IndexSnapshot;

std::string symbol_line(const IndexSnapshot& snap, indexer::Row row) {
    const auto v = indexer::view(snap, snap.row_node(row));
    return "- " + v.kind + " " + v.name + " (" + v.path + ":" + std::to_string(v.line) + ") " +
           indexer::symbol_handle(snap, row);
}

/// `used 3 times (+91 uncertain)`.
std::string how_used(const IndexSnapshot& snap, indexer::Row row) {
    const auto rel = indexer::relations(snap, snap.row_node(row), false);
    const auto sure = rel.incoming.size();
    return "used " + std::to_string(sure) + (sure == 1 ? " time" : " times") +
           (rel.uncertain_incoming == 0
                ? ""
                : " (+" + std::to_string(rel.uncertain_incoming) + " uncertain)");
}

std::string left_over(std::size_t total, std::size_t limit, std::string_view after) {
    return total > limit
               ? "- +" + std::to_string(total - limit) + " more" + std::string(after) + "\n"
               : std::string();
}

} // namespace

std::string passed_over(const IndexSnapshot& snap, std::string_view spec, const Symbols& others) {
    constexpr std::size_t shown = 8;
    if (others.empty()) {
        return {};
    }
    const auto data = [&](const std::vector<indexer::Row>& symbol) {
        return analysis::index::beside_code(snap.symbols(), symbol.front());
    };
    const bool some = std::ranges::any_of(others, data);
    const bool all = std::ranges::all_of(others, data);
    std::string out = "\"" + std::string(spec) + "\" names " + std::to_string(others.size() + 1) +
                      " symbols; this is about the only one outside " +
                      (all    ? "documents and data files"
                       : some ? "tests, documents and data files"
                              : "tests") +
                      ", and not about:\n";
    for (const auto& symbol : others | std::views::take(shown)) {
        out += symbol_line(snap, symbol.front()) + "\n";
    }
    return out + left_over(others.size(), shown, "") + "\n";
}

std::string candidates(const IndexSnapshot& snap, const Symbols& symbols, std::size_t limit) {
    std::string out;
    for (const auto& symbol : symbols | std::views::take(static_cast<std::ptrdiff_t>(limit))) {
        out += symbol_line(snap, symbol.front()) + ", " + how_used(snap, symbol.front()) + "\n";
    }
    return out + left_over(symbols.size(), limit,
                           ": name its class or its file too, `A.b` or "
                           "`path:A.b`");
}

rpc::MutVal symbols_json(rpc::MutDoc& doc, const IndexSnapshot& snap, const Symbols& symbols) {
    const auto list = doc.array();
    for (const auto& symbol : symbols) {
        doc.push(list, node_json(doc, snap, snap.row_node(symbol.front())));
    }
    return list;
}

std::vector<std::vector<std::size_t>> by_guess(const IndexSnapshot& snap,
                                               std::span<const indexer::Related> edges) {
    constexpr std::size_t few = 3;
    using Guess = std::tuple<analysis::graph::EdgeKind, std::uint32_t, std::string_view>;
    const auto guess = [&](const indexer::Related& edge) -> std::optional<Guess> {
        const auto row = snap.graph().ref(edge.node).row;
        if (edge.edge.candidates <= few || row == indexer::kNoIndex) {
            return std::nullopt;
        }
        return Guess{edge.edge.kind, edge.edge.candidates, snap.symbols().name(row)};
    };
    std::map<Guess, std::size_t> sizes;
    for (const auto& edge : edges) {
        if (const auto key = guess(edge)) {
            ++sizes[*key];
        }
    }
    std::map<Guess, std::size_t> place;
    std::vector<std::vector<std::size_t>> out;
    for (std::size_t i = 0; i < edges.size(); ++i) {
        if (const auto key = guess(edges[i]); key && sizes.at(*key) > few) {
            const auto [at, added] = place.try_emplace(*key, out.size());
            if (!added) {
                out[at->second].push_back(i);
                continue;
            }
        }
        out.push_back({i});
    }
    return out;
}

std::string guess_line(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes) {
    constexpr std::size_t shown = 3;
    const auto& t = snap.symbols();
    const auto first = snap.graph().ref(nodes.front()).row;
    // One module in five files has one full name, five classes' methods have five.
    const std::string whole = indexer::view(snap, nodes.front()).name;
    const bool one = std::ranges::all_of(
        nodes, [&](std::uint32_t node) { return indexer::view(snap, node).name == whole; });
    std::string out = std::string(analysis::graph::to_string(t.kind[first])) + " " +
                      (one ? whole : std::string(t.name(first))) + ": " +
                      std::to_string(nodes.size()) + " definitions";
    // Name the view: GCC's -Wdangling-reference misreads the range-for's
    // temporary adaptor as the iterated range's owner.
    const auto picked = nodes | std::views::take(static_cast<std::ptrdiff_t>(shown));
    for (const auto node : picked) {
        const auto v = indexer::view(snap, node);
        out += ", " + v.path + ":" + std::to_string(v.line) + " " +
               indexer::symbol_handle(snap, snap.graph().ref(node).row);
    }
    return out + (nodes.size() > shown ? ", +" + std::to_string(nodes.size() - shown) : "");
}

} // namespace ulsp::render
