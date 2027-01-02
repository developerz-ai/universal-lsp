// Class members: fields, methods, Python's class-level bindings, TypeScript's
// parameter properties and accessors. Decorated definitions: decorators.cpp.
#include "analysis/parse/children.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "generator.hpp"
#include "go_types.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::analysis::types::detail {

TermId slot(Solver& solver, Sym klass, Sym member, bool is_static) {
    auto& info = solver.klass(klass);
    auto& slots = is_static ? info.statics : info.members;
    info.of_objects.erase(member); // its body declares it
    if (const auto it = slots.find(member); it != slots.end()) {
        return it->second;
    }
    const auto fresh = solver.store().fresh_var(0); // a member slot outlives any function
    slots.emplace(member, fresh);
    return fresh;
}

namespace {

/// A declared field's slot. A static one (`static int n`) is one slot read
/// both ways: `A.n` through the class, `n` and `a.n` through an instance.
TermId field_slot(Solver& solver, Sym klass, Sym member, bool is_static) {
    const auto s = slot(solver, klass, member, is_static);
    if (is_static) {
        solver.klass(klass).members.emplace(member, s);
    }
    return s;
}

/// A member's name as reads spell it: `run` for `run`, `'run'` and
/// `['run']`; empty for a computed name (`[Symbol.iterator]`).
std::string_view member_name(std::string_view spelled) {
    auto quoted = [](std::string_view s) {
        return s.size() >= 2 && (s.front() == '\'' || s.front() == '"') && s.back() == s.front();
    };
    if (spelled.size() >= 2 && spelled.front() == '[' && spelled.back() == ']') {
        // `['run']` is `run`; `[key]` names whatever `key` holds: unknown.
        spelled = spelled.substr(1, spelled.size() - 2);
        if (!quoted(spelled)) {
            return {};
        }
    }
    if (quoted(spelled)) {
        spelled = spelled.substr(1, spelled.size() - 2);
    }
    const bool plain = !spelled.empty() && std::ranges::all_of(spelled, [](char c) {
        return std::isalnum(static_cast<unsigned char>(c)) != 0 || c == '_' || c == '$' || c == '#';
    });
    return plain ? spelled : std::string_view{};
}

/// `= x`, read once when the instance is made; C#'s `=> x` is read each time.
bool assigned(TSNode value) {
    if (ts_node_is_null(value)) {
        return false;
    }
    std::string_view before;
    for (const TSNode child : parse::children(parse::parent_of(value))) {
        if (ts_node_eq(child, value)) {
            break;
        }
        before = ts_node_is_extra(child) ? before : ts_node_type(child); // `= /* note */ x`
    }
    return before == "=";
}

} // namespace

