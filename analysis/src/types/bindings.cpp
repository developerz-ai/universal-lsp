// Declarations and assignments: names bound to values, annotations, or
// nothing known (patterns, loop variables).
#include "analysis/parse/parent_cache.hpp"
#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

void Generator::declare_unknown(TSNode pattern) {
    // Iterative: a name too deep to declare would be read as an outer one's.
    std::vector<TSNode> pending;
    if (!ts_node_is_null(pattern)) {
        pending.push_back(pattern);
    }
    while (!pending.empty() && !cancelled()) {
        const auto n = pending.back();
        pending.pop_back();
        const std::string_view type = ts_node_type(n);
        const auto* r = rule(n);
        const bool name = r != nullptr && r->role == Role::identifier;
        if (name || (type.find("identifier") != std::string_view::npos &&
                     ts_node_named_child_count(n) == 0)) {
            declare(text(n), {.type = store_.unknown(),
                              .annotated = true,
                              .scheme = std::nullopt,
                              .arity = kNoId});
            continue;
        }
        const auto inner = named(n);
        pending.insert(pending.end(), inner.rbegin(), inner.rend());
    }
}

std::vector<TSNode> Generator::declarators(TSNode n, const NodeRule& r) {
    std::vector<TSNode> out;
    if (!index_.declarator_rows() || r.names.empty() || !r.values.empty()) {
        return out;
    }
    const auto cut = r.names.rfind('/'); // C# `variable_declaration/variable_declarator`
    const bool below = cut != std::string::npos;
    const auto names = std::string_view(r.names).substr(below ? cut + 1 : 0);
    for (const auto c : named(below ? part(n, std::string_view(r.names).substr(0, cut)) : n)) {
        const auto* cr = rule(c);
        if (ts_node_type(c) == names && cr != nullptr && cr->role == Role::binding) {
            out.push_back(c);
        }
    }
    return out;
}

