// Functions and classes: parameters, returns, let-generalization, class
// members.
#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

void Generator::named_function(TSNode n, const NodeRule& r, int depth) {
    const auto name = field(n, r.name);
    if (ts_node_is_null(name)) {
        (void)expr(n, depth);
        return;
    }
    if (const auto receiver = field(n, r.object); !ts_node_is_null(receiver)) {
        receiver_method(n, r, receiver, depth);
        return;
    }
    TermId result = kNoId;
    const auto* nr = rule(name);
    if (nr != nullptr && nr->role == Role::member &&
        !ts_node_is_null(field(name, nr->property))) { // not half-typed Ruby `def @x`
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
    if (rules_.self_calls) {
        unowned_method(n, r, depth);
        return;
    }
    if (nr == nullptr || nr->role != Role::identifier) {
        (void)function(n, r, kNoId, depth, &result); // an object-literal method
        return;
    }
    if (!scopes_.back().names.contains(text(name))) {
        declare(text(name), {.type = store_.fresh_var(solver_.level() + 1),
                             .annotated = false,
                             .scheme = std::nullopt,
                             .arity = kNoId});
    }
    const auto x = lookup(text(name))->type;
    const auto f = function(n, r, kNoId, depth, &result);
    auto arity = last_arity_;
    if (rules_.style == Style::python &&
        std::string_view(ts_node_type(ts_node_parent(n))) == "decorated_definition") {
        arity.known = false;
    }
    equal(x, f, name, "function");
    auto scheme = solver_.generalize(x);
    // The body may have declared names: look the binding up again.
    if (auto* again = lookup(text(name)); again != nullptr && again->type == x) {
        if (!scheme.quantified.empty()) {
            again->scheme = std::move(scheme);
        }
        // A second declaration (an overload signature) leaves the count open.
        if (again->arity == kNoId) {
            again->arity = declare_arity(arity);
        } else {
            checks_.functions[again->arity].known = false;
        }
    }
    site(name, SiteKind::name, x);
    site(name, SiteKind::def_type, result);
}

Arity Generator::parameters(TSNode list, std::vector<TermId>& out, int depth) {
    Arity arity;
    const auto receiver = std::exchange(receiver_first_, kNoId);
    bool first = true;
    const auto* lr = rule(list);
    const bool one = lr != nullptr && lr->role == Role::identifier; // C# `x => x`
    std::vector<TSNode> defaults; // Kotlin's are beside the parameters, not in them
    if (rules_.bare_members && !one) {
        bool value = false;
        for (const auto& c : all(list)) {
            if (value) {
                defaults.push_back(c.node);
            }
            value = std::string_view(ts_node_type(c.node)) == "=";
        }
    }
    auto next_default = defaults.begin(); // both lists are in source order
    for (const auto c : one ? std::vector<TSNode>{list} : named(list)) {
        if (next_default != defaults.end() && ts_node_eq(c, *next_default)) {
            ++next_default;
            (void)expr(c, depth + 1);
            arity.known = false;
            continue;
        }
        const auto* r = rule(c);
        const bool structured = r != nullptr && r->role == Role::parameter;
        if (structured && r->method) {
            continue; // the instance itself (Rust `&self`): no argument binds it
        }
        // `a, b int`: one parameter per name, each of the type.
        TSNode name = c;
        std::vector<TSNode> several;
        if (structured && r->name.empty()) {
            const auto all = named(c);
            name = all.empty() ? TSNode{} : all.front(); // Python `x: int`
        } else if (structured) {
            name = field(c, r->name);
            // At most an annotation and a default sit beside one name.
            if (holds_several(c, *r,
                              (r->annotation.empty() ? 0U : 1U) + (r->value.empty() ? 0U : 1U))) {
                several = fields(c, r->name);
            }
        }
        const std::span<const TSNode> names =
            several.size() > 1 ? std::span<const TSNode>(several) : std::span(&name, 1);
        const auto p = store_.fresh_var(solver_.level());
        out.push_back(p);
        if (std::exchange(first, false) && receiver != kNoId) {
            // A method's `self`: the instance, never an argument a call passes.
            equal(p, receiver, c, "self");
            if (!ts_node_is_null(name)) {
                declare(text(name),
                        {.type = p, .annotated = true, .scheme = std::nullopt, .arity = kNoId});
                site(name, SiteKind::name, p);
            }
            continue;
        }
        if (structured) {
            const auto note = field(c, r->annotation);
            TermId annotated = kNoId;
            if (!ts_node_is_null(note)) {
                annotated = annotation(note, depth + 1);
                if (r->optional && !rules_.nullish.empty()) {
                    annotated = or_null(annotated);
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
            const bool optional = r->optional || !ts_node_is_null(field(c, r->value));
            for (std::size_t i = 0; i < names.size(); ++i) {
                const auto each = names[i];
                if (i > 0) {
                    out.push_back(annotated == kNoId ? store_.unknown() : annotated);
                }
                const auto* nr = rule(each);
                if (nr != nullptr && nr->role == Role::identifier) {
                    auto type = out.back();
                    if (rules_.agreeing_writes) { // PHP: what it is given later need not fit
                        type = open_slot();
                        write(type, annotated == kNoId ? store_.unknown() : annotated, each,
                              "parameter");
                    }
                    declare(text(each), {.type = type,
                                         .annotated = annotated != kNoId,
                                         .scheme = std::nullopt,
                                         .arity = kNoId});
                    site(each, SiteKind::name, type);
                } else if (!ts_node_is_null(each)) {
                    declare_unknown(each);
                    arity.known = false; // `...rest`, `*args`, `this`: not one positional
                }
                ++arity.max;
                arity.min += optional ? 0U : 1U;
                arity.known = arity.known && (optional || arity.min == arity.max);
            }
            continue;
        }
        if (r != nullptr && r->role == Role::identifier) {
            declare(text(c),
                    {.type = p, .annotated = false, .scheme = std::nullopt, .arity = kNoId});
            site(c, SiteKind::name, p);
            ++arity.max;
            arity.known = arity.known && ++arity.min == arity.max;
            continue;
        }
        // A rest or destructuring parameter, a keyword-only marker: its names
        // have no known type, and the count is not certain.
        declare_unknown(c);
        equal(p, store_.unknown(), c, "parameter");
        arity.known = false;
    }
    return arity;
}

std::uint32_t Generator::declare_arity(const Arity& arity) {
    checks_.functions.push_back(arity);
    return static_cast<std::uint32_t>(checks_.functions.size() - 1);
}

bool Generator::yields(TSNode body) {
    // Most bodies never spell `yield`, and the walk below visits every node of
    // one. Skipping it spends no budget steps, so it can only let a file near
    // the limit finish.
    if (ts_node_is_null(body) || text(body).find("yield") == std::string_view::npos) {
        return false;
    }
    std::vector<TSNode> pending = named(body);
    while (!pending.empty() && !cancelled()) {
        const auto node = pending.back();
        pending.pop_back();
        const std::string_view type = ts_node_type(node);
        if (type == "yield" || type == "yield_expression") { // Python, PHP
            return true;
        }
        const auto* r = rule(node);
        const auto nested_body =
            r != nullptr && r->role == Role::function ? field(node, r->body) : TSNode{};
        for (const auto child : named(node)) {
            // Defaults are evaluated here, while the nested callable's body
            // (including a lambda body) runs in a separate frame.
            if (!ts_node_eq(child, nested_body)) {
                pending.push_back(child);
            }
        }
    }
    return false;
}

void Generator::return_value(TermId value, TSNode n) {
    const auto& fn = fns_.back();
    if (fn.ignore_returns) {
        return;
    }
    if (fn.adopt_promise) {
        const auto out = store_.fresh_var(solver_.level());
        solver_.add({.kind = ConstraintKind::await_,
                     .a = value,
                     .b = out,
                     .member = 0,
                     .first = 0,
                     .count = 0,
                     .why = why(n, "return")});
        value = out;
    }
    if (slot_index_.contains(fn.result)) {
        write(fn.result, value, n, "return");
    } else if (fn.annotated) {
        flows(value, fn.result, n, "return");
    } else {
        equal(fn.result, value, n, "return");
    }
}

TermId Generator::function(TSNode n, const NodeRule& r, TermId self, int depth, TermId* result,
                           bool method) {
    solver_.enter();
    const auto type_params = push_scope(field(n, r.type_parameters));
    scopes_.back().isolated = r.isolated;
    std::vector<TermId> params;
    if (self != kNoId) {
        params.push_back(self);
        declare("self", {.type = self, .annotated = true, .scheme = std::nullopt, .arity = kNoId});
    }
    const auto arity = parameters(field(n, r.parameters), params, depth);
    for (const auto c : r.parameters.empty() ? named(n) : std::vector<TSNode>{}) {
        if (const auto* cr = rule(c); cr != nullptr && cr->role == Role::declares) {
            visit(c, depth + 1); // a parameter proves nothing of what it is given (Ruby)
        }
    }
    receiver_first_ = kNoId; // a method without parameters leaves it to no one
    // A parameter spelled outside the list (`x => x`): no type, but declared,
    // so the body never reads an outer `x` instead, and counted.
    auto counted = arity;
    for (const auto c : named(n)) {
        const auto* cr = rule(c);
        if (cr != nullptr && cr->role == Role::identifier && !ts_node_eq(c, field(n, r.name)) &&
            !ts_node_eq(c, field(n, r.body))) {
            declare_unknown(c);
            ++counted.min;
            ++counted.max;
        }
    }
    // `ret` is what the body returns; an `async` function's caller gets a
    // promise of it (TypeScript's Promise<T>, Python's Coroutine[T]).
    const auto note = field(n, r.result);
    const bool annotated = !ts_node_is_null(note);
    const auto ret =
        rules_.agreeing_writes && !annotated ? open_slot() : store_.fresh_var(solver_.level());
    bool is_async = false;
    bool generator = false;
    // Modifiers come before the function's keyword: only a named child
    // ahead of the first token can hold one (Rust's `function_modifiers`).
    bool leading = true;
    for (std::uint32_t i = 0; i < ts_node_child_count(n); ++i) {
        const auto c = ts_node_child(n, i);
        if (!ts_node_is_named(c)) {
            leading = false;
            is_async = is_async || text(c) == "async";
            generator = generator || text(c) == "*";
        } else if (leading && rule(c) == nullptr) {
            for (std::uint32_t k = 0; k < ts_node_child_count(c); ++k) {
                const auto token = ts_node_child(c, k);
                is_async = is_async || (!ts_node_is_named(token) && text(token) == "async");
            }
        }
    }
    const auto body = field(n, r.body);
    const bool yielding =
        (rules_.style == Style::python || rules_.style == Style::php) && yields(body);
    generator = generator || yielding;
    bool wrap_async = is_async && !generator;
    const auto promise = rules_.promise_type.empty() ? kNoId : store_.intern(rules_.promise_type);
    const bool adopt_promise =
        wrap_async && rules_.promise_type == "Promise"; // `return p` waits for it
    const bool spelled_promise = adopt_promise || (wrap_async && rules_.style == Style::csharp);
    if (annotated) {
        auto declared = annotation(note, depth + 1);
        // TypeScript and C# spell the promise (`Promise<T>`), Python and Rust the value.
        if (const auto& t = store_.term(declared);
            spelled_promise && t.kind == TermKind::nominal && t.name == promise && t.count == 1) {
            declared = store_.args(declared)[0];
        } else if (spelled_promise && !adopt_promise) {
            wrap_async = false; // C# `async ValueTask<T>`: what it says
        }
        equal(ret, declared, note, "result");
    }
    fns_.push_back({.result = ret,
                    .annotated = annotated,
                    .adopt_promise = adopt_promise,
                    .ignore_returns = yielding});
    const auto* br = rule(body);
    if (const auto only = br == nullptr ? TSNode{} : field(body, br->value);
        br != nullptr && br->role == Role::scope && !ts_node_is_null(only)) {
        return_value(expr(only, depth + 1), only); // Kotlin `fun f() = x`, its body `= x`
    } else if (br != nullptr && br->role == Role::scope) {
        push_scope({});
        hoist(body, 0);
        children(body, depth);
        pop_scope();
    } else if (!ts_node_is_null(body) && br != nullptr) {
        return_value(value(body, depth + 1), body); // `(x) => x + 1`, a Ruby body's last line
    } else {
        children(body, depth); // a body the rules do not name: still walked
    }
    fns_.pop_back();
    pop_scope();
    solver_.leave();
    TermId out = generator && !annotated ? store_.unknown() : ret;
    if (wrap_async) {
        const std::vector<TermId> value{ret};
        out = promise == kNoId ? store_.unknown() : store_.nominal(promise, value);
    }
    if (result != nullptr) {
        *result = out;
    }
    last_arity_ = counted;
    return method ? solver_.method(params, out, type_params) : store_.function(params, out);
}

bool Generator::alias(TSNode n, const NodeRule& r) {
    const auto body = field(n, r.body);
    if (!r.field.empty() || annotation_rule(body) == nullptr) {
        return false; // an object type: members, read like a class body
    }
    const auto name = std::string(text(field(n, r.name)));
    auto& scope = scopes_.back();
    if (scope.aliases.contains(name) || scope.pending_aliases.contains(name)) {
        return true; // hoisted already
    }
    if (ts_node_is_null(field(n, r.type_parameters))) {
        scope.pending_aliases.emplace(name, body);
    } else {
        // A generic alias is unknown: its parameters are not substituted.
        scope.aliases.emplace(name, store_.unknown());
    }
    return true;
}

void Generator::header_members(TSNode n, const NodeRule& r, Sym sym, int depth) {
    for (const auto c : named(field(n, r.parameters))) {
        const auto* pr = rule(c);
        const auto parts = named(c);
        const bool member =
            r.names.empty() || std::ranges::any_of(parts, [&](TSNode p) {
                return std::string_view(ts_node_type(p)) == r.names; // Kotlin's `val`
            });
        if (pr == nullptr || pr->role != Role::parameter || !member) {
            continue;
        }
        const auto name = field(c, pr->name);
        if (ts_node_is_null(name)) {
            continue;
        }
        const auto type = annotation(field(c, pr->annotation), depth + 1);
        solver_.klass(sym).members.insert_or_assign(store_.intern(text(name)), type);
        declare(text(name),
                {.type = type, .annotated = true, .scheme = std::nullopt, .arity = kNoId});
        site(name, SiteKind::name, type);
        site(name, SiteKind::def_type, type);
    }
}

TermId Generator::declare_self(Sym klass) {
    if (rules_.self_name.empty()) {
        return store_.unknown();
    }
    // PHP: `self` is the class, `static` the one a method was called on. In a
    // trait (or an anonymous class) neither has a name this file knows.
    const auto unknown = store_.unknown();
    const bool known = klass != kNoId;
    const auto self = known ? store_.nominal(klass) : unknown;
    const auto late = known ? store_.nominal(solver_.self_type(klass)) : unknown;
    const auto name = [&](std::string_view spelled, TermId instance, TermId statics) {
        scopes_.back().type_params.insert_or_assign(std::string(spelled), instance);
        declare(spelled, {.type = statics,
                          .annotated = true,
                          .scheme = std::nullopt,
                          .arity = kNoId,
                          .constant = true});
    };
    name("self", self, known ? store_.statics(klass) : unknown);
    name("static", late, known ? store_.statics(solver_.self_type(klass)) : unknown);
    name("parent", unknown, unknown);
    return late;
}

void Generator::klass(TSNode n, const NodeRule& r, int depth) {
    const auto name = field(n, r.name);
    if (ts_node_is_null(name)) {
        on_other_self([&] { // `object : Run { ... }`
            declare_self(kNoId);
            children(n, depth);
        });
        return;
    }
    if (rules_.self_calls) {
        open_class(n, r, depth);
        return;
    }
    if (alias(n, r)) {
        return;
    }
    const auto sym = declare_nominal(name, !ts_node_is_null(field(n, r.type_parameters)));
    if (std::string_view(ts_node_type(n)) == "interface_declaration") {
        checks_.open_classes.insert(sym); // other files can augment an interface
    }
    (void)solver_.klass(sym);
    if (!scopes_.back().names.contains(text(name))) {
        declare(text(name), {.type = store_.statics(sym),
                             .annotated = true,
                             .scheme = std::nullopt,
                             .arity = kNoId,
                             .overloaded = callable_companion(n, r)});
    }
    site(name, SiteKind::name, store_.statics(sym));
    const auto params = push_scope(field(n, r.type_parameters), solver_.klass(sym).params);
    if (auto& info = solver_.klass(sym); info.params.empty()) {
        info.params = params; // a merged redeclaration keeps the first's
    }
    if (!r.extends.empty()) {
        bases(n, r, sym, depth); // in the parameters' scope: `extends Box<T[]>`
    }
    auto& info = solver_.klass(sym);
    const auto self = rules_.self_name.empty() ? store_.nominal(sym, info.params)
                                               : declare_self(r.mixin ? kNoId : sym);
    if (instance_parameters_) {
        // Rust's `Self`: the type in an annotation, the class in `Self::new()`.
        scopes_.back().type_params.insert_or_assign("Self", self);
        declare("Self", {.type = store_.statics(sym),
                         .annotated = true,
                         .scheme = std::nullopt,
                         .arity = kNoId});
    }
    auto body = field(n, r.body);
    if (!r.field.empty() && !ts_node_is_null(body) && ts_node_type(body) != r.field) {
        // Go `struct { ... }`: the members sit in a list under the body.
        for (const auto c : named(body)) {
            if (ts_node_type(c) == r.field) {
                body = c;
                break;
            }
        }
    }
    scopes_.back().members = true;
    header_members(n, r, sym, depth);
    const auto members = named(body);
    declare_fields(members, sym);
    for (const auto m : members) {
        class_member(m, sym, self, depth + 1);
    }
    pop_scope();
}

} // namespace ulsp::analysis::types::detail