void Generator::class_member(TSNode m, Sym klass, TermId self, int depth) {
    const auto* r = rule(m);
    if (r != nullptr && r->role == Role::binding) {
        self_.push_back(self);
        class_binding(m, *r, klass, depth);
        self_.pop_back();
        return;
    }
    if (r == nullptr) {
        // `limit: int = 10` sits in an expression statement (Python).
        bool bound = false;
        for (const auto c : named(m)) {
            if (const auto* cr = rule(c); cr != nullptr && cr->role == Role::binding) {
                class_binding(c, *cr, klass, depth + 1);
                bound = true;
            }
        }
        if (bound || wrapped_member(m, klass, self, depth)) {
            return;
        }
    }
    if (r != nullptr && r->role == Role::function) {
        if (const auto on = field(m, r->object); !ts_node_is_null(on)) {
            receiver_method(m, *r, on, depth); // Kotlin `fun Store.size()`: no member of this one
            return;
        }
    }
    if (r != nullptr && r->role == Role::field && index_.wrapping_declarators()) {
        declarator_members(m, *r, klass, self, depth); // C `int x, *next;`
        return;
    }
    const auto name = r == nullptr ? TSNode{} : field(m, r->name);
    const auto spelled = member_name(text(name));
    if (r == nullptr || (r->role != Role::field && r->role != Role::function) || spelled.empty()) {
        // An index signature, a static block, a computed name: a missing one is no diagnostic.
        checks_.open_classes.insert(klass);
        with_header(r != nullptr && r->role == Role::scope ? m : TSNode{},
                    [&] { visit(m, depth); });
        return;
    }
    const bool is_static =
        (index_.instance_parameters() && r->role == Role::function && !takes_instance(m, *r)) ||
        modified(m, r->modifier);
    std::string_view accessor;
    for (const TSNode c : parse::children(m)) {
        if (!ts_node_is_named(c) && (text(c) == "get" || text(c) == "set")) {
            accessor = text(c); // `get size()`: reading `size` calls it
        }
    }
    const auto member = store_.intern(spelled);
    self_.push_back(is_static ? store_.statics(klass) : self);
    if (r->role == Role::field) {
        const auto s = slot(solver_, klass, member, is_static);
        solver_.doubts().open_member(s, klass, member);
        solver_.doubts().below.erase(store_.term(s).name);
        // TypeScript `title?: string`: an object may have none, read as undefined.
        member_value(s, field(m, r->annotation), field(m, r->value), depth, optional(m, *r),
                     documented(m, "type", depth));
        site(name, SiteKind::name, s);
        site(name, SiteKind::def_type, s);
        GoTypes(*this).beside(m, *r, klass, s);
        self_.pop_back();
        return;
    }
    TermId result = kNoId;
    if (r->method && !is_static) {
        receiver_first_ = self; // Python: `def find(self, ...)`
    }
    auto f = function(m, *r, kNoId, depth, &result);
    if (r->method && !is_static) {
        // `c.pick(1, 's')`: the call passes `c` itself; arguments bind from
        // the second parameter.
        const auto all = store_.args(f);
        const std::vector<TermId> rest(all.begin() + (all.size() > 1 ? 1 : 0), all.end() - 1);
        f = store_.function(rest, all.back(), store_.term(f).name);
    }
    const bool constructor = spelled == "constructor";
    if (constructor) {
        parameter_properties(m, *r, klass, f);
    } else if (accessor == "get") {
        equal(slot(solver_, klass, member, is_static), result, name, "class.getter");
    } else if (accessor == "set") {
        (void)slot(solver_, klass, member, is_static); // a member, its type the getter's
    } else {
        const bool several = script() && solver_.klass(klass).has_several(member, is_static);
        equal(slot(solver_, klass, member, is_static), several ? store_.unknown() : f, name,
              "class.method");
    }
    if (!constructor && accessor.empty()) {
        const auto key = method_key(klass, is_static, member);
        const auto [it, fresh] = checks_.methods.emplace(key, last_arity_);
        if (!fresh) {
            it->second.known = false; // an overload: the count is not one
            if (overloads_functions(rules_.style)) {
                solver_.klass(klass).several.insert(member);
            }
        }
        if (!last_arity_.known && script() && !is_static) {
            solver_.klass(klass).uncounted.insert(member);
        }
    }
    for (const auto c :
         index_.property_parameters() ? named(field(m, r->parameters)) : std::vector<TSNode>{}) {
        const auto* pr = rule(c);
        const auto property = pr == nullptr || pr->role != Role::parameter
                                  ? TSNode{}
                                  : field(c, pr->property); // PHP `private Repo $repo`
        if (!ts_node_is_null(property)) {
            const auto s = slot(solver_, klass, property_symbol(text(property)), false);
            member_value(s, field(c, pr->annotation), TSNode{}, depth);
            site(property, SiteKind::def_type, s);
        }
    }
    site(name, SiteKind::name, f);
    site(name, SiteKind::def_type, result);
    self_.pop_back();
}

