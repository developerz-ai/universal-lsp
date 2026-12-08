#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

Generator::Generator(const TypeRules& rules, std::string_view source, Solver& solver,
                     std::vector<Site>& sites, const std::stop_token& stop)
    : rules_(rules), source_(source), solver_(solver), store_(solver.store()), sites_(sites),
      stop_(stop) {
    for (const auto& r : rules.nodes) {
        by_node_[r.node].push_back(&r);
    }
}

bool Generator::run(TSNode root) {
    if (!rules_.metatables.empty()) {
        find_metatable_classes(root);
    }
    push_scope({});
    hoist(root, 0);
    children(root, 0);
    pop_scope();
    if (!cancelled_) {
        solver_.solve();
    }
    return !cancelled_;
}

// ---- helpers ----------------------------------------------------------------

const NodeRule* Generator::rule(TSNode n) const {
    if (ts_node_is_null(n)) {
        return nullptr;
    }
    const auto it = by_node_.find(std::string_view(ts_node_type(n)));
    return it == by_node_.end() ? nullptr : it->second.front();
}

std::string_view Generator::text(TSNode n) const {
    const auto b = ts_node_start_byte(n);
    const auto e = ts_node_end_byte(n);
    return b <= e && e <= source_.size() ? source_.substr(b, e - b) : std::string_view{};
}

TSNode Generator::field(TSNode n, const std::string& name) const {
    if (name.empty() || ts_node_is_null(n)) {
        return TSNode{};
    }
    return ts_node_child_by_field_name(n, name.data(), static_cast<std::uint32_t>(name.size()));
}

std::vector<TSNode> Generator::named(TSNode n) const {
    std::vector<TSNode> out;
    if (ts_node_is_null(n)) {
        return out;
    }
    const auto count = ts_node_named_child_count(n);
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto c = ts_node_named_child(n, i);
        if (!ts_node_is_extra(c)) {
            out.push_back(c);
        }
    }
    return out;
}

Provenance Generator::why(TSNode n, std::string_view rule) const {
    const auto p = ts_node_start_point(n);
    return {.span = {.begin = ts_node_start_byte(n), .end = ts_node_end_byte(n)},
            .line = p.row,
            .column = p.column,
            .rule = rule};
}

void Generator::equal(TermId a, TermId b, TSNode at, std::string_view rule) {
    solver_.add({.kind = ConstraintKind::equal,
                 .a = a,
                 .b = b,
                 .member = 0,
                 .first = 0,
                 .count = 0,
                 .why = why(at, rule)});
}

void Generator::flows(TermId a, TermId b, TSNode at, std::string_view rule) {
    solver_.add({.kind = ConstraintKind::flows,
                 .a = a,
                 .b = b,
                 .member = 0,
                 .first = 0,
                 .count = 0,
                 .why = why(at, rule)});
}

void Generator::site(TSNode n, SiteKind kind, TermId type) {
    sites_.push_back({.span = {.begin = ts_node_start_byte(n), .end = ts_node_end_byte(n)},
                      .kind = kind,
                      .origin = type,
                      .type = type});
}

Generator::Binding* Generator::lookup(std::string_view name) {
    for (auto s = scopes_.rbegin(); s != scopes_.rend(); ++s) {
        if (const auto it = s->names.find(name); it != s->names.end()) {
            return &it->second;
        }
    }
    return nullptr;
}

bool Generator::type_param(std::string_view name) const {
    return std::ranges::any_of(scopes_,
                               [name](const Scope& s) { return s.type_params.contains(name); });
}

void Generator::declare(std::string_view name, Binding b) {
    scopes_.back().names.insert_or_assign(std::string(name), std::move(b));
}

void Generator::push_scope(TSNode type_params) {
    scopes_.emplace_back();
    for (const auto p : named(type_params)) {
        const auto name = field(p, "name");
        scopes_.back().type_params.emplace(std::string(text(ts_node_is_null(name) ? p : name)),
                                           true);
    }
}

bool Generator::cancelled() {
    if (!cancelled_ && (++visited_ & 0xFFFU) == 0 && stop_.stop_requested()) {
        cancelled_ = true;
    }
    // Every node visited spends a step of the file's budget, so generation
    // is bounded by the same number as solving: no input makes either
    // unbounded, and an exhausted budget stops the walk (all unknown).
    return cancelled_ || !solver_.spend();
}

TermId Generator::self_of(TSNode object, TermId object_type) {
    const auto name = text(object);
    if (metatable_classes_.contains(name)) {
        return store_.nominal(store_.intern(name));
    }
    return object_type;
}

void Generator::find_metatable_classes(TSNode root) {
    // Iterative: the walk must not recurse on the tree's depth.
    TSTreeCursor cursor = ts_tree_cursor_new(root);
    bool more = true;
    while (more && !cancelled()) {
        const auto n = ts_tree_cursor_current_node(&cursor);
        const auto* r = rule(n);
        if (r != nullptr && r->role == Role::call) {
            const auto callee = text(field(n, r->callee));
            for (const auto& m : rules_.metatables) {
                const auto args = named(field(n, r->arguments));
                if (callee == m.call && m.argument >= 1 && m.argument <= args.size()) {
                    const auto cls = args[m.argument - 1];
                    const auto* cr = rule(cls);
                    if (cr != nullptr && cr->role == Role::identifier) {
                        metatable_classes_.emplace(std::string(text(cls)), true);
                    }
                }
            }
        }
        if (ts_tree_cursor_goto_first_child(&cursor)) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(&cursor)) {
            if (!ts_tree_cursor_goto_parent(&cursor)) {
                more = false;
                break;
            }
        }
    }
    ts_tree_cursor_delete(&cursor);
}