TermId Generator::binding(TSNode n, const NodeRule& r, int depth, TermId inherited) {
    if (const auto name = factory_class(n); !ts_node_is_null(name)) {
        // `Point = Struct.new(:x) do ... end`: a class, its body another file's
        // business as much as this one's.
        const auto sym = declare_nominal(text(name), ts_node_start_byte(name));
        bodies_.push_back({.klass = sym, .self = store_.unknown()});
        self_.push_back(store_.unknown());
        (void)expr(field(n, r.value), depth + 1);
        self_.pop_back();
        bodies_.pop_back();
        site(name, SiteKind::name, store_.statics(sym));
        return store_.statics(sym);
    }
    const auto under_local = [&] {
        const auto parent = parse::parent_of(n);
        return !ts_node_is_null(parent) && ts_node_type(parent) == r.local_under;
    };
    const bool declares = !r.assign || (!r.local_under.empty() && under_local());
    // An assignment to a name nothing declared: a global with `local_under`
    // (Lua), else a name of the current scope (Python's function locals).
    const bool global = !r.local_under.empty();
    if (const auto each = declarators(n, r); !each.empty()) {
        // `Store a = x, b;`: one type, a declarator per name. An opaque type
        // (`var`) is no annotation: the value's type is the name's.
        const auto note = field(n, r.annotation);
        const bool opaque = std::ranges::find(rules_.opaque, text(note)) != rules_.opaque.end();
        const auto type =
            ts_node_is_null(note) || opaque ? store_.unknown() : annotation(note, depth + 1);
        for (const auto c : each) {
            (void)binding(c, *rule(c), depth + 1, opaque ? kNoId : type);
        }
        return store_.unknown();
    }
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
            (void)bind_target(targets[i], i < vs.size() ? vs[i] : kNoId, kNoId, declares, global,
                              depth + 1);
        }
        return store_.unknown();
    }
    if (index_.wrapping_declarators() && r.value.empty()) {
        declarations(n, r, depth); // C: `Store *a = x, b[3];`
        return store_.unknown();
    }
    if (const auto each = side_by_side(n, r); !each.empty()) {
        for (const auto& d : each) { // a pattern for a name: its names, unknown
            const auto held = ts_node_is_null(d.note) ? kNoId : annotation(d.note, depth + 1);
            const auto v = ts_node_is_null(d.value) ? kNoId : expr(d.value, depth + 1);
            (void)bind_target(ts_node_is_null(d.name) ? d.whole : d.name, v, held, declares, global,
                              depth + 1);
        }
        return store_.unknown();
    }
    const auto target = field(n, r.name);
    const auto note = field(n, r.annotation);
    const auto annotated = inherited != kNoId      ? inherited
                           : ts_node_is_null(note) ? documented(n, "type", depth)
                                                   : annotation(note, depth + 1);
    const auto value = field(n, r.value);
    if (ts_node_is_null(target)) { // `var (x, y) = f()`: a pattern, its row says
        children(n, depth);
        return store_.unknown();
    }
    const std::uint32_t beside =
        (ts_node_is_null(note) ? 0U : 1U) + (ts_node_is_null(value) ? 0U : 1U);
    if (const auto all = holds_several(n, r, beside) ? fields(n, r.name) : std::vector<TSNode>{};
        all.size() > 1) {
        // `var a, b Store`: each name has the type; values are not paired.
        (void)expr(value, depth + 1);
        for (const auto name : all) {
            (void)bind_target(name, kNoId, annotated == kNoId ? store_.unknown() : annotated,
                              declares, global, depth + 1);
        }
        return store_.unknown();
    }
    if (ts_node_is_null(value)) {
        // PHP `static $x;`, `public $x;`: null until the first write, which
        // every write after it agrees with.
        const auto initial = rules_.agreeing_writes && annotated == kNoId ? nil() : kNoId;
        (void)bind_target(target, initial, annotated, declares, global, depth + 1);
        return store_.unknown();
    }
    if (rules_.agreeing_writes) {
        auto written = expr(value, depth + 1);
        const bool compound = !r.operators.empty();
        if (compound &&
            std::ranges::find(r.operators, text(field(n, r.field))) == r.operators.end()) {
            written = store_.unknown(); // `total += 1`: what `+` gives
        }
        const auto held = bind_target(target, written, annotated, declares, global, depth + 1);
        return compound && held != kNoId ? held : written; // `@store ||= v` is what it holds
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
        return store_.unknown();
    }
    (void)bind_target(target, expr(value, depth + 1), annotated, declares, global, depth + 1);
    return store_.unknown();
}

TermId Generator::write_name(TSNode target, TermId value, TermId annotated, bool constant) {
    const auto name = text(target);
    if (constant && !rules_.nested_types.empty()) {
        const auto it =
            constants_.find(type_path(name, owners_.empty() ? std::string_view{} : owners_.back()));
        if (it != constants_.end()) { // not in a method's body, where none is assigned
            const bool first = slots_[slot_index_.find(it->second)->second].values.empty();
            write(it->second, value, target, "assignment");
            site(target, SiteKind::name, it->second);
            if (first) {
                site(target, SiteKind::def_type, it->second);
                site(target, SiteKind::declared, it->second);
            }
            return it->second;
        }
    }
    if (const auto* existing = lookup(name); existing != nullptr) {
        write(existing->type, value, target, "assignment");
        site(target, SiteKind::name, existing->type);
        return existing->type;
    }
    const auto type = annotated == kNoId ? open_slot() : annotated;
    write(type, value, target, "assignment");
    declare(name, {.type = type,
                   .annotated = true,
                   .scheme = std::nullopt,
                   .arity = kNoId,
                   .constant = constant});
    site(target, SiteKind::name, type);
    site(target, SiteKind::def_type, type);
    if (annotated == kNoId) {
        site(target, SiteKind::declared, type);
    }
    return type;
}