void Generator::parameter_properties(TSNode m, const NodeRule& r, Sym klass, TermId f) {
    // `constructor(private repo: Repo)`: a parameter with a modifier is also
    // a member. Anything beside its own fields and punctuation is one.
    const auto params = store_.args(f);
    const auto list = named(field(m, r.parameters));
    for (std::size_t i = 0; i < list.size() && i + 1 < params.size(); ++i) {
        const auto* pr = rule(list[i]);
        if (pr == nullptr || pr->role != Role::parameter) {
            continue;
        }
        const auto name = field(list[i], pr->name);
        bool modified = false;
        for (const TSNode c : parse::children(list[i])) {
            const auto t = text(c);
            const bool own = ts_node_eq(c, name) || ts_node_eq(c, field(list[i], pr->annotation)) ||
                             ts_node_eq(c, field(list[i], pr->value));
            modified = modified || (!own && t != "?" && t != "=" && t != ":");
        }
        const auto* nr = rule(name);
        if (modified && nr != nullptr && nr->role == Role::identifier) {
            const auto s = slot(solver_, klass, store_.intern(text(name)), false);
            equal(s, params[i], name, "class.parameter");
            site(name, SiteKind::def_type, params[i]);
            if (!ts_node_is_null(field(list[i], pr->annotation))) {
                solver_.declare_member(s);
            }
        }
    }
}

void Generator::member_value(TermId slot, TSNode note, TSNode value, int depth, bool absent,
                             TermId said) {
    const bool annotated = !ts_node_is_null(note) || said != kNoId;
    if (annotated) {
        const auto declared = said != kNoId ? said : annotation(note, depth + 1);
        equal(slot, absent && !rules_.nullish.empty() ? or_null(declared) : declared, note,
              "class.field");
    }
    // `store = new Store()` declares a `Store` where a class lists its members.
    if (annotated || (rules_.closed_classes && !ts_node_is_null(value))) {
        solver_.declare_member(slot);
    } else if (rules_.closed_classes) {
        solver_.doubts().bare.insert(store_.term(slot).name);
    }
    if (!ts_node_is_null(value)) {
        const bool lasts = !annotated && (rules_.closed_classes || !script()); // `repo = repo`
        const auto v = lasts ? held_value(value, depth + 1) : expr(value, depth + 1);
        if (annotated) {
            flows(v, slot, value, "class.field");
        } else {
            equal(slot, v, value, "class.field");
        }
    }
}

bool Generator::takes_instance(TSNode m, const NodeRule& r) {
    return std::ranges::any_of(named(field(m, r.parameters)), [this](TSNode p) {
        const auto* pr = rule(p);
        return pr != nullptr && pr->role == Role::parameter && pr->method;
    });
}

void Generator::declare_fields(std::span<const TSNode> members, Sym klass) {
    if (rules_.closed_classes) { // `private row;` behind the constructor that writes it
        for (const auto m : members) {
            const auto* r = rule(m);
            if (r == nullptr || r->role != Role::field) {
                continue;
            }
            const auto name = member_name(text(field(m, r->name)));
            if (name.empty()) {
                continue;
            }
            const auto s = slot(solver_, klass, store_.intern(name), modified(m, r->modifier));
            if (!ts_node_is_null(field(m, r->annotation))) {
                solver_.doubts().below.insert(store_.term(s).name);
            }
        }
    }
    if (!index_.declarator_rows() && !rules_.bare_members) {
        return;
    }
    FlatSet<Sym> methods;
    for (const auto m : members) {
        const auto* r = rule(m);
        // `Load(id)` for `this.Load(id)`: a method with a result, no constructor or extension.
        if (r != nullptr && r->role == Role::function && rules_.bare_members &&
            !r->result.empty() && ts_node_is_null(field(m, r->object))) {
            if (const auto name = field(m, r->name); !ts_node_is_null(name)) {
                const auto member = store_.intern(text(name));
                declare(text(name), {.type = slot(solver_, klass, member, modified(m, r->modifier)),
                                     .annotated = true,
                                     .scheme = std::nullopt,
                                     .arity = kNoId,
                                     .several = !methods.insert(member).second,
                                     .declared = ts_node_start_byte(name)});
            }
            continue;
        }
        if (r == nullptr || r->role != Role::binding) {
            continue;
        }
        auto each = declarators(m, *r);
        // Once per declaration, however many names it declares.
        const bool is_static = modified(m, r->modifier);
        if (each.empty() && rules_.bare_members) {
            each.push_back(m); // a property: one name, its type beside it
        }
        for (const auto d : each) {
            const auto name = field(d, rule(d)->name);
            if (const auto* nr = rule(name); nr != nullptr && nr->role == Role::identifier) {
                declare(text(name),
                        {.type = field_slot(solver_, klass, property_symbol(text(name)), is_static),
                         .annotated = true,
                         .scheme = std::nullopt,
                         .arity = kNoId});
            }
        }
    }
}

