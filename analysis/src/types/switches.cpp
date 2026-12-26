// A switch whose bare labels are members of what it switches over: Java's
// `case RED:` over an enum is `Color.RED`, whatever else is called RED.
#include "generator.hpp"

namespace ulsp::analysis::types::detail {

TermId Generator::switch_(TSNode n, const NodeRule& r, int depth) {
    const auto selector = field(n, r.value);
    const auto type = expr(selector, depth + 1);
    // The labels are among the nodes no row describes, between the switch and
    // the statements of its arms: a statement (a block, a call, another
    // switch) is not searched. Walked on a stack of its own, not the thread's.
    std::vector<TSNode> pending;
    for (const auto c : r.names.empty() ? std::vector<TSNode>{} : named(n)) {
        if (!ts_node_eq(c, selector) && rule(c) == nullptr) {
            pending.push_back(c);
        }
    }
    while (!pending.empty()) {
        const auto at = pending.back();
        pending.pop_back();
        const bool label = ts_node_type(at) == std::string_view(r.names);
        for (const auto c : named(at)) {
            const auto* cr = rule(c);
            if (label && cr != nullptr && cr->role == Role::identifier && !cr->constant) {
                // A member of the selector's type: the resolver reads it so,
                // and a type the type engine does not prove leaves it alone.
                site(c, SiteKind::receiver, type);
            } else if (!label && cr == nullptr) {
                pending.push_back(c);
            }
        }
    }
    if (index_.patterns()) {
        matched_.push_back(type); // `match x { Some(r) => .. }`: what its patterns take apart
    }
    for (const auto c : named(n)) {
        if (!ts_node_eq(c, selector)) {
            visit(c, depth + 1);
        }
    }
    if (index_.patterns()) {
        matched_.pop_back();
    }
    return store_.unknown();
}

} // namespace ulsp::analysis::types::detail
