// Class members: fields, methods, Python's class-level bindings and
// decorated definitions, TypeScript's parameter properties and accessors.
#include "generator.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::analysis::types::detail {
namespace {

TermId slot(Solver& solver, Sym klass, Sym member, bool is_static) {
    auto& info = solver.klass(klass);
    auto& slots = is_static ? info.statics : info.members;
    if (const auto it = slots.find(member); it != slots.end()) {
        return it->second;
    }
    const auto fresh = solver.store().fresh_var(0); // a member slot outlives any function
    slots.emplace(member, fresh);
    return fresh;
}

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
    const auto name = r == nullptr ? TSNode{} : field(m, r->name);
    const auto spelled = member_name(text(name));
    if (r == nullptr || (r->role != Role::field && r->role != Role::function) || spelled.empty()) {
        // An index signature, a static block, a computed name: any member
        // may exist, so a missing one is never a diagnostic.
        checks_.open_classes.insert(klass);
        visit(m, depth);
        return;
    }
    const bool is_static =
        (instance_parameters_ && r->role == Role::function && !takes_instance(m, *r)) ||
        modified(m, r->modifier);
    std::string_view accessor;
    for (std::uint32_t i = 0; i < ts_node_child_count(m); ++i) {
        const auto c = ts_node_child(m, i);
        if (!ts_node_is_named(c) && (text(c) == "get" || text(c) == "set")) {
            accessor = text(c); // `get size()`: reading `size` calls it
        }
    }
    const auto member = store_.intern(spelled);
    self_.push_back(is_static ? store_.statics(klass) : self);
    if (r->role == Role::field) {
        const auto s = slot(solver_, klass, member, is_static);
        member_value(s, field(m, r->annotation), field(m, r->value), depth);
        site(name, SiteKind::name, s);
        site(name, SiteKind::def_type, s);
        self_.pop_back();
        return;
    }
    TermId result = kNoId;
    if (r->method && !is_static) {
        receiver_first_ = self; // Python: `def find(self, ...)`
    }
    auto f = function(m, *r, kNoId, depth, &result, true);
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
        equal(slot(solver_, klass, member, is_static), f, name, "class.method");
    }
    if (!constructor && accessor.empty()) {
        const auto key = method_key(klass, is_static, member);
        const auto [it, fresh] = checks_.methods.emplace(key, last_arity_);
        if (!fresh) {
            it->second.known = false; // an overload: the count is not one
        }
    }
    for (const auto c :
         property_parameters_ ? named(field(m, r->parameters)) : std::vector<TSNode>{}) {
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
        for (std::uint32_t k = 0; k < ts_node_child_count(list[i]); ++k) {
            const auto c = ts_node_child(list[i], k);
            const auto t = text(c);
            const bool own = ts_node_eq(c, name) || ts_node_eq(c, field(list[i], pr->annotation)) ||
                             ts_node_eq(c, field(list[i], pr->value));
            modified = modified || (!own && t != "?" && t != "=" && t != ":");
        }
        const auto* nr = rule(name);
        if (modified && nr != nullptr && nr->role == Role::identifier) {
            equal(slot(solver_, klass, store_.intern(text(name)), false), params[i], name,
                  "class.parameter");
        }
    }
}

bool Generator::wrapped_member(TSNode m, Sym klass, TermId self, int depth) {
    std::vector<std::pair<TSNode, const NodeRule*>> inner;
    for (const auto c : named(m)) {
        const auto* r = rule(c);
        if (r != nullptr && (r->role == Role::function || r->role == Role::field)) {
            inner.emplace_back(c, r);
        }
    }
    if (inner.empty()) {
        return false;
    }
    for (const auto c : named(m)) {
        if (std::ranges::none_of(inner, [c](const auto& i) { return ts_node_eq(i.first, c); })) {
            (void)expr(c, depth + 1); // the decorators
        }
    }
    for (const auto& [c, r] : inner) {
        const auto name = field(c, r->name);
        if (ts_node_is_null(name)) {
            continue;
        }
        // A decorator may make it a property, a static method, anything: its
        // slot is unknown, and so is a method's first parameter.
        const auto member = store_.intern(text(name));
        self_.push_back(self);
        if (r->role == Role::function) {
            if (r->method) {
                receiver_first_ = store_.unknown();
            }
            (void)function(c, *r, kNoId, depth, nullptr);
            checks_.methods.insert_or_assign(method_key(klass, false, member),
                                             Arity{.min = 0, .max = 0, .known = false});
        }
        self_.pop_back();
        equal(slot(solver_, klass, member, false), store_.unknown(), name, "class.decorated");
    }
    return true;
}

void Generator::member_value(TermId slot, TSNode note, TSNode value, int depth) {
    const bool annotated = !ts_node_is_null(note);
    if (annotated) {
        equal(slot, annotation(note, depth + 1), note, "class.field");
    }
    if (!ts_node_is_null(value)) {
        const auto v = expr(value, depth + 1);
        if (annotated) {
            flows(v, slot, value, "class.field");
        } else {
            equal(slot, v, value, "class.field");
        }
    }
}

bool Generator::modified(TSNode m, const std::string& modifier) const {
    if (modifier.empty()) {
        return false;
    }
    for (std::uint32_t i = 0; i < ts_node_child_count(m); ++i) {
        const auto c = ts_node_child(m, i);
        if (ts_node_is_named(c) && rule(c) != nullptr) {
            continue; // PHP `function tag(): static`: a type
        }
        if (text(c) == modifier) {
            return true;
        }
        if (!ts_node_is_named(c)) {
            continue;
        }
        for (std::uint32_t k = 0; k < ts_node_child_count(c); ++k) {
            const auto token = ts_node_child(c, k);
            if (!ts_node_is_named(token) && text(token) == modifier) {
                return true;
            }
        }
    }
    return false;
}

