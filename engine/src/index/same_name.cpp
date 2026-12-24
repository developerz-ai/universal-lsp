#include "index/same_name.hpp"

#include "index/workspace_words.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::indexer {
using analysis::index::Row;

namespace {

bool open_parameters(const IndexSnapshot& snap, Row function) {
    const auto& arity = snap.files()[snap.row_file(function)]->extracted->surface().cpp->arity;
    const auto def = snap.row_def(function);
    const auto at = std::ranges::lower_bound(arity.function, def);
    return at == arity.function.end() || *at != def ||
           arity.parameters[static_cast<std::size_t>(at - arity.function.begin())] ==
               analysis::extract::kUnknownParameters;
}

} // namespace

std::vector<std::uint32_t> of_the_name(const IndexSnapshot& snap, Row row) {
    const auto& t = snap.symbols();
    std::vector<std::uint32_t> out;
    for (const Row other : snap.exact(t.name(row))) {
        const auto node = snap.row_node(other);
        if (node != kNoIndex && t.qualified_name(other) == t.qualified_name(row) &&
            speech(t.language(other)) == speech(t.language(row))) {
            out.push_back(node);
        }
    }
    return out;
}

std::vector<std::uint32_t> maybe_twins(const IndexSnapshot& snap, std::uint32_t node) {
    const auto& g = snap.graph();
    const auto& t = snap.symbols();
    const Row row = g.ref(node).row;
    std::vector<std::uint32_t> out;
    if (row == kNoIndex || !analysis::graph::callable(t.kind[row]) ||
        speech(t.language(row)) != speech("cpp")) {
        return out;
    }
    const bool open = open_parameters(snap, row);
    for (const auto other : of_the_name(snap, row)) {
        if (g.canonical(other) != g.canonical(node) &&
            (open || open_parameters(snap, g.ref(other).row))) {
            out.push_back(other);
        }
    }
    return out;
}

} // namespace ulsp::indexer
