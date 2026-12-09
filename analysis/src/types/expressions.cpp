// Expressions and type annotations: each node's type, by its rule's role.
#include "generator.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::analysis::types::detail {

TermId Generator::expr(TSNode n, int depth) {
    if (ts_node_is_null(n) || depth > kMaxNodeDepth || cancelled()) {
        return store_.unknown();
    }
    const auto* r = rule(n);
    if (r == nullptr) {
        children(n, depth); // calls inside an unknown construct still get typed
        return store_.unknown();
    }
    switch (r->role) {
    case Role::literal:
        if (const auto type = literal(n); !type.empty()) {
            return store_.prim(type);
        }
        return store_.unknown(); // a prefix no row lists, and no default row
    case Role::identifier:
        return identifier(n);
    case Role::self:
        return self_.empty() ? store_.unknown() : self_.back();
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
        const auto inner = named(n);
        for (std::size_t i = 1; i < inner.size(); ++i) {
            (void)expr(inner[i], depth + 1); // Lua `return a, b`: only `a` is the value
        }
        return inner.empty() ? store_.unknown() : expr(inner.front(), depth + 1);
    }
    case Role::cast: {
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
        binding(n, *r, depth);
        return store_.unknown();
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
    auto* b = lookup(text(n));
    if (b == nullptr) {
        return store_.unknown(); // imported or global: the resolver's business
    }
    site(n, SiteKind::name, b->type);
    return b->scheme ? solver_.instantiate(*b->scheme) : b->type;
}

TermId Generator::member(TSNode n, const NodeRule& r, int depth, TermId* object) {
    const auto object_node = field(n, r.object);
    const auto obj = expr(object_node, depth + 1);
    if (object != nullptr) {
        *object = obj;
    }
    const auto property = field(n, r.property);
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
                 .why = why(n, "member")});
    site(property, SiteKind::receiver, obj);
    site(property, SiteKind::member, out);
    return out;
}

TermId Generator::call(TSNode n, const NodeRule& r, int depth) {
    const auto callee = field(n, r.callee);
    const auto arg_nodes = named(field(n, r.arguments));
    const auto* cr = rule(callee);
    const bool bare = cr != nullptr && cr->role == Role::identifier;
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
    if (cr != nullptr && cr->role == Role::member) {
        TermId obj = kNoId;
        callee_type = member(callee, *cr, depth + 1, &obj);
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
        return store_.external(store_.intern(text(callee)));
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

TermId Generator::construct(TSNode n, const NodeRule& r, int depth) {
    const auto callee = field(n, r.callee);
    for (const auto a : named(field(n, r.arguments))) {
        (void)expr(a, depth + 1);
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
    for (const auto c : named(n)) {
        (void)expr(c, depth + 1);
    }
    for (const auto* r : rows) {
        if (r->role == Role::operator_ &&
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

TermId Generator::annotation(TSNode n, int depth) {
    const auto* r = annotation_rule(n);
    if (depth > kMaxNodeDepth) {
        ++annotation_cutoffs_;
        return store_.unknown();
    }
    if (r == nullptr || cancelled()) {
        return store_.unknown();
    }
    const auto inner = named(n);
    auto by_text = [&](std::string_view name) {
        if (const auto local = named_type(name, depth); local != kNoId) {
            return local;
        }
        if (std::ranges::find(rules_.opaque, name) != rules_.opaque.end()) {
            return store_.unknown();
        }
        if (std::ranges::find(rules_.primitives, name) != rules_.primitives.end()) {
            return store_.prim(name); // Python `int`: the type the literal `1` has
        }
        return store_.nominal(store_.intern(name));
    };
    switch (r->form) {
    case AnnotationForm::wrapper:
        return inner.empty() ? store_.unknown() : annotation(inner.front(), depth + 1);
    case AnnotationForm::primitive: {
        const auto name = text(n);
        if (std::ranges::find(rules_.opaque, name) != rules_.opaque.end()) {
            return store_.unknown();
        }
        return store_.prim(name);
    }
    case AnnotationForm::named: {
        auto name = text(n);
        if (name.size() >= 2 && (name.front() == '"' || name.front() == '\'') &&
            name.back() == name.front()) {
            name = name.substr(1, name.size() - 2); // Python's forward reference `'Repo'`
        }
        return by_text(name);
    }
    case AnnotationForm::generic: {
        // Absent fields: the first named child names it, the last holds the
        // arguments (Python `list[int]`).
        const auto name =
            r->name.empty() ? (inner.empty() ? TSNode{} : inner.front()) : field(n, r->name);
        const auto list = r->arguments.empty() ? (inner.empty() ? TSNode{} : inner.back())
                                               : field(n, r->arguments);
        std::vector<TermId> args;
        for (const auto a : named(list)) {
            args.push_back(annotation(a, depth + 1));
        }
        const auto spelled = text(name);
        if (!rules_.union_type.empty() && spelled == rules_.union_type) {
            return store_.union_of(args);
        }
        if (!rules_.optional_type.empty() && spelled == rules_.optional_type && args.size() == 1 &&
            !rules_.nullish.empty()) {
            args.push_back(store_.prim(rules_.nullish.front()));
            return store_.union_of(args);
        }
        const auto base = by_text(spelled);
        if (store_.term(base).kind != TermKind::nominal) {
            return store_.unknown(); // an alias or a parameter applied: not read
        }
        return store_.nominal(store_.term(base).name, args);
    }
    case AnnotationForm::array: {
        if (inner.empty() || rules_.array_type.empty()) {
            return store_.unknown();
        }
        const std::vector<TermId> args{annotation(inner.front(), depth + 1)};
        return store_.nominal(store_.intern(rules_.array_type), args);
    }
    case AnnotationForm::union_: {
        if (!r->operators.empty() &&
            std::ranges::find(r->operators, text(field(n, "operator"))) == r->operators.end()) {
            return store_.unknown();
        }
        std::vector<TermId> members;
        members.reserve(inner.size());
        for (const auto m : inner) {
            members.push_back(annotation(m, depth + 1));
        }
        return store_.union_of(members);
    }
    case AnnotationForm::literal: {
        const auto name = text(n);
        if (std::ranges::find(rules_.nullish, name) != rules_.nullish.end()) {
            return store_.prim(name);
        }
        return store_.unknown();
    }
    }
    return store_.unknown();
}

} // namespace ulsp::analysis::types::detail
