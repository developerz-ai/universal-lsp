// Names a condition binds: Swift's `if let a = x, let b = y { ... }`, `guard
// let a = x else { ... }`, `while let a = it.next()`. Each name has what
// follows its `=`, never null; `if let a` alone is the `a` around it.
#include "generator.hpp"

#include <utility>

namespace ulsp::analysis::types::detail {

void Generator::condition_bindings(TSNode n, const NodeRule& r, int depth) {
    const auto body = field(n, r.body);
    std::vector<std::pair<TSNode, TermId>> bound;
    TSNode pending{};
    // `if let a`: the outer `a`, unwrapped; read before any name here exists.
    const auto settle = [&] {
        if (ts_node_is_null(pending)) {
            return;
        }
        const auto* outer = lookup(text(pending));
        const auto type = outer == nullptr ? store_.unknown() : outer->type;
        bound.emplace_back(std::exchange(pending, TSNode{}),
                           narrowed(type, Narrow::present, n, "present"));
    };
    bool given = false; // the token before a name's value (`=`) was read
    for (const auto& c : all(n)) {
        const bool present = c.field != nullptr && c.field == r.present;
        if (ts_node_eq(c.node, body)) {
            continue;
        }
        if (!ts_node_is_named(c.node)) {
            given = given || (present && !ts_node_is_null(pending));
            continue;
        }
        if (c.field != nullptr && c.field == r.name) {
            settle();
            pending = c.node;
            given = false;
        } else if (present && given) {
            const auto value = expr(c.node, depth + 1);
            bound.emplace_back(std::exchange(pending, TSNode{}),
                               narrowed(value, Narrow::present, c.node, "present"));
            given = false;
        } else {
            settle();                 // `if let a, a.ok`: no value of its own
            visit(c.node, depth + 1); // other conditions; `guard`'s `else`
        }
    }
    settle();
    const bool scoped = !r.body.empty(); // `if let a = x { }`: no body node, `a` ends here

    if (scoped) {
        push_scope({});
    }
    for (const auto& [name, type] : bound) {
        (void)bind_target(name, type, kNoId, true, false, depth + 1);
    }
    if (scoped) {
        visit(body, depth + 1);
        pop_scope();
    }
}

} // namespace ulsp::analysis::types::detail
