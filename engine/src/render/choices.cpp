#include "engine/render/choices.hpp"

#include "analysis/index/beside_code.hpp"
#include "engine/render/answers.hpp"
#include "engine/render/uses.hpp"

#include <algorithm>
#include <iterator>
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

/// `, one of its 3 places`: a container that several files open.
std::string one_of_its(std::span<const indexer::Row> places) {
    return places.empty() ? "" : ", one of its " + std::to_string(places.size()) + " places";
}

/// `used 3 times (+91 uncertain)`.
std::string how_used(const IndexSnapshot& snap, const std::vector<indexer::Row>& symbol,
                     std::span<const indexer::Row> places) {
    const auto rel = indexer::relations(
        snap, indexer::nodes_of(snap, places.empty() ? std::span(symbol).first(1) : places), false);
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
        out +=
            symbol_line(snap, symbol.front()) + one_of_its(indexer::places_of(snap, symbol)) + "\n";
    }
    return out + left_over(others.size(), shown, "") + "\n";
}

std::string other_side(const IndexSnapshot& snap, std::string_view spec,
                       const std::vector<indexer::Row>& rows) {
    if (rows.empty() || !indexer::other_side(snap, spec, rows.front())) {
        return {};
    }
    const auto as = indexer::method_notation(snap, rows.front());
    const bool instance = as.find('#') != std::string::npos;
    return "\"" + std::string(spec) + "\" names no method of " +
           (instance ? "the class itself; this is an instance's, "
                     : "an instance; this is the class's own, ") +
           as + "\n";
}

std::string which_arity(const IndexSnapshot& snap, std::string_view spec,
                        const std::vector<indexer::Row>& rows, About about) {
    const auto names = indexer::arities(snap, rows);
    if (names.size() < 2) {
        return {};
    }
    std::string out = "\"" + std::string(spec) + "\" names " + names.front();
    for (std::size_t i = 1; i < names.size(); ++i) {
        out += (i + 1 == names.size() ? " and " : ", ") + names[i];
    }
    return out + "; this is about " + (about == About::all ? "them all" : names.front()) + "\n";
}

std::string candidates(const IndexSnapshot& snap, const Symbols& symbols, std::size_t limit) {
    std::string out;
    for (const auto& symbol : symbols | std::views::take(static_cast<std::ptrdiff_t>(limit))) {
        const auto places = indexer::places_of(snap, symbol);
        out += symbol_line(snap, symbol.front()) + one_of_its(places) + ", " +
               how_used(snap, symbol, places) + "\n";
    }
    return out + left_over(symbols.size(), limit,
                           ": name its class or its file too, `A.b` or "
                           "`path:A.b`");
}

std::string opened_in(const IndexSnapshot& snap, std::span<const indexer::Row> places) {
    const auto v = indexer::view(snap, snap.row_node(places.front()));
    return v.kind + " " + v.name + ", opened in " + std::to_string(places.size()) + " places";
}

std::string place_lines(const IndexSnapshot& snap, std::span<const indexer::Row> places,
                        std::string_view indent) {
    if (places.empty()) {
        return {};
    }
    std::string out = opened_in(snap, places) + ":\n";
    for (const auto row : places.first(std::min(places.size(), places_listed))) {
        const auto v = indexer::view(snap, snap.row_node(row));
        out += std::string(indent) + "- " + v.path + ":" + std::to_string(v.line) + "-" +
               std::to_string(v.end_line) + " " + indexer::symbol_handle(snap, row) + "\n";
    }
    const auto more = left_over(places.size(), places_listed, "");
    return more.empty() ? out : out + std::string(indent) + more;
}

void set_places(rpc::MutDoc& doc, rpc::MutVal data, const IndexSnapshot& snap,
                std::span<const indexer::Row> places, std::string_view name) {
    const auto list = doc.array();
    for (const auto row : places.first(std::min(places.size(), places_listed))) {
        doc.push(list, node_json(doc, snap, snap.row_node(row)));
    }
    doc.set(data, std::string(name) + "places", list);
    doc.set(data, "total_" + std::string(name) + "places",
            doc.integer(static_cast<std::int64_t>(places.size())));
}

std::string changed_lines(const IndexSnapshot& snap,
                          std::span<const std::vector<std::uint32_t>> changed,
                          std::string_view lead,
                          const std::function<std::string(std::uint32_t)>& line) {
    std::string out;
    for (const auto& symbol : changed) {
        out += lead;
        if (symbol.size() == 1) {
            out += line(symbol.front()) + "\n" + overrides(snap, symbol.front());
            continue;
        }
        std::vector<indexer::Row> places;
        std::ranges::transform(symbol, std::back_inserter(places),
                               [&](std::uint32_t node) { return snap.graph().ref(node).row; });
        out += place_lines(snap, places, "  ");
    }
    return out;
}

std::vector<Choice> choices(const IndexSnapshot& snap, const Symbols& symbols) {
    std::vector<Choice> out;
    for (const auto& symbol : symbols) {
        out.push_back({indexer::view(snap, snap.row_node(symbol.front())),
                       indexer::symbol_handle(snap, symbol.front()),
                       indexer::places_of(snap, symbol).size()});
    }
    return out;
}

rpc::MutVal choices_json(rpc::MutDoc& doc, std::span<const Choice> choices) {
    const auto list = doc.array();
    for (const auto& choice : choices) {
        const auto item = node_json(doc, choice.view, choice.handle);
        if (choice.places != 0) {
            doc.set(item, "place_count", doc.integer(static_cast<std::int64_t>(choice.places)));
        }
        doc.push(list, item);
    }
    return list;
}

rpc::MutVal symbols_json(rpc::MutDoc& doc, const IndexSnapshot& snap, const Symbols& symbols) {
    return choices_json(doc, choices(snap, symbols));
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
    for (std::size_t i = 0; i < std::min(shown, nodes.size()); ++i) {
        const auto node = nodes[i];
        const auto v = indexer::view(snap, node);
        out += ", " + v.path + ":" + std::to_string(v.line) + " " +
               indexer::symbol_handle(snap, snap.graph().ref(node).row);
    }
    return out + (nodes.size() > shown ? ", +" + std::to_string(nodes.size() - shown) : "");
}

} // namespace ulsp::render
