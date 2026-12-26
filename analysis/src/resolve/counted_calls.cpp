#include "counted_calls.hpp"

#include "analysis/extract/file_facts.hpp"

#include <algorithm>
#include <map>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

std::optional<extract::Takes> arity(Workspace& ws, SymRef ref) {
    return ref.def == extract::kNone ? std::nullopt
                                     : extract::takes_of(ws.records[ref.file].surface(), ref.def);
}

} // namespace

void move_miscounted(Workspace& ws, std::vector<SymRef>& found, std::optional<std::uint8_t> passed,
                     std::vector<SymRef>& into) {
    if (!passed) {
        return;
    }
    // The default of `def join(a, b \\ nil)` is that of every clause of `join/2`.
    std::map<std::pair<Sid, unsigned>, unsigned> least;
    const auto function = [&](SymRef ref, const extract::Takes& takes) {
        return std::pair(ws.records[ref.file].def_qname[ref.def], takes.most);
    };
    for (const auto ref : found) {
        if (const auto takes = arity(ws, ref)) {
            const auto [known, fresh] = least.try_emplace(function(ref, *takes), takes->least);
            known->second = std::min(known->second, takes->least);
        }
    }
    const auto miscounted = std::ranges::stable_partition(found, [&](SymRef ref) {
        const auto takes = arity(ws, ref);
        return !takes || (least.at(function(ref, *takes)) <= *passed && *passed <= takes->most);
    });
    into.insert(into.end(), miscounted.begin(), miscounted.end());
    found.erase(miscounted.begin(), miscounted.end());
}

void add_miscounted(Outcome& o, std::vector<SymRef>& miscounted) {
    if (o.certain() || o.closed || miscounted.empty()) {
        return;
    }
    // None takes that many: it is being written, or `import` brings another in.
    std::erase_if(miscounted,
                  [&](SymRef t) { return std::ranges::find(o.targets, t) != o.targets.end(); });
    o.targets.insert(o.targets.end(), miscounted.begin(), miscounted.end());
    o = Outcome::of(std::move(o.targets), graph::Provenance::heuristic);
    o.demote();
}

bool same_function(Workspace& ws, SymRef a, SymRef b) {
    const auto left = arity(ws, a);
    const auto right = arity(ws, b);
    return left.has_value() == right.has_value() && (!left || left->most == right->most);
}

} // namespace ulsp::analysis::resolve
