// What an answer says beside what the edges prove: which symbols a zero would be claimed of,
// their guessed edges, and what else the code may do with any of them, no place in both. It asks
// one scan (unexplained_uses), so every answer and every write has the same verdict on a use.
#include "engine/index/callers.hpp"
#include "engine/index/name_uses.hpp"
#include "engine/index/queries.hpp"
#include "index/name_syntax.hpp"

#include <algorithm>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <vector>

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

std::vector<QueryEdge> guessed_uses(const IndexSnapshot& snap, std::uint32_t node) {
    const ProvenUses proven = proven_uses(snap, node);
    if (proven.calls != 0) {
        return {};
    }
    auto out = uses_of(snap, node);
    std::erase_if(out,
                  [&](const QueryEdge& e) { return !told_as_guess(proven, e) || e.node == node; });
    std::ranges::stable_sort(out, {}, [&](const QueryEdge& e) {
        const NodeRef& ref = snap.graph().ref(e.node); // files are in the order of their paths
        return std::pair(ref.file,
                         ref.row == kNoIndex ? 0U : snap.symbols().start_line[ref.row] + 1U);
    });
    return out;
}

namespace {

bool claims_zero(const IndexSnapshot& snap, std::uint32_t node, bool calls_only) {
    const ProvenUses proven = proven_uses(snap, node);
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

void drop_guessed(const IndexSnapshot& snap, std::uint32_t node, NameUses& uses) {
    if (snap.graph().ref(node).row == kNoIndex) {
        return; // a file has no name to look for
    }
    const auto& g = snap.graph();
    std::set<std::uint32_t> open;
    for (const NameUse& use : uses.unexplained) {
        open.insert(use.file);
    }
    const auto name = snap.symbols().name(g.ref(node).row);
    const ProvenUses proven = proven_uses(snap, node);
    std::set<std::uint32_t> told; // who uses it, proven or a guess
    std::vector<ReferenceSite> sites;
    for (const QueryEdge& e : uses_of(snap, node)) {
        const bool guess = told_as_guess(proven, e);
        if (e.node == node || !is_dependency(e.kind) || (!guess && !certain(e))) {
            continue;
        }
        told.insert(e.node);
        uses.guessed = uses.guessed || guess;
        if (guess && open.contains(g.ref(e.node).file)) {
            sites_in_source(snap, e.node, name, false, sites);
        }
    }
    std::erase_if(uses.unexplained, [&](const NameUse& use) {
        return std::ranges::any_of(sites, [&](const ReferenceSite& site) {
            return site.file == use.file && site.begin <= use.begin && use.begin < site.end;
        });
    });
    std::set<std::uint32_t> left;
    for (const auto base : uses.overridden) {
        for (const QueryEdge& e : g.entity_in(base)) {
            if (is_dependency(e.kind) && g.canonical(e.node) != g.canonical(node) &&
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
        drop_guessed(snap, zero[i], uses[i]);
        out.push_back({zero[i], std::move(uses[i]), guessed_uses(snap, zero[i])});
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
        drop_guessed(snap, proven[i], uses[i]);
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
