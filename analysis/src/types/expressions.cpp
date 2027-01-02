// Expressions: each node's type, by its rule's role.
#include "analysis/parse/children.hpp"
#include "arguments.hpp"
#include "generator.hpp"
#include "go_types.hpp"
#include "seen_names.hpp"

#include <algorithm>
#include <functional>

namespace ulsp::analysis::types::detail {

TermId Generator::expr(TSNode n, int depth) {
    if (ts_node_is_null(n)) {
        return store_.unknown();
    }
    if (depth > kMaxExprDepth || too_deep(depth) || cancelled()) {
        incomplete_ = true;
        return store_.unknown();
    }
    const auto* r = rule(n);
    if (r == nullptr) {
        children(n, depth); // calls inside an unknown construct still get typed
        return loaded_module(n);
    }
    switch (r->role) {
    case Role::literal:
        if (ts_node_named_child_count(n) > 0) {
            for (const auto c : named(n)) { // what it interpolates
                if (rule(c) != nullptr || ts_node_named_child_count(c) > 0) {
                    visit(c, depth + 1);
                }
            }
        }
        if (const auto type = literal(n); !type.empty()) {
            return store_.prim(type);
        }
        return store_.unknown(); // a prefix no row lists, and no default row
    case Role::identifier:
        return identifier(n, *r);
    case Role::self:
        if (self_.empty() || text(n).find('@') != std::string_view::npos) {
            return store_.unknown(); // Kotlin `this@Outer`
        }
        return self_.back();
    case Role::member:
        return member(n, *r, depth, nullptr);
    case Role::call:
        return call(n, *r, depth);
    case Role::construct:
        return construct(n, *r, depth);
    case Role::operator_:
        return operation(n, depth);
    case Role::record:
        return record(n, *r, depth);
    case Role::table:
        return table(n, *r, depth);
    case Role::function:
        return function(n, *r, kNoId, depth, nullptr);
    case Role::transparent: {
        if (!r->operators.empty() &&
            std::ranges::find(r->operators, text(field(n, r->field))) == r->operators.end()) {
            return GoTypes(*this).received(n, depth); // `<-ch`: not its operand's type
        }
        // The first named child, or `value` alone: what else the node holds
        // is no expression (Swift's `try` before it, a label `id:`).
        const auto inner = r->value.empty() ? named(n) : std::vector<TSNode>{};
        const auto operand = !r->value.empty() ? field(n, r->value)
                             : inner.empty()   ? TSNode{}
                                               : inner.front();
        for (const auto c : inner) {
            if (!ts_node_eq(c, operand)) {
                (void)expr(c, depth + 1); // Lua `return a, b`: only `a` is the value
            }
        }
        const auto held = expr(operand, depth + 1);
        // `x!`, `x!!` drop the null; `n++` in the same node gives `n` as it was.
        bool narrows = false;
        each_child(n, [&](TSNode c, const char*) {
            narrows = narrows ||
                      (!r->present.empty() && text(c) == r->present && !ts_node_eq(c, operand));
        });
        return narrows ? narrowed(held, Narrow::present, n, "present") : held;
    }
    case Role::cast: {
        if (!r->annotation.empty()) {
            // The type first, the value last (Java `(Store) s`): named fields.
            (void)expr(field(n, r->value), depth + 1);
            const auto type = annotation(field(n, r->annotation), depth + 1);
            return optional(n, *r) ? or_null(type) : type;
        }
        const auto inner = named(n);
        if (inner.size() < 2) {
            return store_.unknown();
        }
        (void)expr(inner.front(), depth + 1);
        return annotation(inner.back(), depth + 1);
    }
    case Role::await_:
    case Role::index: {
        const auto inner = named(n);
        const auto subject_node = r->role == Role::index ? field(n, r->object)
                                  : inner.empty()        ? TSNode{}
                                                         : inner.front();
        const auto subject = r->role == Role::index ? read_list(subject_node, depth + 1)
                                                    : expr(subject_node, depth + 1);
        for (const auto c : inner) {
            if (!ts_node_eq(c, subject_node)) {
                (void)expr(c, depth + 1);
            }
        }
        if (r->role == Role::index) {
            const bool part = std::ranges::any_of(inner, [&](TSNode c) {
                return std::ranges::find(r->alternatives, ts_node_type(c)) != r->alternatives.end();
            });
            return part ? subject : element_of(subject, n, kIndexStep); // `rows[1..]`: rows
        }
        return awaited(subject, n, "await");
    }
    case Role::array: {
        const auto element = store_.fresh_var(solver_.level());
        if (holds_anything()) {
            solver_.doubts().elements.insert(store_.term(element).name);
        }
        for (const auto c : named(n)) {
            const auto* cr = rule(c);
            // A spread or hole: the element type is not the listed values'.
            equal(element, cr == nullptr ? store_.unknown() : expr(c, depth + 1), c, "array");
        }
        if (rules_.array_type.empty()) {
            return store_.unknown();
        }
        const std::vector<TermId> args{element};
        return store_.nominal(store_.intern(rules_.array_type), args);
    }
    case Role::binding:
        return binding(n, *r, depth);
    case Role::sequence:
    case Role::branch: {
        if (r->block) {
            push_scope({});
        }
        const auto out = r->role == Role::sequence ? sequence(n, *r, depth) : branch(n, *r, depth);
        if (r->block) {
            pop_scope();
        }
        return out;
    }
    case Role::class_:
        klass(n, *r, depth);
        return store_.unknown();
    case Role::switch_:
        return switch_(n, *r, depth);
    case Role::unwrap: {
        const auto inner = named(n);
        return inner.empty() ? store_.unknown()
                             : unwrap(expr(inner.front(), depth + 1), r->type, n);
    }
    case Role::tokens:
        macro(n, *r, depth); // what it gives is unknown
        return store_.unknown();
    case Role::pattern:
    case Role::annotation:
    case Role::parameter:
    case Role::field:
    case Role::return_:
    case Role::scope:
    case Role::declares:
    case Role::declarator:
        visit(n, depth);
        return store_.unknown();
    }
    return store_.unknown();
}

TermId Generator::identifier(TSNode n, const NodeRule& r, bool handed) {
    if (!rules_.self_name.empty() && text(n) == rules_.self_name) {
        const auto self = self_.empty() ? store_.unknown() : self_.back();
        site(n, SiteKind::name, self);
        return self;
    }
    if (r.constant) {
        return constant(n);
    }
    auto* b = lookup(text(n));
    if (b == nullptr || of_star(scopes_, *b, ts_node_start_byte(n))) {
        if (rules_.self_calls && std::ranges::find(rules_.implicit_parameters, text(n)) ==
                                     rules_.implicit_parameters.end()) {
            return self_call(n, {});
        }
        if (handed && holds_anything()) {
            unbound_.insert(text(n));
        }
        return store_.unknown(); // imported or global: the resolver's business
    }
    if (handed) {
        hand_on(*b);
    }
    site(n, SiteKind::name, b->type);
    return b->scheme ? solver_.instantiate(*b->scheme) : b->read();
}

TermId Generator::member(TSNode n, const NodeRule& r, int depth, TermId* object,
                         bool gives_object) {
    if (r.object.empty()) { // Ruby `@store`: a variable of `self`
        const auto variable = own_variable(n);
        if (variable == kNoId) {
            return store_.unknown();
        }
        site(n, SiteKind::name, variable);
        return variable;
    }
    const auto obj = receiver(field(n, r.object), depth + 1);
    if (object != nullptr) {
        *object = obj;
    }
    return read_through(n, r, obj, read_member(obj, field(n, r.property), n, true, gives_object));
}

TermId Generator::narrowed(TermId type, Narrow part, TSNode n, std::string_view rule,
                           TermId value) {
    const auto out = store_.fresh_var(solver_.level());
    solver_.narrow(type, part, out, why(n, rule), value);
    return out;
}

bool Generator::optional(TSNode n, const NodeRule& r) {
    if (!r.optional || r.operators.empty()) {
        return r.optional;
    }
    return std::ranges::any_of(all(r.field.empty() ? n : field(n, r.field)), [&](const Child& c) {
        return std::ranges::find(r.operators, ts_node_type(c.node)) != r.operators.end();
    });
}

TermId Generator::read_through(TSNode n, const NodeRule& r, TermId object, TermId type) {
    if (!r.optional && through_.empty()) {
        return type;
    }
    const auto before = through_.find(object);
    if (before == through_.end() && !optional(n, r)) {
        return type;
    }
    const auto from = before == through_.end() ? object : before->second;
    const auto out = store_.fresh_var(solver_.level());
    solver_.narrow(from, Narrow::through, out, why(n, "member.optional"), type);
    through_.insert_or_assign(out, from);
    return out;
}

TermId Generator::receiver(TSNode n, int depth) {
    const auto* r = rules_.static_receivers ? rule(n) : nullptr;
    if (r != nullptr && r->role == Role::member && r->constant) {
        if (const auto path = path_receiver(n, *r); path != kNoId) {
            return path;
        }
    }
    if (r == nullptr || r->role != Role::identifier) {
        return expr(n, depth);
    }
    const auto name = text(n);
    if (name.empty() || name.starts_with('$')) { // PHP `$x` names no class
        return expr(n, depth);
    }
    auto* bound = lookup(name);
    if (bound == nullptr) {
        if (holds_anything()) {
            unbound_.insert(name);
        }
        return solver_.foreign_class(store_.intern(name));
    }
    if (r->constant || bound->scheme || depth > kMaxExprDepth || too_deep(depth) || cancelled()) {
        return expr(n, depth);
    }
    hand_on(*bound); // what identifier() does with it: `xs.append(x)`
    site(n, SiteKind::name, bound->type);
    return bound->type;
}

Sym Generator::property_symbol(std::string_view name) {
    if (!rules_.properties_apart) {
        return store_.intern(name);
    }
    return store_.intern(std::string(kPropertyMark) + std::string(name));
}

TermId Generator::read_member(TermId obj, TSNode property, TSNode at, bool value,
                              bool gives_object) {
    if (ts_node_is_null(property)) {
        return store_.unknown();
    }
    const auto out = store_.fresh_var(solver_.level());
    const auto name = value ? property_symbol(text(property)) : store_.intern(text(property));
    if (gives_object) {
        solver_.add_read(obj, name, out, why(at, "member"), {.type = obj, .called = true});
    } else {
        solver_.add_read(obj, name, out, why(at, "member"));
    }
    site(property,
         solver_.extended_for_null(store_.intern(text(property))) ? SiteKind::undecided
                                                                  : SiteKind::receiver,
         obj);
    site(property, SiteKind::member, out);
    return out;
}

TermId Generator::call(TSNode n, const NodeRule& r, int depth) {
    if (rules_.self_calls) {
        return message(n, r, depth);
    }
    // `a.b(x)` spelled as one node (Java, Ruby): `property` names the member,
    // `object` the receiver; without a receiver the call is a bare one.
    const bool one_node = !r.property.empty();
    const auto callee = field(n, one_node ? r.property : r.callee);
    const auto receiver = one_node ? field(n, r.object) : TSNode{};
    const auto arguments = field(n, r.arguments);
    const auto arg_nodes = named(arguments);
    const auto* cr = rule(callee);
    const bool bare = ts_node_is_null(receiver) && cr != nullptr && cr->role == Role::identifier;
    if (one_node) {
        for (const auto c : named(n)) { // whatever else the call holds is still walked
            if (!ts_node_eq(c, callee) && !ts_node_eq(c, receiver) && !ts_node_eq(c, arguments)) {
                (void)expr(c, depth + 1);
            }
        }
    }
    std::string_view called; // read where a lambda may follow the arguments
    bool lambda = false;
    TermId lambda_of = kNoId; // the object it is given to a method of, read after it
    const bool member_callee = cr != nullptr && cr->role == Role::member;
    if (r.arguments.find('/') != std::string::npos) {
        called = text(member_callee ? field(callee, cr->property) : callee);
        const auto place = arg_nodes.size() + 1; // behind those in the parentheses
        if (index_.passes(called, place) && (member_callee || one_node)) { // `rows.map { r -> .. }`
            lambda_of = store_.fresh_var(solver_.level());
            passed_ = unwrap(lambda_of, passed_step(called, place), n);
        }
        lambda = trailing(n, r, called, depth);
        passed_ = kNoId;
    }
    if (bare) {
        for (const auto& m : rules_.metatables) {
            if (text(callee) != m.call || m.argument < 1 || m.argument > arg_nodes.size()) {
                continue;
            }
            // `setmetatable(t, Account)`: an Account instance, whose shared
            // members are the fields of the table `Account`.
            for (const auto a : arg_nodes) {
                (void)expr(a, depth + 1);
            }
            const auto cls = arg_nodes[m.argument - 1];
            if (metatable_classes_.contains(text(cls))) {
                const auto sym = store_.intern(text(cls));
                if (const auto* b = lookup(text(cls)); b != nullptr) {
                    auto& info = solver_.klass(sym);
                    if (info.table == kNoId) {
                        info.table = b->type;
                    }
                }
                return store_.nominal(sym);
            }
            return store_.unknown();
        }
    }
    if (const auto made = bare ? GoTypes(*this).made(callee, arg_nodes, depth) : kNoId;
        made != kNoId) {
        return made;
    }
    std::vector<TermId> args;
    TermId callee_type = kNoId;
    TermId on = kNoId;      // whose method a name beside its receiver is
    TermId object = kNoId;  // the same, however it is written
    TermId through = kNoId; // what may have been null: the receiver, or the member called
    const bool counted = rules_.strict_arity && plain(arg_nodes);
    if (!ts_node_is_null(receiver)) {
        // A receiver nothing in this file binds (`Repo.create()`) is unknown:
        // a class, a statically imported or an inherited field — only the
        // resolver, which sees imports and bases, can tell which.
        on = this->receiver(receiver, depth + 1);
        callee_type = read_member(on, callee, n);
        through = on;
        object = on;
        if (counted) {
            checks_.method_calls.push_back(
                {.receiver = on,
                 .member = store_.intern(text(callee)),
                 .argc = static_cast<std::uint32_t>(arg_nodes.size()),
                 .span = {.begin = ts_node_start_byte(n), .end = ts_node_end_byte(n)}});
        }
    } else if (cr != nullptr && cr->role == Role::member) {
        TermId obj = kNoId;
        const bool gives_object = // Kotlin `repo.apply { ... }`, Rust `row.clone()`
            (lambda || rules_.style != Style::kotlin) && arg_nodes.empty() &&
            std::ranges::find(rules_.returns_receiver, text(field(callee, cr->property))) !=
                rules_.returns_receiver.end();
        callee_type = member(callee, *cr, depth + 1, &obj, gives_object);
        through = callee_type;
        object = obj;
        if (cr->method) {
            args.push_back(obj); // `a:b(x)` is `a.b(a, x)`
        } else if (counted) {
            checks_.method_calls.push_back(
                {.receiver = obj,
                 .member = store_.intern(text(field(callee, cr->property))),
                 .argc = static_cast<std::uint32_t>(arg_nodes.size()),
                 .span = {.begin = ts_node_start_byte(n), .end = ts_node_end_byte(n)}});
        }
    }
    if (bare && counted) {
        if (const auto* b = lookup(text(callee)); b != nullptr && b->arity != kNoId) {
            checks_.function_calls.push_back(
                {.function = b->arity,
                 .argc = static_cast<std::uint32_t>(arg_nodes.size()),
                 .span = {.begin = ts_node_start_byte(n), .end = ts_node_end_byte(n)},
                 .name = std::string(text(callee))});
        }
    }
    if (arg_nodes.size() == 1 &&
        std::string_view(ts_node_type(arg_nodes.front())) == "variadic_placeholder") {
        return store_.unknown(); // PHP `$repo->find(...)`: the method itself, as a Closure
    }
    // A method by its bare name, where a variable is no function: Java's `item()` beside an `item`.
    const auto* bound = bare && !one_node ? lookup(text(callee)) : nullptr;
    const bool several = bound != nullptr && bound->several; // `args` may move what it stands in
    // What a function of another file gives, or one of several here: the resolver holds each
    // against what is passed. In a language whose classes name their members bare, that of this
    // class.
    const auto inner = std::find_if(scopes_.rbegin(), scopes_.rend(), std::mem_fn(&Scope::members));
    const auto at = several                                          ? bound->declared
                    : rules_.bare_members && inner != scopes_.rend() ? inner->begins
                                                                     : kNoId;
    const auto as_resolved = [&] {
        const auto name = at == kNoId ? std::string(text(callee)) : seen_name(text(callee), at);
        return called_as(solver_, store_.external(store_.intern(name)), n, args, why(n, "call"));
    };
    if (bare && ((bound != nullptr && bound->overloaded) || parameter_hides(text(callee)))) {
        for (const auto a : arg_nodes) {
            (void)expr(a, depth + 1);
        }
        return store_.unknown();
    }
    if (bare && (bound == nullptr || (several && !script()))) {
        // Not one function of this file: what it gives (Defs::type) is the resolver's to find.
        const bool runs_on_given =
            rules_.style == Style::kotlin && lambda && arg_nodes.size() == 1 &&
            std::ranges::find(rules_.rebinds_self, called) != rules_.rebinds_self.end();
        for (const auto a : arg_nodes) {
            if (!runs_on_given) {
                args.push_back(expr(a, depth + 1));
                continue;
            }
            // `with(till) { open() }`: no row reads Kotlin's value_argument, which holds the till.
            const auto held = rule(a) == nullptr ? named(a) : std::vector<TSNode>{};
            site(callee, SiteKind::receiver, expr(held.size() == 1 ? held.front() : a, depth + 1));
        }
        return own_members() ? as_resolved() : store_.unknown();
    }
    if (callee_type == kNoId) {
        callee_type = expr(callee, depth + 1);
    }
    if (lambda_of != kNoId) {
        equal(lambda_of, object == kNoId ? store_.unknown() : object, n, "passed");
    }
    expected_.enter(n, object);
    const auto method = arg_nodes.empty() ? std::string_view{} // asked of arguments alone
                        : one_node        ? text(callee)
                        : member_callee   ? text(field(callee, cr->property))
                                          : std::string_view{};
    const auto first = args.size();
    for (std::size_t i = 0; i < arg_nodes.size(); ++i) {
        passed_ = passed_by(object, method, i + 1, arg_nodes[i]);
        args.push_back(expr(arg_nodes[i], depth + 1));
        passed_ = kNoId;
    }
    expected_.leave();
    if (rules_.wraps(method)) { // before the receiver is looked up: nearly no method does
        const auto held = wrapped_in(one_node        ? receiver
                                     : member_callee ? field(callee, cr->object)
                                                     : TSNode{},
                                     method, std::span(args).subspan(first));
        if (held != kNoId) {
            return held;
        }
    }
    if (several) {
        return as_resolved();
    }
    const auto out = store_.fresh_var(solver_.level());
    const auto made = solver_.add_call(callee_type, args, out, why(n, "call"));
    store_.passed().calls(made, n, std::span<const TermId>(args).subspan(first));
    if (const auto whose = rules_.style == Style::python || script() ? object : on;
        whose != kNoId) {
        solver_.called_on(made, whose);
    }
    return through == kNoId ? out : read_through(n, r, through, out);
}

} // namespace ulsp::analysis::types::detail
