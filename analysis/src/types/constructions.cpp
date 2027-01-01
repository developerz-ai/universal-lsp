// Values made by naming their type: `new Store()`, `Store { .. }`, and `Arc::new(store)`, a
// library type around another.
#include "analysis/parse/node_parts.hpp"
#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

TermId Generator::construct(TSNode n, const NodeRule& r, int depth) {
    const auto callee = field(n, r.callee);
    if (const auto arguments = field(n, r.arguments); rule(arguments) != nullptr) {
        (void)expr(arguments, depth + 1); // a literal body with a row of its own (Go, Rust)
    } else {
        for (const auto a : named(arguments)) {
            (void)expr(a, depth + 1);
        }
    }
    for (const auto c : named(n)) { // `new Repo(x) { Name = y }`
        if (const auto* ir = rule(c);
            ir != nullptr && ir->role == Role::record && !ts_node_eq(c, field(n, r.arguments))) {
            (void)expr(c, depth + 1);
        }
    }
    if (rules_.style == Style::csharp) {
        const auto type = annotation(callee, depth + 1);
        const auto term = store_.term(store_.shallow_const(type));
        if (parse::type_of(callee) == "identifier" && term.kind == TermKind::nominal &&
            solver_.is_class(term.name)) {
            const auto statics = store_.statics(term.name);
            site(callee, SiteKind::name, statics);
            const auto out = store_.fresh_var(solver_.level());
            solver_.add_call(statics, {}, out, why(n, "new"), ConstraintKind::construct);
            return out;
        }
        return type;
    }
    const auto* cr = rule(callee);
    if (cr != nullptr && cr->role == Role::member) {
        // `new api.Store()`: a class of what `api` is, which this file does not say.
        auto head = callee;
        for (const auto* hr = cr; hr != nullptr && hr->role == Role::member; hr = rule(head)) {
            head = field(head, hr->object);
        }
        const auto* hr = rule(head);
        if (hr != nullptr && hr->role == Role::identifier && lookup(text(head)) == nullptr &&
            text(callee).find_first_of(" \t\r\n?") == std::string_view::npos) {
            return store_.nominal(store_.intern(text(callee)));
        }
    }
    if (cr == nullptr || cr->role != Role::identifier) {
        (void)expr(callee, depth + 1);
        // `new Outer.Inner()`, `new Box<Store>()`: spelled as a type is.
        const bool type = classes_scope_types(rules_.style) && annotation_rule(callee) != nullptr;
        return type ? annotation(callee, depth + 1) : store_.unknown();
    }
    // `new Box<Store>()`: the explicit type arguments.
    std::vector<TermId> type_args;
    for (const auto a : named(field(n, r.type_parameters))) {
        type_args.push_back(annotation(a, depth + 1));
    }
    if (type_hides(text(callee))) {
        return store_.unknown(); // by its name, the type is that one
    }
    const auto* b = lookup(text(callee));
    if (b == nullptr) {
        // `new Store()`, Store imported
        return store_.nominal(store_.intern(text(callee)), type_args);
    }
    site(callee, SiteKind::name, b->type);
    const auto out = store_.fresh_var(solver_.level());
    solver_.add_call(b->type, type_args, out, why(n, "new"), ConstraintKind::construct);
    return out;
}

TermId Generator::wrapped_in(TSNode maker, std::string_view method, std::span<const TermId> args) {
    const auto* w = args.empty() || ts_node_is_null(maker) ? nullptr : rules_.wrapper(text(maker));
    if (w == nullptr || std::ranges::find(w->wraps, method) == w->wraps.end() ||
        lookup(text(maker)) != nullptr) {
        return kNoId;
    }
    std::vector<TermId> held;
    held.reserve(w->argument);
    while (held.size() + 1 < w->argument) {
        held.push_back(store_.unknown());
    }
    held.push_back(args.front());
    return store_.nominal(store_.intern(text(maker)), held);
}

} // namespace ulsp::analysis::types::detail
