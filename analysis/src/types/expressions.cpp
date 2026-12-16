// Expressions: each node's type, by its rule's role.
#include "generator.hpp"

#include <algorithm>
#include <cctype>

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
            children(n, depth); // what it interpolates
        }
        if (const auto type = literal(n); !type.empty()) {
            return store_.prim(type);
        }
        return store_.unknown(); // a prefix no row lists, and no default row
    case Role::identifier:
        return identifier(n);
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
        const auto inner = named(n);
        for (std::size_t i = 1; i < inner.size(); ++i) {
            (void)expr(inner[i], depth + 1); // Lua `return a, b`: only `a` is the value
        }
        return inner.empty() ? store_.unknown() : expr(inner.front(), depth + 1);
    }
    case Role::cast: {
        if (!r->annotation.empty()) {
            // The type first, the value last (Java `(Store) s`): named fields.
            (void)expr(field(n, r->value), depth + 1);
            return annotation(field(n, r->annotation), depth + 1);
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
    case Role::annotation:
    case Role::parameter:
    case Role::field:
    case Role::return_:
    case Role::scope:
    case Role::declares:
        visit(n, depth);
        return store_.unknown();
    }
    return store_.unknown();
}

std::string_view Generator::literal(TSNode n) const {
    // `b'x'`: the prefix before the quote picks the row (Python bytes); a
    // row listing no prefixes is the default.
    const auto spelled = text(n);
    std::string prefix(spelled.substr(0, std::min(spelled.find_first_of("'\"`"), spelled.size())));
    std::ranges::transform(prefix, prefix.begin(),
                           [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    const NodeRule* fallback = nullptr;
    for (const auto* r : by_node_.find(std::string_view(ts_node_type(n)))->second) {
        if (r->role != Role::literal) {
            continue;
        }
        // `1j`: a suffix (any case) picks the row too (Python complex).
        if (!r->modifier.empty()) {
            const auto lower = [](unsigned char c) { return std::tolower(c); };
            if (spelled.size() >= r->modifier.size() &&
                std::ranges::equal(spelled.substr(spelled.size() - r->modifier.size()), r->modifier,
                                   {}, lower, lower)) {
                return r->type;
            }
            continue;
        }
        if (r->operators.empty()) {
            fallback = fallback == nullptr ? r : fallback;
        } else if (std::ranges::find(r->operators, prefix) != r->operators.end()) {
            return r->type;
        }
    }
    return fallback == nullptr ? std::string_view{} : std::string_view(fallback->type);
}

TermId Generator::identifier(TSNode n) {
    if (rule(n)->constant) {
        return constant(n);
    }
    auto* b = lookup(text(n));
    if (b == nullptr) {
        if (rules_.self_calls) {
            return self_call(n, {});
        }
        return store_.unknown(); // imported or global: the resolver's business
    }
    site(n, SiteKind::name, b->type);
    return b->scheme ? solver_.instantiate(*b->scheme) : b->type;
}

TermId Generator::member(TSNode n, const NodeRule& r, int depth, TermId* object) {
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
    return read_member(obj, field(n, r.property), n);
}

TermId Generator::receiver(TSNode n, int depth) {
    const auto* r = rule(n);
    if (rules_.static_receivers && r != nullptr && r->role == Role::identifier &&
        lookup(text(n)) == nullptr) {
        return solver_.foreign_class(store_.intern(text(n)));
    }
    return expr(n, depth);
}

TermId Generator::read_member(TermId obj, TSNode property, TSNode at) {
    if (ts_node_is_null(property)) {
        return store_.unknown();
    }
    const auto out = store_.fresh_var(solver_.level());
    solver_.add({.kind = ConstraintKind::member_read,
                 .a = obj,
                 .b = out,
                 .member = store_.intern(text(property)),
                 .first = 0,
                 .count = 0,
                 .why = why(at, "member")});
    site(property, SiteKind::receiver, obj);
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
    const auto member_callee = cr != nullptr && cr->role == Role::member;
    const auto called = text(member_callee ? field(callee, cr->property) : callee);
    const bool lambda = trailing(n, r, called, depth);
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
    const bool counted = rules_.strict_arity && plain(arg_nodes);
    if (!ts_node_is_null(receiver)) {
        // A receiver nothing in this file binds (`Repo.create()`) is unknown:
        // a class, a statically imported or an inherited field — only the
        // resolver, which sees imports and bases, can tell which.
        const auto obj = this->receiver(receiver, depth + 1);
        callee_type = read_member(obj, callee, n);
        if (counted) {
            checks_.method_calls.push_back(
                {.receiver = obj,
                 .member = store_.intern(text(callee)),
                 .argc = static_cast<std::uint32_t>(arg_nodes.size()),
                 .span = {.begin = ts_node_start_byte(n), .end = ts_node_end_byte(n)}});
        }
    } else if (cr != nullptr && cr->role == Role::member) {
        TermId obj = kNoId;
        callee_type = member(callee, *cr, depth + 1, &obj);
        if (lambda && arg_nodes.empty() &&
            std::ranges::find(rules_.returns_receiver, called) != rules_.returns_receiver.end()) {
            return obj; // Kotlin `repo.apply { ... }`
        }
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
    solver_.add_call(callee_type, args, out, why(n, "call"));
    return out;
}

bool Generator::trailing(TSNode n, const NodeRule& r, std::string_view callee, int depth) {
    const auto cut = r.arguments.find('/');
    if (cut == std::string::npos) {
        return false;
    }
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
    const auto& rows = by_node_.find(std::string_view(ts_node_type(n)))->second;
    const auto field_name = rule(n)->field;
    std::vector<std::string_view> operators;
    for (std::uint32_t i = 0; i < ts_node_child_count(n); ++i) {
        const char* child_field = ts_node_field_name_for_child(n, i);
        if (child_field != nullptr && child_field == field_name) {
            operators.push_back(text(ts_node_child(n, i)));
        }
    }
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
    for (const auto c : named(n)) {
        (void)expr(c, depth + 1);
    }
    for (const auto* r : rows) {
        if (r->role == Role::operator_ && r->alternatives.empty() &&
            (r->operators.empty() ||
             (!operators.empty() && std::ranges::all_of(operators, [&](std::string_view op) {
                 return std::ranges::find(r->operators, op) != r->operators.end();
             })))) {
            return store_.prim(r->type);
        }
    }
    return store_.unknown();
}

TermId Generator::record(TSNode n, const NodeRule& r, int depth) {
    std::vector<Sym> labels;
    std::vector<TermId> types;
    bool closed = true;
    for (const auto c : named(n)) {
        const std::string_view type = ts_node_type(c);
        if (type == r.field) {
            const auto key = field(c, r.key);
            const auto value = expr(field(c, r.value), depth + 1);
            const auto* kr = rule(key);
            if (ts_node_is_null(key) ||
                (kr != nullptr && kr->role != Role::identifier && kr->role != Role::literal)) {
                closed = false; // a computed key
                continue;
            }
            auto label = text(key);
            const bool quoted = label.size() >= 2 &&
                                (label.front() == '"' || label.front() == '\'') &&
                                label.back() == label.front();
            if (quoted) {
                label = label.substr(1, label.size() - 2); // "quoted": the content
            }
            labels.push_back(store_.intern(label));
            types.push_back(value);
            site(key, SiteKind::member, value);
        } else if (type == r.shorthand) {
            labels.push_back(store_.intern(text(c)));
            auto* b = lookup(text(c));
            types.push_back(b == nullptr ? store_.unknown() : b->type);
        } else {
            (void)expr(c, depth + 1); // a spread or a method: the shape is not all known
            closed = false;
        }
    }
    return closed ? store_.record(labels, types) : store_.unknown();
}

TermId Generator::table(TSNode n, const NodeRule& r, int depth) {
    const auto t = solver_.new_table();
    for (const auto c : named(n)) {
        if (std::string_view(ts_node_type(c)) != r.field) {
            (void)expr(c, depth + 1);
            continue;
        }
        const auto key = field(c, r.key);
        const auto value = expr(field(c, r.value), depth + 1);
        const auto* kr = rule(key);
        if (ts_node_is_null(key) || kr == nullptr || kr->role != Role::identifier) {
            continue; // positional or computed: not a named field
        }
        solver_.add({.kind = ConstraintKind::member_write,
                     .a = t,
                     .b = value,
                     .member = store_.intern(text(key)),
                     .first = 0,
                     .count = 0,
                     .why = why(c, "table")});
        site(key, SiteKind::member, value);
    }
    return t;
}

} // namespace ulsp::analysis::types::detail
