// Expressions: each node's type, by its rule's role.
#include "analysis/parse/children.hpp"
#include "generator.hpp"

#include <algorithm>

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
        return store_.unknown();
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
            children(n, depth); // Go `<-ch`: not its operand's type
            return store_.unknown();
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
        const auto subject = expr(subject_node, depth + 1);
        for (const auto c : inner) {
            if (!ts_node_eq(c, subject_node)) {
                (void)expr(c, depth + 1);
            }
        }
        const auto out = store_.fresh_var(solver_.level());
        solver_.add(
            {.kind = r->role == Role::index ? ConstraintKind::element : ConstraintKind::await_,
             .a = subject,
             .b = out,
             .member = 0,
             .first = 0,
             .count = 0,
             .why = why(n, r->role == Role::index ? "index" : "await")});
        return out;
    }
    case Role::array: {
        const auto element = store_.fresh_var(solver_.level());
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

TermId Generator::identifier(TSNode n, const NodeRule& r) {
    if (!rules_.self_name.empty() && text(n) == rules_.self_name) {
        const auto self = self_.empty() ? store_.unknown() : self_.back();
        site(n, SiteKind::name, self);
        return self;
    }
    if (r.constant) {
        return constant(n);
    }
    auto* b = lookup(text(n));
    if (b == nullptr) {
        if (rules_.self_calls && std::ranges::find(rules_.implicit_parameters, text(n)) ==
                                     rules_.implicit_parameters.end()) {
            return self_call(n, {});
        }
        return store_.unknown(); // imported or global: the resolver's business
    }
    site(n, SiteKind::name, b->type);
    return b->scheme ? solver_.instantiate(*b->scheme) : b->type;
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

TermId Generator::narrowed(TermId type, Narrow part, TSNode n, std::string_view rule) {
    const auto out = store_.fresh_var(solver_.level());
    solver_.narrow(type, part, out, why(n, rule));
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
    if (r == nullptr || r->role != Role::identifier) {
        return expr(n, depth);
    }
    const auto name = text(n);
    if (name.empty() || name.starts_with('$')) { // PHP `$x` names no class
        return expr(n, depth);
    }
    const auto* bound = lookup(name);
    if (bound == nullptr) {
        return solver_.foreign_class(store_.intern(name));
    }
    if (r->constant || bound->scheme || depth > kMaxExprDepth || too_deep(depth) || cancelled()) {
        return expr(n, depth);
    }
    site(n, SiteKind::name, bound->type); // what identifier() does with it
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
    if (r.arguments.find('/') != std::string::npos) {
        const bool member_callee = cr != nullptr && cr->role == Role::member;
        called = text(member_callee ? field(callee, cr->property) : callee);
        lambda = trailing(n, r, called, depth);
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
    std::vector<TermId> args;
    TermId callee_type = kNoId;
    TermId on = kNoId;      // whose method a name beside its receiver is
    TermId through = kNoId; // what may have been null: the receiver, or the member called
    const bool counted = rules_.strict_arity && plain(arg_nodes);
    if (!ts_node_is_null(receiver)) {
        // A receiver nothing in this file binds (`Repo.create()`) is unknown:
        // a class, a statically imported or an inherited field — only the
        // resolver, which sees imports and bases, can tell which.
        on = this->receiver(receiver, depth + 1);
        callee_type = read_member(on, callee, n);
        through = on;
        if (counted) {
            checks_.method_calls.push_back(
                {.receiver = on,
                 .member = store_.intern(text(callee)),
                 .argc = static_cast<std::uint32_t>(arg_nodes.size()),
                 .span = {.begin = ts_node_start_byte(n), .end = ts_node_end_byte(n)}});
        }
    } else if (cr != nullptr && cr->role == Role::member) {
        TermId obj = kNoId;
        const bool gives_object = // Kotlin `repo.apply { ... }`
            lambda && arg_nodes.empty() &&
            std::ranges::find(rules_.returns_receiver, called) != rules_.returns_receiver.end();
        callee_type = member(callee, *cr, depth + 1, &obj, gives_object);
        through = callee_type;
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
    if (const auto* b = bare ? lookup(text(callee)) : nullptr; b != nullptr && b->overloaded) {
        for (const auto a : arg_nodes) {
            (void)expr(a, depth + 1);
        }
        return store_.unknown();
    }
    if (bare && lookup(text(callee)) == nullptr) {
        // A function this file does not define: what it returns is the
        // resolver's to find (Defs.type of the target, across files).
        for (const auto a : arg_nodes) {
            (void)expr(a, depth + 1);
        }
        return own_members() ? store_.external(store_.intern(text(callee))) : store_.unknown();
    }
    if (callee_type == kNoId) {
        callee_type = expr(callee, depth + 1);
    }
    for (const auto a : arg_nodes) {
        args.push_back(expr(a, depth + 1));
    }
    const auto out = store_.fresh_var(solver_.level());
    const auto made = solver_.add_call(callee_type, args, out, why(n, "call"));
    if (on != kNoId) {
        solver_.called_on(made, on);
    }
    return through == kNoId ? out : read_through(n, r, through, out);
}

bool Generator::trailing(TSNode n, const NodeRule& r, std::string_view callee, int depth) {
    const auto cut = r.arguments.find('/');
    const auto holder = part(n, std::string_view(r.arguments).substr(0, cut));
    const auto arguments = field(n, r.arguments);
    bool any = false;
    const auto walk = [&] {
        for (const auto c : named(holder)) {
            if (!ts_node_eq(c, arguments)) {
                visit(c, depth + 1);
                any = true;
            }
        }
    };
    if (std::ranges::find(rules_.rebinds_self, callee) != rules_.rebinds_self.end()) {
        on_other_self(walk);
    } else {
        walk();
    }
    return any;
}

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
    const auto* cr = rule(callee);
    if (cr == nullptr || cr->role != Role::identifier) {
        (void)expr(callee, depth + 1);
        return store_.unknown();
    }
    // `new Box<Store>()`: the explicit type arguments.
    std::vector<TermId> type_args;
    for (const auto a : named(field(n, r.type_parameters))) {
        type_args.push_back(annotation(a, depth + 1));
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

TermId Generator::operation(TSNode n, int depth) {
    const auto rows = index_.all_rows(ts_node_type(n));
    const auto field_name = rule(n)->field;
    std::vector<std::string_view> operators;
    each_child(n, [&](TSNode c, const char* held) {
        if (held != nullptr && held == field_name) {
            operators.push_back(text(c));
        }
    });
    const NodeRule* sides = nullptr; // `a || b`: one of the two
    for (const auto* r : rows) {
        if (r->role == Role::operator_ && !r->alternatives.empty() && operators.size() == 1 &&
            std::ranges::find(r->operators, operators.front()) != r->operators.end()) {
            sides = r;
        }
    }
    if (sides != nullptr) {
        return branch(n, *sides, depth);
    }
    std::vector<TermId> operands;
    for (const auto c : named(n)) {
        const auto operand = expr(c, depth + 1);
        if (!ts_node_is_extra(c)) {
            operands.push_back(operand);
        }
    }
    for (const auto* r : rows) {
        if (r->role == Role::operator_ && r->alternatives.empty() &&
            (r->operators.empty() ||
             (!operators.empty() && std::ranges::all_of(operators, [&](std::string_view op) {
                 return std::ranges::find(r->operators, op) != r->operators.end();
             })))) {
            return built_in(store_.prim(r->type), operands, n);
        }
    }
    return store_.unknown();
}

} // namespace ulsp::analysis::types::detail
