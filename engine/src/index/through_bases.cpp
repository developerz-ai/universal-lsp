#include "index/through_bases.hpp"

#include "engine/index/callers.hpp"
#include "engine/index/queries.hpp"

#include <algorithm>
#include <set>

namespace ulsp::indexer {

void ThroughBases::tell(std::uint32_t node, NameUses& out) {
    const auto& g = snap_.graph();
    out.overridden = overridden_by(snap_, node);
    const auto related = overridden_beside(snap_, node);
    if (!related.complete) {
        out.complete = false;
        out.relationship_limited = true;
    } else if (!related.targets.empty()) {
        std::set<std::uint32_t> known;
        for (const auto base : out.overridden) {
            known.insert(g.canonical(base));
        }
        for (const auto beside : related.targets) {
            if (known.insert(g.canonical(beside)).second) {
                out.overridden.push_back(beside);
            }
        }
    }
    const auto declared = out.overridden.size();
    const auto shapes = shapes_.stood_for(node);
    if (!shapes) {
        out.complete = false;
        ++out.unread;
    }
    for (const auto asked : shapes.value_or(std::vector<std::uint32_t>{})) {
        if (std::ranges::find(out.overridden, asked) == out.overridden.end()) {
            out.overridden.push_back(asked);
        }
    }
    out.by_shape = out.overridden.size() - declared;
    if (!out.overridden.empty()) {
        const Users& users = users_of(out.overridden);
        const auto own = users.by_symbol.find(g.canonical(node));
        out.through = users.all - (own == users.by_symbol.end() ? 0 : own->second);
    }
    const auto entity = g.entity(node);
    out.overrides_unseen =
        declared == 0 && std::ranges::any_of(entity, [&](std::uint32_t twin) {
            const auto& ref = g.ref(twin);
            const auto& facts = snap_.files()[ref.file]->extracted->surface();
            const auto def = snap_.row_def(ref.row);
            // What a Rust `impl Drop for Till` has, the trait has.
            return (facts.defs.modifiers[def] & analysis::extract::modifier::override_) != 0 ||
                   (facts.language == "rust" && !facts.receiver_of(def).empty() &&
                    facts.defs.kind[def] != analysis::extract::DefKind::module); // `#[path]`
        });
    out.implicit = std::ranges::any_of(
        entity, [&](std::uint32_t twin) { return runs_unnamed(snap_, g.ref(twin).row); });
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
