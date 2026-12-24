// What an answer says beside what the edges prove: which symbols a zero would be claimed of,
// and what else the code may do with those that have a user. It asks one scan
// (unexplained_uses), so every answer and every write has the same verdict on a use.
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <string>
#include <utility>

namespace ulsp::indexer {

ProvenUses proven_uses(const IndexSnapshot& snap, std::uint32_t node) {
    ProvenUses out;
    for (const QueryEdge& e : uses_of(snap, node)) {
        if (is_dependency(e.kind) && certain(e) && e.node != node) {
            ++(analysis::graph::is_call(e.kind) ? out.calls : out.others);
        }
    }
    return out;
}

namespace {

bool claims_zero(const IndexSnapshot& snap, std::uint32_t node, bool calls_only) {
    const ProvenUses proven = proven_uses(snap, node);
    return calls_only ? proven.calls == 0 : proven.none();
}

} // namespace

void drop_explained(const IndexSnapshot& snap, std::uint32_t node, std::vector<NameUse>& aliases) {
    if (aliases.empty()) {
        return;
    }
    const auto name = snap.symbols().name(snap.graph().ref(node).row);
    std::set<std::uint32_t> from;
    for (const QueryEdge& e : uses_of(snap, node)) {
        if (is_dependency(e.kind) && certain(e)) {
            from.insert(snap.graph().ref(e.node).file);
        }
    }
    std::erase_if(aliases, [&](const NameUse& use) {
        const auto at = use.code.find(name);
        return from.contains(use.file) && at != std::string::npos &&
               whole_word(use.code, at, at + name.size());
    });
}

std::vector<Unproven> unproven_zeroes(const IndexSnapshot& snap,
                                      std::span<const std::uint32_t> nodes, bool calls_only,
                                      const NameScan& scan) {
    std::vector<std::uint32_t> zero;
    for (const auto node : nodes) { // a file is imported, not named
        if (snap.graph().ref(node).row != kNoIndex && claims_zero(snap, node, calls_only)) {
            zero.push_back(node);
        }
    }
    auto uses = unexplained_uses(snap, zero, scan);
    std::vector<Unproven> out;
    out.reserve(zero.size());
    for (std::size_t i = 0; i < zero.size(); ++i) {
        out.push_back({zero[i], std::move(uses[i])});
    }
    return out;
}

std::size_t symbols_among(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes) {
    return static_cast<std::size_t>(std::ranges::count_if(
        nodes, [&](std::uint32_t node) { return snap.graph().ref(node).row != kNoIndex; }));
}

std::vector<Unproven> open_uses(const IndexSnapshot& snap, std::span<const std::uint32_t> nodes,
                                bool calls_only, const NameScan& scan, std::size_t proven_parses) {
    auto out = unproven_zeroes(snap, nodes, calls_only, scan);
    std::vector<std::uint32_t> proven;
    std::ranges::copy_if(nodes, std::back_inserter(proven), [&](std::uint32_t node) {
        return snap.graph().ref(node).row != kNoIndex && !claims_zero(snap, node, calls_only);
    });
    NameScan beside = scan;
    beside.most_parsed = std::min(scan.most_parsed, proven_parses);
    auto uses = unexplained_uses(snap, proven, beside);
    for (std::size_t i = 0; i < proven.size(); ++i) {
        drop_explained(snap, proven[i], uses[i].aliases);
        if (!uses[i].none() || !uses[i].complete) {
            out.push_back({proven[i], std::move(uses[i])});
        }
    }
    std::ranges::stable_sort(out, {}, [&](const Unproven& each) {
        return std::ranges::find(nodes, each.node) - nodes.begin();
    });
    return out;
}

} // namespace ulsp::indexer