void Generator::header_members(TSNode n, const NodeRule& r, Sym sym, TermId self, int depth) {
    header_.clear();
    for (const auto& list : {r.parameters, r.arguments}) {
        for (const auto c : named(field(n, list))) {
            const auto* pr = rule(c);
            const auto name = pr == nullptr ? TSNode{} : field(c, pr->name);
            if (pr == nullptr || pr->role != Role::parameter || ts_node_is_null(name)) {
                continue;
            }
            const auto parts = named(c);
            const bool member = list == r.parameters &&
                                (r.names.empty() || std::ranges::any_of(parts, [&](TSNode p) {
                                     return ts_node_type(p) == r.names; // Kotlin's `val`
                                 }));
            const auto symbol = store_.intern(text(name));
            const auto type = annotation(field(c, pr->annotation), depth + 1);
            auto read = type;
            if (member) {
                solver_.klass(sym).members.insert_or_assign(symbol, type);
            } else {
                header_.emplace_back(text(name), type);
                // A component of Java's record is a field too: its body reads that by the name.
                read = rules_.style == Style::java ? type : kNoId;
                if (list == r.arguments) { // its methods see it, after what the class has (C#)
                    read = store_.fresh_var(0);
                    solver_.add_read(self, symbol, read, why(name, "parameter"),
                                     {.type = type, .called = false});
                }
            }
            if (read != kNoId) {
                declare(text(name),
                        {.type = read, .annotated = true, .scheme = std::nullopt, .arity = kNoId});
            }
            site(name, SiteKind::name, type);
            site(name, SiteKind::def_type, type);
        }
    }
}

void Generator::with_header(TSNode value, const std::function<void()>& body) {
    const auto* r = header_.empty() || ts_node_is_null(value) ? nullptr : rule(value);
    if (header_.empty() || !((r != nullptr && r->role == Role::scope) || assigned(value))) {
        body();
        return;
    }
    push_scope({});
    for (const auto& [name, type] : header_) {
        declare(name, {.type = type, .annotated = true, .scheme = std::nullopt, .arity = kNoId});
    }
    body();
    pop_scope();
}

void Generator::class_binding(TSNode m, const NodeRule& r, Sym klass, int depth) {
    if (const auto each = declarators(m, r); !each.empty()) {
        // `Store a = x, b;`: a member per declarator, each of the type.
        const auto note = field(m, r.annotation);
        const bool is_static = modified(m, r.modifier);
        for (const auto d : each) {
            const auto* dr = rule(d);
            const auto name = field(d, dr->name);
            const auto* nr = rule(name);
            if (nr == nullptr || nr->role != Role::identifier) {
                continue;
            }
            const auto s = field_slot(solver_, klass, property_symbol(text(name)), is_static);
            const auto value = field(d, dr->value);
            with_header(value, [&] { member_value(s, note, value, depth); });
            site(name, SiteKind::name, s);
            site(name, SiteKind::def_type, s);
        }
        return;
    }
    if (const auto each = side_by_side(m, r); !each.empty()) {
        const bool is_static = modified(m, r.modifier); // read once: it walks all of `m`
        for (const auto& d : each) {                    // `let a = x, b: T = y`: a member per name
            const auto* nr = ts_node_is_null(d.name) ? nullptr : rule(d.name);
            if (nr == nullptr || nr->role != Role::identifier) {
                declare_unknown(d.whole);
                (void)expr(d.value, depth + 1);
                continue;
            }
            const auto s = field_slot(solver_, klass, property_symbol(text(d.name)), is_static);
            with_header(d.value, [&] { member_value(s, d.note, d.value, depth); });
            site(d.name, SiteKind::name, s);
            site(d.name, SiteKind::def_type, s);
        }
        return;
    }
    const auto target = field(m, r.name);
    const auto* tr = rule(target);
    if (tr == nullptr || tr->role != Role::identifier) {
        visit(m, depth);
        return;
    }
    const auto member = property_symbol(text(target));
    const auto s = field_slot(solver_, klass, member, modified(m, r.modifier));
    solver_.doubts().open_member(s, klass, member);
    const auto value = field(m, r.value);
    with_header(value, [&] { member_value(s, field(m, r.annotation), value, depth); });
    site(target, SiteKind::name, s);
    site(target, SiteKind::def_type, s);
}

