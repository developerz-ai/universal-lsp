#include "index/through_bases.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

void ThroughBases::tell(std::uint32_t node, NameUses& out) {
    const auto& g = snap_.graph();
    out.overridden = overridden_by(snap_, node);
    for (const auto beside : overridden_beside(snap_, node)) {
        if (std::ranges::find(out.overridden, beside) == out.overridden.end()) {
            out.overridden.push_back(beside);
        }
    }
    if (!out.overridden.empty()) {
        const Users& users = users_of(out.overridden);
        const auto own = users.by_symbol.find(g.canonical(node));
        out.through = users.all - (own == users.by_symbol.end() ? 0 : own->second);
        return;
    }
    out.overrides_unseen = std::ranges::any_of(g.entity(node), [&](std::uint32_t twin) {
        const auto& ref = g.ref(twin);
        const auto& defs = snap_.files()[ref.file]->extracted->surface().defs;
        return (defs.modifiers[snap_.row_def(ref.row)] & analysis::extract::modifier::override_) !=
               0;
    });
}

const ThroughBases::Users& ThroughBases::users_of(const std::vector<std::uint32_t>& bases) {
    const auto [it, fresh] = users_.try_emplace(bases);
    if (fresh) {
        const auto& g = snap_.graph();
        std::set<std::uint32_t> users;
        for (const auto base : bases) {
            for (const QueryEdge& e : g.entity_in(base)) {
                if (is_dependency(e.kind)) {
                    users.insert(e.node);
                }
            }
        }
        it->second.all = users.size();
        for (const auto user : users) {
            ++it->second.by_symbol[g.canonical(user)];
        }
    }
    return it->second;
}

} // namespace ulsp::indexer
