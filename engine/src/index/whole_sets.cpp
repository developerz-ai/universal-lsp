#include "engine/index/whole_sets.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"

#include <algorithm>
#include <map>
#include <string_view>
#include <tuple>
#include <unordered_map>
#include <utility>

namespace ulsp::indexer {
namespace {

using analysis::graph::certain_of;
using analysis::graph::means_one_of;
using analysis::graph::Provenance;

bool one_of(const QueryEdge& e) {
    return e.candidates != 0 && means_one_of(e.kind, e.provenance);
}

} // namespace

void WholeSets::read(std::uint32_t user) {
    // The candidates of one reference have one name, and each says how many there are.
    using Reference = std::tuple<std::string_view, std::uint16_t>;
    std::map<Reference, Meant> meant;
    const auto& g = snap_.graph();
    for (const QueryEdge& e : g.out(user)) {
        const auto row = g.ref(e.node).row;
        if (!one_of(e) || row == kNoIndex) {
            continue;
        }
        Meant& of = meant[{snap_.symbols().name(row), e.candidates}];
        of.user = user;
        of.candidates = e.candidates;
        if (std::ranges::find(of.kinds, certain_of(e.kind)) == of.kinds.end()) {
            of.kinds.push_back(certain_of(e.kind));
        }
        if (std::ranges::find(of.targets, e.node) == of.targets.end()) {
            of.targets.push_back(e.node);
        }
    }
    for (auto& [reference, each] : meant) {
        if (each.targets.size() >= each.candidates) { // else one of them has no edge
            meant_.push_back(std::move(each));
        }
    }
}

void WholeSets::ask(std::size_t meant, std::vector<QueryEdge>& proven) {
    const Meant& each = meant_[meant];
    const auto missing =
        std::ranges::find_if(each.targets, [&](std::uint32_t target) { return !holds_(target); });
    if (missing != each.targets.end()) {
        waiting_[*missing].push_back(meant);
        return;
    }
    for (const auto kind : each.kinds) {
        proven.push_back({.node = each.user,
                          .candidates = each.candidates,
                          .kind = kind,
                          .provenance = Provenance::resolved});
    }
}

void WholeSets::settle(std::uint32_t node, std::vector<QueryEdge>& uses) {
    std::vector<QueryEdge> proven;
    for (const auto twin : snap_.graph().entity(node)) {
        if (const auto waited = waiting_.extract(twin); !waited.empty()) {
            for (const auto meant : waited.mapped()) {
                ask(meant, proven);
            }
        }
    }
    for (const QueryEdge& e : uses) {
        if (one_of(e) && read_.insert(e.node).second) {
            const auto before = meant_.size();
            read(e.node);
            for (auto meant = before; meant < meant_.size(); ++meant) {
                ask(meant, proven);
            }
        }
    }
    for (const QueryEdge& e : proven) {
        const auto same = std::ranges::find_if(uses, [&](const QueryEdge& use) {
            return use.node == e.node && certain_of(use.kind) == e.kind;
        });
        if (same == uses.end()) {
            uses.push_back(e);
        } else if (!certain(*same)) {
            *same = e;
        }
    }
}

namespace {

/// `nodes` and what is one with each, ascending.
std::vector<std::uint32_t> with_twins(const IndexSnapshot& snap,
                                      std::span<const std::uint32_t> nodes) {
    std::vector<std::uint32_t> all;
    for (const auto node : nodes) {
        const auto twins = snap.graph().entity(node);
        all.insert(all.end(), twins.begin(), twins.end());
    }
    std::ranges::sort(all);
    return all;
}

/// settle_together() of `node`, one of `all` (with_twins).
void settle_in(const IndexSnapshot& snap, const std::vector<std::uint32_t>& all, std::uint32_t node,
               std::vector<QueryEdge>& uses) {
    WholeSets(snap, [&](std::uint32_t each) {
        return std::ranges::binary_search(all, each);
    }).settle(node, uses);
}

} // namespace

void settle_together(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                     std::vector<QueryEdge>& uses) {
    if (!nodes.empty() && std::ranges::any_of(uses, one_of)) {
        settle_in(snap, with_twins(snap, nodes), nodes.front(), uses);
    }
}

std::vector<std::uint32_t> unproven_together(const IndexSnapshot& snap,
                                             std::span<const std::uint32_t> nodes) {
    // With those of its name alone: of a function that calls `x.open()` and `y.shut()` a proof for
    // `shut` says nothing of `open`.
    const auto name = [&](std::uint32_t node) -> std::string_view {
        const auto row = snap.graph().ref(node).row;
        return row == kNoIndex ? std::string_view{} : snap.symbols().name(row);
    };
    std::unordered_map<std::string_view, std::vector<std::uint32_t>> namesakes;
    for (const auto node : nodes) {
        namesakes[name(node)].push_back(node);
    }
    for (auto& [each, all] : namesakes) {
        all = with_twins(snap, all);
    }
    const auto unproven = [&](std::uint32_t node) {
        auto uses = uses_of(snap, node);
        settle_in(snap, namesakes.at(name(node)), node, uses);
        return std::ranges::none_of(uses, [&](const QueryEdge& e) {
            return e.candidates != 0 && is_dependency(e.kind) && certain(e) && e.node != node;
        });
    };
    std::vector<std::uint32_t> out;
    for (const auto& symbol : by_symbol(snap, nodes)) { // a use of one place is one of them all
        if (std::ranges::all_of(symbol, unproven)) {
            out.insert(out.end(), symbol.begin(), symbol.end());
        }
    }
    return out;
}

} // namespace ulsp::indexer