void Generator::bases(TSNode n, const NodeRule& r, Sym sym, int depth) {
    const auto base_symbol = [this](std::string_view name) {
        const auto here = nominal_seen(scopes_, rules_, name);
        return here ? *here : store_.intern(name);
    };
    // Two levels down at most (`class_heritage > extends_clause`): its `value`, or all named ones.
    std::vector<TSNode> frontier{n};
    for (int level = 0; level < 2; ++level) {
        std::vector<TSNode> next;
        for (const auto f : frontier) {
            for (const auto c : named(f)) {
                if (std::string_view(ts_node_type(c)) != r.extends) {
                    next.push_back(c);
                    continue;
                }
                const auto value = field(c, "value");
                if (rules_.style == Style::typescript && r.extends == "extends_clause" &&
                    !ts_node_is_null(value)) {
                    // Class heritage evaluates a value, even if a type alias
                    // with the same spelling exists in the type namespace.
                    const auto* value_rule = rule(value);
                    const auto* bound =
                        value_rule != nullptr && value_rule->role == Role::identifier
                            ? lookup(text(value))
                            : nullptr;
                    const auto base = bound != nullptr ? bound->type : expr(value, depth + 1);
                    solver_.solve_equalities();
                    const auto constructor = store_.term(store_.shallow(base));
                    std::vector<TermId> args;
                    for (const auto a : named(field(c, "type_arguments"))) {
                        args.push_back(annotation(a, depth + 1));
                    }
                    const auto known = constructor.kind == TermKind::statics;
                    auto& info = solver_.klass(sym);
                    info.bases.push_back(known ? constructor.name : kNoId);
                    info.base_types.push_back(known ? store_.nominal(constructor.name, args)
                                                    : kNoId);
                    continue;
                }
                for (auto base : ts_node_is_null(value) ? named(c) : std::vector<TSNode>{value}) {
                    if (rules_.style == Style::python &&
                        std::string_view(ts_node_type(base)) == "keyword_argument") {
                        if (text(field(base, "name")) == "metaclass") {
                            solver_.klass(sym).metaclass = base_symbol(text(field(base, "value")));
                        }
                        continue; // metaclass and class options are not bases
                    }
                    // Kotlin `: Base(x)`, C# `: Base(x)`: the type is inside the call.
                    for (int hops = 0; hops < 2 && annotation_rule(base) == nullptr &&
                                       rule(base) == nullptr && !named(base).empty();
                         ++hops) {
                        base = named(base).front();
                    }
                    // `Holder<boolean>`: the base's name, and the base as
                    // applied, so its members see the arguments.
                    TermId applied = kNoId;
                    if (const auto* gr = annotation_rule(base);
                        gr != nullptr && gr->form == AnnotationForm::generic) {
                        applied = annotation(base, 0);
                        base = field(base, gr->name);
                    }
                    if (!ts_node_is_null(base)) {
                        if (applied == kNoId && rules_.style != Style::python) {
                            applied = named_type(text(base), 0);
                        }
                        const auto nominal =
                            applied != kNoId && store_.term(applied).kind == TermKind::nominal;
                        auto& info = solver_.klass(sym);
                        info.bases.push_back(nominal ? store_.term(applied).name
                                                     : base_symbol(text(base)));
                        info.base_types.push_back(nominal ? applied : kNoId);
                    }
                }
            }
        }
        frontier = std::move(next);
    }
}

} // namespace ulsp::analysis::types::detail