bool Generator::takes_instance(TSNode m, const NodeRule& r) {
    return std::ranges::any_of(named(field(m, r.parameters)), [this](TSNode p) {
        const auto* pr = rule(p);
        return pr != nullptr && pr->role == Role::parameter && pr->method;
    });
}

void Generator::declare_fields(std::span<const TSNode> members, Sym klass) {
    if (!declarator_rows_ && !rules_.bare_members) {
        return;
    }
    for (const auto m : members) {
        const auto* r = rule(m);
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

void Generator::receiver_method(TSNode n, const NodeRule& r, TSNode receiver, int depth) {
    const auto name = field(n, r.name);
    const auto parameters = named(receiver);
    const auto* pr = parameters.size() == 1 ? rule(parameters.front()) : nullptr;
    TermId self = store_.unknown();
    Sym klass = kNoId;
    TSNode instance{};
    std::vector<std::string> receiver_parameters;
    if (pr != nullptr && pr->role == Role::parameter) {
        instance = field(parameters.front(), pr->name);
        const auto type = annotation(field(parameters.front(), pr->annotation), depth + 1);
        const Term term = store_.term(type);
        if (term.kind == TermKind::nominal && term.count != 0) {
            // `(b *Box[T])`: the instance is unknown, and each name the
            // receiver's type is applied to is that type's parameter, never
            // a type of that name.
            auto applied = field(parameters.front(), pr->annotation);
            const NodeRule* ar = annotation_rule(applied);
            for (int hops = 0; hops < 4 && ar != nullptr && ar->form == AnnotationForm::wrapper;
                 ++hops) {
                const auto inner = named(applied);
                applied = inner.empty() ? TSNode{} : inner.front();
                ar = annotation_rule(applied);
            }
            std::vector<TSNode> pending =
                ar == nullptr ? std::vector<TSNode>{} : named(field(applied, ar->arguments));
            while (!pending.empty() && !cancelled()) {
                const auto node = pending.back();
                pending.pop_back();
                const auto inner = named(node);
                if (inner.empty()) {
                    receiver_parameters.emplace_back(text(node));
                }
                pending.insert(pending.end(), inner.begin(), inner.end());
            }
        }
        if (term.kind == TermKind::nominal && term.count == 0) {
            self = type;
            // The slot is written only for a type this file declares: a member
            // of a type from another file is the resolver's to find.
            const auto* declared = lookup(store_.name(term.name));
            if (declared != nullptr && declared->type == store_.statics(term.name)) {
                klass = term.name;
            }
        }
    }
    // Kotlin `fun Store.size()`: the instance is `this`.
    const bool extension = parameters.size() == 1 && ts_node_is_null(instance) &&
                           annotation_rule(parameters.front()) != nullptr;
    if (extension) {
        push_scope(field(n, r.type_parameters)); // `fun <T> T.also()`: no class `T`
        const auto type = annotation(parameters.front(), depth + 1);
        pop_scope();
        const Term term = store_.term(solver_.subject(type)); // `fun Store?.size()` too
        if (term.kind == TermKind::nominal && term.count == 0) {
            self = type;
            const auto* declared = lookup(store_.name(term.name));
            if (declared != nullptr && declared->type == store_.statics(term.name)) {
                klass = term.name;
            }
        }
        self_.push_back(self);
    }
    push_scope({});
    scopes_.back().rebound = extension;
    for (const auto& parameter : receiver_parameters) {
        scopes_.back().type_params.insert_or_assign(parameter, store_.unknown());
    }
    if (const auto* ir = rule(instance); ir != nullptr && ir->role == Role::identifier) {
        declare(text(instance),
                {.type = self, .annotated = true, .scheme = std::nullopt, .arity = kNoId});
        site(instance, SiteKind::name, self);
    }
    TermId result = kNoId;
    const auto f = function(n, r, kNoId, depth, &result, true);
    pop_scope();
    if (extension) {
        self_.pop_back();
    }
    if (klass != kNoId) {
        const auto member = store_.intern(text(name));
        equal(slot(solver_, klass, member, false), f, name, "class.method");
        const auto [it, fresh] =
            checks_.methods.emplace(method_key(klass, false, member), last_arity_);
        if (!fresh) {
            it->second.known = false;
        }
    }
    site(name, SiteKind::name, f);
    site(name, SiteKind::def_type, result);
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
            member_value(s, note, field(d, dr->value), depth);
            site(name, SiteKind::name, s);
            site(name, SiteKind::def_type, s);
        }
        return;
    }
    const auto target = field(m, r.name);
    const auto* tr = rule(target);
    if (tr == nullptr || tr->role != Role::identifier) {
        visit(m, depth);
        return;
    }
    const auto s =
        field_slot(solver_, klass, property_symbol(text(target)), modified(m, r.modifier));
    member_value(s, field(m, r.annotation), field(m, r.value), depth);
    site(target, SiteKind::name, s);
    site(target, SiteKind::def_type, s);
}

void Generator::bases(TSNode n, const NodeRule& r, Sym sym, int depth) {
    const auto base_symbol = [this](std::string_view name) {
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
            if (const auto base = scope->nominals.find(name); base != scope->nominals.end()) {
                return base->second;
            }
        }
        return store_.intern(name);
    };
    // The base clause sits at most two levels down (`class_heritage >
    // extends_clause`); its `value`, or else each named child, is a base.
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
                        continue; // metaclass and class options are not bases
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