TermId Generator::bind_target(TSNode target, TermId value, TermId annotated, bool declare_it,
                              bool global, int depth) {
    if (ts_node_is_null(target)) {
        return kNoId;
    }
    const auto* tr = rule(target);
    if (rules_.agreeing_writes) {
        if (tr != nullptr && tr->role == Role::identifier) {
            return write_name(target, value, annotated, tr->constant);
        }
        if (tr != nullptr && tr->role == Role::member && tr->object.empty()) {
            const auto variable = own_variable(target);
            if (variable != kNoId) {
                write(variable, value, target, "member.write");
                site(target, SiteKind::name, variable);
                site(target, SiteKind::def_type, variable);
            } else if (!bodies_.empty()) { // in a block: whose variable is not known
                for (const bool is_static : {false, true}) {
                    write(member_slot(bodies_.back().klass, text(target), is_static),
                          store_.unknown(), target, "member.write");
                }
            }
            return variable;
        }
        if (tr != nullptr && tr->role == Role::declares) {
            overwrite_unknown(target, depth); // `a, @b = pair`
        } else {
            (void)expr(target, depth + 1); // `item.price = 1`, `list[0] = 1`
        }
        return kNoId;
    }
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
            return kNoId;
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
        return kNoId;
    }
    if (tr != nullptr && tr->role == Role::member) {
        const auto object = expr(field(target, tr->object), depth + 1);
        const auto property = field(target, tr->property);
        const auto name = store_.intern(text(property));
        if (const auto written = annotated != kNoId ? annotated : value; written != kNoId) {
            solver_.add({.kind = ConstraintKind::member_write,
                         .a = object,
                         .b = written,
                         .member = name,
                         .first = annotated != kNoId ? 1U : 0U,
                         .count = 0,
                         .why = why(target, "member.write")});
        }
        const auto read = store_.fresh_var(solver_.level());
        solver_.add_read(object, name, read, why(target, "member"));
        site(property, SiteKind::receiver, object);
        site(property, SiteKind::member, read);
        return kNoId;
    }
    // `list[0] = 1`, Swift's `lines[0] = l` (a call node): an element of what is
    // read, no pattern; declaring its names would hide `list` and `0`'s own.
    if (tr != nullptr && (tr->role == Role::index || tr->role == Role::call)) {
        (void)expr(target, depth + 1);
        return kNoId;
    }
    // A pattern (destructuring, `a, b = ...`): its names, declared or
    // assigned, have no known type from here on.
    declare_unknown(target);
    return kNoId;
}

void Generator::comprehension(TSNode n, const NodeRule& r, int depth) {
    const auto body = field(n, "body");
    const auto clauses = named(n);
    const auto loop = [&](TSNode clause) {
        return std::string_view(ts_node_type(clause)) == r.names;
    };
    const auto iterable = [&](TSNode clause) {
        const auto target = field(clause, r.name);
        for (const auto part : named(clause)) {
            if (!ts_node_eq(part, target)) {
                visit(part, depth + 2);
            }
        }
    };
    const auto first = std::ranges::find_if(clauses, loop);
    if (first == clauses.end()) {
        visit(body, depth + 1);
        return;
    }

    // Only the first iterable runs outside the scope. Even later loop targets
    // shadow outer names throughout the entire comprehension scope.
    iterable(*first);
    push_scope({});
    for (const auto clause : clauses) {
        if (loop(clause)) {
            declare_unknown(field(clause, r.name));
        }
    }
    for (const auto clause : clauses) {
        if (ts_node_eq(clause, *first) || ts_node_eq(clause, body)) {
            continue;
        }
        if (loop(clause)) {
            iterable(clause);
        } else {
            visit(clause, depth + 1);
        }
    }
    visit(body, depth + 1);
    pop_scope();
}

