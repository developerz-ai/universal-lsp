// Functions and classes: parameters, returns, let-generalization, class
// members.
#include "generator.hpp"

namespace ulsp::analysis::types::detail {

void Generator::named_function(TSNode n, const NodeRule& r, int depth) {
    const auto name = field(n, r.name);
    if (ts_node_is_null(name)) {
        (void)expr(n, depth);
        return;
    }
    TermId result = kNoId;
    const auto* nr = rule(name);
    if (nr != nullptr && nr->role == Role::member) {
        // `function M.add()`, `function Account:deposit()`: a member write.
        const auto object_node = field(name, nr->object);
        const auto object = expr(object_node, depth + 1);
        const auto property = field(name, nr->property);
        const auto self = nr->method ? self_of(object_node, object) : kNoId;
        const auto f = function(n, r, self, depth, &result);
        solver_.add({.kind = ConstraintKind::member_write,
                     .a = object,
                     .b = f,
                     .member = store_.intern(text(property)),
                     .first = 0,
                     .count = 0,
                     .why = why(name, "function")});
        site(property, SiteKind::name, f);
        site(property, SiteKind::def_type, result);
        return;
    }
    if (nr == nullptr || nr->role != Role::identifier) {
        (void)function(n, r, kNoId, depth, &result); // an object-literal method
        return;
    }
    if (!scopes_.back().names.contains(text(name))) {
        declare(text(name), {.type = store_.fresh_var(solver_.level() + 1),
                             .annotated = false,
                             .scheme = std::nullopt});
    }
    const auto x = lookup(text(name))->type;
    const auto f = function(n, r, kNoId, depth, &result);
    equal(x, f, name, "function");
    auto scheme = solver_.generalize(x);
    // The body may have declared names: look the binding up again.
    if (auto* again = lookup(text(name));
        again != nullptr && again->type == x && !scheme.quantified.empty()) {
        again->scheme = std::move(scheme);
    }
    site(name, SiteKind::name, x);
    site(name, SiteKind::def_type, result);
}

void Generator::parameters(TSNode list, std::vector<TermId>& out, int depth) {
    for (const auto c : named(list)) {
        const auto* r = rule(c);
        const auto p = store_.fresh_var(solver_.level());
        out.push_back(p);
        TSNode name = c;
        if (r != nullptr && r->role == Role::parameter) {
            name = r->name.empty() ? c : field(c, r->name);
            const auto note = field(c, r->annotation);
            TermId annotated = kNoId;
            if (!ts_node_is_null(note)) {
                annotated = annotation(note, depth + 1);
                if (r->optional && !rules_.nullish.empty()) {
                    const std::vector<TermId> both{annotated, store_.prim(rules_.nullish.front())};
                    annotated = store_.union_of(both);
                }
                equal(p, annotated, note, "parameter");
            }
            if (const auto value = field(c, r->value); !ts_node_is_null(value)) {
                const auto v = expr(value, depth + 1);
                if (annotated != kNoId) {
                    flows(v, p, value, "default");
                } else {
                    equal(p, v, value, "default");
                }
            }
            const auto* nr = rule(name);
            if (nr != nullptr && nr->role == Role::identifier) {
                declare(text(name),
                        {.type = p, .annotated = annotated != kNoId, .scheme = std::nullopt});
                site(name, SiteKind::name, p);
            } else if (!ts_node_is_null(name)) {
                declare_unknown(name, depth);
            }
            continue;
        }
        if (r != nullptr && r->role == Role::identifier) {
            declare(text(c), {.type = p, .annotated = false, .scheme = std::nullopt});
            site(c, SiteKind::name, p);
            continue;
        }
        // A rest or destructuring parameter: its names have no known type.
        declare_unknown(c, depth);
        equal(p, store_.unknown(), c, "parameter");
    }
}

TermId Generator::function(TSNode n, const NodeRule& r, TermId self, int depth, TermId* result) {
    solver_.enter();
    push_scope(field(n, r.type_parameters));
    std::vector<TermId> params;
    if (self != kNoId) {
        params.push_back(self);
        declare("self", {.type = self, .annotated = true, .scheme = std::nullopt});
    }
    parameters(field(n, r.parameters), params, depth);
    // A parameter spelled outside the list (`x => x`): no type, but declared,
    // so the body never reads an outer `x` instead.
    for (const auto c : named(n)) {
        const auto* cr = rule(c);
        if (cr != nullptr && cr->role == Role::identifier && !ts_node_eq(c, field(n, r.name)) &&
            !ts_node_eq(c, field(n, r.body))) {
            declare_unknown(c, depth);
        }
    }
    const auto ret = store_.fresh_var(solver_.level());
    const auto note = field(n, r.result);
    const bool annotated = !ts_node_is_null(note);
    if (annotated) {
        equal(ret, annotation(note, depth + 1), note, "result");
    }
    fns_.push_back({.result = ret, .annotated = annotated});
    const auto body = field(n, r.body);
    const auto* br = rule(body);
    if (br != nullptr && br->role == Role::scope) {
        push_scope({});
        hoist(body, 0);
        children(body, depth);
        pop_scope();
    } else if (!ts_node_is_null(body) && br != nullptr) {
        const auto v = expr(body, depth + 1); // `(x) => x + 1`
        if (annotated) {
            flows(v, ret, body, "return");
        } else {
            equal(ret, v, body, "return");
        }
    } else {
        children(body, depth); // a body the rules do not name: still walked
    }
    fns_.pop_back();
    pop_scope();
    solver_.leave();
    if (result != nullptr) {
        *result = ret;
    }
    return store_.function(params, ret);
}

void Generator::klass(TSNode n, const NodeRule& r, int depth) {
    const auto name = field(n, r.name);
    if (ts_node_is_null(name)) {
        children(n, depth);
        return;
    }
    const auto sym = store_.intern(text(name));
    (void)solver_.klass(sym);
    if (!r.extends.empty()) {
        // The base clause sits at most two levels down (`class_heritage >
        // extends_clause`); its `value` (or first named child) is the base.
        std::vector<TSNode> frontier{n};
        for (int level = 0; level < 2; ++level) {
            std::vector<TSNode> next;
            for (const auto f : frontier) {
                for (const auto c : named(f)) {
                    if (std::string_view(ts_node_type(c)) != r.extends) {
                        next.push_back(c);
                        continue;
                    }
                    auto base = field(c, "value");
                    if (ts_node_is_null(base)) {
                        const auto all = named(c);
                        base = all.empty() ? TSNode{} : all.front();
                    }
                    if (!ts_node_is_null(base)) {
                        solver_.klass(sym).bases.push_back(store_.intern(text(base)));
                    }
                }
            }
            frontier = std::move(next);
        }
    }
    if (!lookup(text(name))) {
        declare(text(name),
                {.type = store_.statics(sym), .annotated = true, .scheme = std::nullopt});
    }
    site(name, SiteKind::name, store_.statics(sym));
    push_scope(field(n, r.type_parameters));
    for (const auto m : named(field(n, r.body))) {
        class_member(m, sym, depth + 1);
    }
    pop_scope();
}

void Generator::class_member(TSNode m, Sym klass, int depth) {
    const auto* r = rule(m);
    if (r == nullptr || (r->role != Role::field && r->role != Role::function)) {
        visit(m, depth);
        return;
    }
    bool is_static = false;
    for (std::uint32_t i = 0; !r->modifier.empty() && i < ts_node_child_count(m); ++i) {
        is_static = is_static || text(ts_node_child(m, i)) == r->modifier;
    }
    const auto name = field(m, r->name);
    if (ts_node_is_null(name)) {
        visit(m, depth);
        return;
    }
    const auto member = store_.intern(text(name));
    auto slot_of = [&] {
        auto& info = solver_.klass(klass);
        auto& slots = is_static ? info.statics : info.members;
        const auto it = slots.find(member);
        if (it != slots.end()) {
            return it->second;
        }
        const auto fresh = store_.fresh_var(0); // a member slot outlives any function
        slots.emplace(member, fresh);
        return fresh;
    };
    self_.push_back(is_static ? store_.statics(klass) : store_.nominal(klass));
    if (r->role == Role::field) {
        const auto slot = slot_of();
        const auto note = field(m, r->annotation);
        const bool annotated = !ts_node_is_null(note);
        if (annotated) {
            equal(slot, annotation(note, depth + 1), note, "class.field");
        }
        if (const auto value = field(m, r->value); !ts_node_is_null(value)) {
            const auto v = expr(value, depth + 1);
            if (annotated) {
                flows(v, slot, value, "class.field");
            } else {
                equal(slot, v, value, "class.field");
            }
        }
        site(name, SiteKind::name, slot);
        site(name, SiteKind::def_type, slot);
    } else {
        TermId result = kNoId;
        const auto f = function(m, *r, kNoId, depth, &result);
        if (text(name) != "constructor") {
            equal(slot_of(), f, name, "class.method");
        }
        site(name, SiteKind::name, f);
        site(name, SiteKind::def_type, result);
    }
    self_.pop_back();
}

} // namespace ulsp::analysis::types::detail
