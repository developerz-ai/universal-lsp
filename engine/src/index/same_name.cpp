#include "index/same_name.hpp"

#include "index/workspace_words.hpp"

#include <algorithm>
#include <cstddef>

namespace ulsp::indexer {

using analysis::index::Row;

std::span<const Row> SameNames::alike(Row row) {
    const auto& t = snap_.symbols();
    const auto called = lists_.of(snap_, t.name(row), speech(t.language(row)));
    const auto found = called->by_qualified.find(t.qname_sid[row]);
    return found == called->by_qualified.end() ? std::span<const Row>{} : std::span(found->second);
}

std::vector<std::uint32_t> SameNames::of(Row row) {
    std::vector<std::uint32_t> out;
    for (const Row other : alike(row)) {
        if (const auto node = snap_.row_node(other); node != kNoIndex) {
            out.push_back(node);
        }
    }
    return out;
}

bool SameNames::open_parameters(Row function) {
    const auto [it, fresh] = open_.try_emplace(function);
    if (fresh) {
        const auto& arity =
            snap_.files()[snap_.row_file(function)]->extracted->surface().cpp->arity;
        const auto def = snap_.row_def(function);
        const auto at = std::ranges::lower_bound(arity.function, def);
        it->second = at == arity.function.end() || *at != def ||
                     arity.parameters[static_cast<std::size_t>(at - arity.function.begin())] ==
                         analysis::extract::kUnknownParameters;
    }
    return it->second;
}

std::vector<std::uint32_t> SameNames::maybe_twins(std::uint32_t node) {
    const auto& g = snap_.graph();
    const auto& t = snap_.symbols();
    const Row row = g.ref(node).row;
    std::vector<std::uint32_t> out;
    if (row == kNoIndex || !analysis::graph::callable(t.kind[row]) ||
        speech(t.language(row)) != speech("cpp")) {
        return out;
    }
    const auto others = of(row);
    if (others.size() < 2) {
        return out; // itself
    }
    const bool open = open_parameters(row);
    for (const auto other : others) {
        if ((open || open_parameters(g.ref(other).row)) &&
            g.canonical(other) != g.canonical(node)) {
            out.push_back(other);
        }
    }
    return out;
}

} // namespace ulsp::indexer
