// Declarations and assignments: names bound to values, annotations, or
// nothing known (patterns, loop variables).
#include "generator.hpp"

namespace ulsp::analysis::types::detail {

void Generator::declare_unknown(TSNode pattern, int depth) {
    if (depth > kMaxNodeDepth || cancelled()) {
        return;
    }
    const std::string_view type = ts_node_type(pattern);
    const auto* r = rule(pattern);
    if ((r != nullptr && r->role == Role::identifier) ||
        type.find("identifier") != std::string_view::npos) {
        if (ts_node_named_child_count(pattern) == 0) {
            declare(text(pattern), {.type = store_.unknown(),
                                    .annotated = true,
                                    .scheme = std::nullopt,
                                    .arity = kNoId});
            return;
        }
    }
    for (const auto c : named(pattern)) {
        declare_unknown(c, depth + 1);
    }
}

void Generator::binding(TSNode n, const NodeRule& r, int depth) {
    const auto under_local = [&] {
        const auto parent = ts_node_parent(n); // a walk down from the root
        return !ts_node_is_null(parent) && ts_node_type(parent) == r.local_under;
    };
    const bool declares = !r.assign || (!r.local_under.empty() && under_local());
    // An assignment to a name nothing declared: a global with `local_under`
    // (Lua), else a name of the current scope (Python's function locals).
    const bool global = !r.local_under.empty();
    if (!r.names.empty()) {
        TSNode names{};
        TSNode values{};
        for (const auto c : named(n)) {
            const std::string_view type = ts_node_type(c);
            if (type == r.names && ts_node_is_null(names)) {
                names = c;
            } else if (type == r.values && ts_node_is_null(values)) {
                values = c;
            }
        }
        std::vector<TermId> vs;
        for (const auto v : named(values)) {
            vs.push_back(expr(v, depth + 1));
        }
        const auto targets = named(names);
        for (std::size_t i = 0; i < targets.size(); ++i) {
            bind_target(targets[i], i < vs.size() ? vs[i] : kNoId, kNoId, declares, global,
                        depth + 1);
        }
        return;
    }
    const auto target = field(n, r.name);
    const auto note = field(n, r.annotation);
    const auto annotated = ts_node_is_null(note) ? kNoId : annotation(note, depth + 1);
    const auto value = field(n, r.value);
    if (ts_node_is_null(value)) {
        bind_target(target, kNoId, annotated, declares, global, depth + 1);
        return;
    }
    const auto* vr = rule(value);
    if (declares && annotated == kNoId && vr != nullptr && vr->role == Role::function &&
        rule(target) != nullptr && rule(target)->role == Role::identifier) {
        // `const f = (x) => x`: a let-bound function, generalized like a
        // declaration.
        const auto x = store_.fresh_var(solver_.level() + 1);
        TermId result = kNoId;
        const auto f = function(value, *vr, kNoId, depth + 1, &result);
        equal(x, f, value, "function");
        auto scheme = solver_.generalize(x);
        declare(text(target),
                {.type = x,
                 .annotated = false,
                 .scheme = scheme.quantified.empty() ? std::nullopt
                                                     : std::optional<Scheme>(std::move(scheme)),
                 .arity = declare_arity(last_arity_)});
        site(target, SiteKind::name, x);
        site(target, SiteKind::def_type, result);
        return;
    }
    bind_target(target, expr(value, depth + 1), annotated, declares, global, depth + 1);
}

void Generator::bind_target(TSNode target, TermId value, TermId annotated, bool declare_it,
                            bool global, int depth) {
    if (ts_node_is_null(target)) {
        return;
    }
    const auto* tr = rule(target);
    if (tr != nullptr && tr->role == Role::identifier) {
        const auto name = text(target);
        auto* existing = declare_it ? nullptr : lookup(name);
        if (existing != nullptr) {
            if (existing->arity != kNoId) {
                // Rebound: a call may reach another function, even one made
                // before (Python runs a function's body when it is called).
                checks_.functions[existing->arity].known = false;
            }
            if (value != kNoId) {
                if (existing->annotated) {
                    flows(value, existing->type, target, "assignment");
                } else {
                    equal(existing->type, value, target, "assignment");
                }
            }
            site(target, SiteKind::name, existing->type);
            return;
        }
        const auto x = store_.fresh_var(solver_.level());
        if (annotated != kNoId) {
            equal(x, annotated, target, "annotation");
            if (value != kNoId) {
                flows(value, x, target, "binding");
            }
        } else if (value != kNoId) {
            equal(x, value, target, "binding");
        }
        const Binding b{
            .type = x, .annotated = annotated != kNoId, .scheme = std::nullopt, .arity = kNoId};
        if (declare_it || !global) {
            declare(name, b);
        } else {
            scopes_.front().names.insert_or_assign(std::string(name), b);
        }
        site(target, SiteKind::name, x);
        site(target, SiteKind::def_type, x);
        if (annotated == kNoId) {
            site(target, SiteKind::declared, x);
        }
        return;
    }
    if (tr != nullptr && tr->role == Role::member) {
        const auto object = expr(field(target, tr->object), depth + 1);
        const auto property = field(target, tr->property);
        const auto name = store_.intern(text(property));
        if (value != kNoId) {
            solver_.add({.kind = ConstraintKind::member_write,
                         .a = object,
                         .b = value,
                         .member = name,
                         .first = 0,
                         .count = 0,
                         .why = why(target, "member.write")});
        }
        const auto read = store_.fresh_var(solver_.level());
        solver_.add({.kind = ConstraintKind::member_read,
                     .a = object,
                     .b = read,
                     .member = name,
                     .first = 0,
                     .count = 0,
                     .why = why(target, "member")});
        site(property, SiteKind::receiver, object);
        site(property, SiteKind::member, read);
        return;
    }
    // A pattern (destructuring, `a, b = ...`): its names, declared or
    // assigned, have no known type from here on.
    declare_unknown(target, depth);
}

} // namespace ulsp::analysis::types::detail
