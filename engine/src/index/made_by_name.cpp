#include "index/made_by_name.hpp"

#include "analysis/extract/rules.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/graph/vocabulary.hpp"
#include "index/reopened.hpp"

#include <algorithm>

namespace ulsp::indexer {

using analysis::extract::RefContext;
using analysis::graph::EdgeKind;
using analysis::graph::NodeKind;

bool MadeByName::holds(Row type) {
    const auto [at, fresh] = known_.try_emplace(type, false);
    if (fresh) {
        const NodeKind kind = snap_.symbols().kind[type];
        const auto parts = names_.of(type);
        at->second = analysis::graph::names_type(kind) && kind != NodeKind::interface &&
                     std::ranges::all_of(parts, [&](auto part) { return stands_alone(part); }) &&
                     (!may_reopen(snap_, type) || std::ranges::any_of(parts, [&](auto part) {
                         return constructors_.declared_by(part);
                     }));
    }
    return at->second;
}

bool MadeByName::of_member(std::uint32_t node, Row owner) {
    if (!holds(owner) || !overridden_by(snap_, node).empty()) {
        return false; // before a file is opened: a walk asks this of every method it comes by
    }
    const Row row = snap_.graph().ref(node).row;
    const auto& defs = snap_.files()[snap_.row_file(row)]->extracted->surface().defs;
    const bool extension =
        (defs.modifiers[snap_.row_def(row)] & analysis::extract::modifier::receiver) != 0;
    return !extension;
}

/// No base, none that has it for one, and no mark on it.
bool MadeByName::stands_alone(std::uint32_t part) {
    const auto& g = snap_.graph();
    const Row row = g.ref(part).row;
    const auto built_on = [](const QueryEdge& e) {
        const EdgeKind kind = analysis::graph::certain_of(e.kind);
        return kind == EdgeKind::extends || kind == EdgeKind::implements;
    };
    return std::ranges::none_of(g.in(part), built_on) &&
           std::ranges::none_of(g.out(part), built_on) && !starts_.decorated(row) &&
           !names_a_base(row);
}

/// A base that is nowhere here has no edge.
bool MadeByName::names_a_base(Row type) {
    const auto [at, fresh] = built_.try_emplace(snap_.row_file(type));
    if (fresh) { // of the file once: a walk may ask about each of its classes
        const auto& refs = snap_.files()[at->first]->extracted->surface().refs;
        for (std::uint32_t r = 0; r < refs.size(); ++r) {
            if (refs.context[r] == RefContext::inherit) {
                at->second.insert(refs.enclosing[r]);
            }
        }
    }
    return at->second.contains(snap_.row_def(type));
}

} // namespace ulsp::indexer