void Generator::scope(TSNode n, const NodeRule& r, int depth) {
    // The node's own `name` is declared once `value` has been read: Go's
    // `switch v := v.(type)` reads the outer `v`, and after an initializer
    // (`switch v := make(); x := v.(type)`) the one it bound. With `body`,
    // what follows the body is read after the scope closes (Java's `catch`
    // and `finally` never see a resource).
    const auto value = field(n, r.value);
    const auto last = field(n, r.body);
    const auto own = r.names.empty() ? field(n, r.name) : TSNode{};
    // A block given to a call in a class body runs on whatever that call says.
    const bool other_self = rules_.self_calls && fns_.empty() && !self_.empty();
    if (other_self) {
        self_.push_back(store_.unknown());
    }
    push_scope({});
    if (!r.names.empty()) {
        for (const auto c : named(n)) {
            if (std::string_view(ts_node_type(c)) == r.names) {
                declare_unknown(field(c, r.name));
            }
        }
    }
    hoist(n, 0);
    if (ts_node_is_null(last) && ts_node_is_null(own)) {
        children(n, depth);
        pop_scope();
        if (other_self) {
            self_.pop_back();
        }
        return;
    }
    bool pending = !ts_node_is_null(own);
    if (pending && ts_node_is_null(value)) {
        declare_unknown(own);
        pending = false;
    }
    std::vector<TSNode> after;
    bool inside = true;
    for (const auto c : named(n)) {
        if (ts_node_eq(c, own)) {
            continue;
        }
        if (inside) {
            visit(c, depth + 1);
        } else {
            after.push_back(c);
        }
        if (pending && ts_node_eq(c, value)) {
            declare_unknown(own);
            pending = false;
        }
        inside = inside && !ts_node_eq(c, last);
    }
    pop_scope();
    for (const auto c : after) {
        visit(c, depth + 1);
    }
}

void Generator::declares(TSNode n, const NodeRule& r, int depth) {
    if (preprocessed(n, r, depth)) {
        return;
    }
    if (!r.present.empty()) {
        condition_bindings(n, r, depth);
        return;
    }
    const auto target = field(n, r.name);
    const auto note = field(n, r.annotation);
    const auto value = field(n, r.value);
    const auto body = field(n, r.body);
    // `if let a = x, let b = y` (Swift): the field may hold more names.
    const auto more = fields(n, r.name);
    const auto listed = [&](TSNode c) {
        return std::string_view(ts_node_type(c)) == r.names ||
               (!ts_node_eq(c, target) &&
                std::ranges::any_of(more, [&](TSNode m) { return ts_node_eq(c, m); }));
    };
    const auto part = [&](TSNode c) {
        return ts_node_eq(c, target) || ts_node_eq(c, note) || ts_node_eq(c, value);
    };
    // `value` (a loop's iterable, a pattern's subject) is read before the
    // names exist: `for (Store item : item)` reads the outer `item`.
    if (!ts_node_is_null(value)) {
        visit(value, depth + 1);
    }
    // With `body`, the names are in force there only, in a scope of its own;
    // whatever else the node holds is read outside it. An empty body may be no
    // node at all (Kotlin `catch (e: E) { }`): the names still end here.
    const bool scoped = !r.body.empty();
    if (scoped) {
        for (const auto c : named(n)) {
            if (!part(c) && !listed(c) && !ts_node_eq(c, body)) {
                visit(c, depth + 1);
            }
        }
        push_scope({});
    }
    if (r.assign) {
        // `for x in all`, `rescue => e`: names of the scope around, written to.
        if (ts_node_is_null(target)) {
            overwrite_unknown(n, depth);
            return;
        }
        overwrite_unknown(target, depth);
        for (const auto c : named(n)) {
            if (!part(c)) {
                visit(c, depth + 1);
            }
        }
        return;
    }
    const auto* tr = rule(target);
    if (!ts_node_is_null(note) && tr != nullptr && tr->role == Role::identifier) {
        // `for (Store each : all)`: the name has the type it is declared with.
        (void)bind_target(target, kNoId, annotation(note, depth + 1), true, false, depth + 1);
    } else if (!ts_node_is_null(target)) {
        declare_unknown(target);
    }
    for (const auto c : named(n)) {
        if (listed(c)) {
            declare_unknown(c);
        } else if (scoped ? ts_node_eq(c, body) : !part(c)) {
            visit(c, depth + 1);
        }
    }
    if (scoped) {
        pop_scope();
    }
}

} // namespace ulsp::analysis::types::detail