// ---- statements -------------------------------------------------------------

void Generator::children(TSNode n, int depth) {
    for (const auto c : named(n)) {
        visit(c, depth + 1);
    }
}

void Generator::hoist(TSNode block, int depth) {
    if (depth > 2) {
        return;
    }
    for (const auto c : named(block)) {
        const auto* r = rule(c);
        if (r == nullptr) {
            hoist(c, depth + 1); // through wrappers: `export function f`
            continue;
        }
        const auto name = field(c, r->name);
        const auto* nr = rule(name);
        if (ts_node_is_null(name) || (nr != nullptr && nr->role == Role::member)) {
            continue;
        }
        if (r->role == Role::function && !scopes_.back().names.contains(text(name))) {
            // One level deeper than here: the function's own variables are
            // generalized when its body is done (named_function).
            declare(text(name), {.type = store_.fresh_var(solver_.level() + 1),
                                 .annotated = false,
                                 .scheme = std::nullopt});
        } else if (r->role == Role::class_) {
            declare(text(name), {.type = store_.statics(store_.intern(text(name))),
                                 .annotated = true,
                                 .scheme = std::nullopt});
        }
    }
}

void Generator::visit(TSNode n, int depth) {
    if (depth > kMaxNodeDepth || cancelled()) {
        return;
    }
    const auto* r = rule(n);
    if (r == nullptr) {
        children(n, depth);
        return;
    }
    switch (r->role) {
    case Role::binding:
        binding(n, *r, depth);
        return;
    case Role::function:
        named_function(n, *r, depth);
        return;
    case Role::class_:
        klass(n, *r, depth);
        return;
    case Role::return_: {
        const auto values = named(n);
        const auto v = values.empty() ? kNoId : expr(values.front(), depth + 1);
        if (v != kNoId && !fns_.empty()) {
            const auto& fn = fns_.back();
            if (fn.annotated) {
                flows(v, fn.result, n, "return");
            } else {
                equal(fn.result, v, n, "return");
            }
        }
        return;
    }
    case Role::scope:
        push_scope({});
        hoist(n, 0);
        children(n, depth);
        pop_scope();
        return;
    case Role::declares: {
        const auto target = field(n, r->name);
        if (!ts_node_is_null(target)) {
            declare_unknown(target, depth);
        }
        for (const auto c : named(n)) {
            if (std::string_view(ts_node_type(c)) == r->names) {
                declare_unknown(c, depth);
            } else if (!ts_node_eq(c, target)) {
                visit(c, depth + 1);
            }
        }
        return;
    }
    case Role::annotation:
    case Role::parameter:
    case Role::field:
        return;
    case Role::literal:
    case Role::member:
    case Role::call:
    case Role::construct:
    case Role::operator_:
    case Role::record:
    case Role::table:
    case Role::transparent:
    case Role::cast:
    case Role::await_:
    case Role::array:
    case Role::index:
    case Role::identifier:
    case Role::self:
        (void)expr(n, depth);
        return;
    }
}

void Generator::declare_unknown(TSNode pattern, int depth) {
    if (depth > kMaxNodeDepth || cancelled()) {
        return;
    }
    const std::string_view type = ts_node_type(pattern);
    const auto* r = rule(pattern);
    if ((r != nullptr && r->role == Role::identifier) ||
        type.find("identifier") != std::string_view::npos) {
        if (ts_node_named_child_count(pattern) == 0) {
            declare(text(pattern),
                    {.type = store_.unknown(), .annotated = true, .scheme = std::nullopt});
            return;
        }
    }
    for (const auto c : named(pattern)) {
        declare_unknown(c, depth + 1);
    }
}

void Generator::binding(TSNode n, const NodeRule& r, int depth) {
    const auto parent = ts_node_parent(n);
    const bool declares = !r.assign || (!r.local_under.empty() && !ts_node_is_null(parent) &&
                                        std::string_view(ts_node_type(parent)) == r.local_under);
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
            bind_target(targets[i], i < vs.size() ? vs[i] : kNoId, kNoId, declares, depth + 1);
        }
        return;
    }
    const auto target = field(n, r.name);
    const auto note = field(n, r.annotation);
    const auto annotated = ts_node_is_null(note) ? kNoId : annotation(note, depth + 1);
    const auto value = field(n, r.value);
    if (ts_node_is_null(value)) {
        bind_target(target, kNoId, annotated, declares, depth + 1);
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
                                                     : std::optional<Scheme>(std::move(scheme))});
        site(target, SiteKind::name, x);
        site(target, SiteKind::def_type, result);
        return;
    }
    bind_target(target, expr(value, depth + 1), annotated, declares, depth + 1);
}

void Generator::bind_target(TSNode target, TermId value, TermId annotated, bool declare_it,
                            int depth) {
    if (ts_node_is_null(target)) {
        return;
    }
    const auto* tr = rule(target);
    if (tr != nullptr && tr->role == Role::identifier) {
        const auto name = text(target);
        auto* existing = declare_it ? nullptr : lookup(name);
        if (existing != nullptr) {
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
        const Binding b{.type = x, .annotated = annotated != kNoId, .scheme = std::nullopt};
        if (declare_it) {
            declare(name, b);
        } else {
            // An assignment to a name nothing declared: a global.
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
    // A pattern (destructuring): its names are declared, with no type.
    if (declare_it) {
        declare_unknown(target, depth);
    }
}

} // namespace ulsp::analysis::types::detail
