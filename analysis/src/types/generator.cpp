#include "generator.hpp"

#include "analysis/parse/children.hpp"
#include "analysis/parse/ts_handles.hpp"
#include "engine/core/error.hpp"
#include "go_types.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

Generator::Generator(const RuleIndex& index, std::string_view source, Solver& solver,
                     std::vector<Site>& sites, Checks& checks, const InferOptions& options)
    : index_(index), rules_(index.rules()), source_(source), solver_(solver),
      store_(solver.store()), sites_(sites), checks_(checks), stop_(options.stop),
      provided_(options.provided, store_, source),
      holds_anything_(solver.doubts().dynamic && !rules_.closed_classes) {}

bool Generator::run(TSNode root) {
    walk_.start();
    cursor_.emplace(root);
    if (!rules_.metatables.empty()) {
        find_metatable_classes(root);
    }
    if (!rules_.nested_types.empty()) {
        nesting_ = store_.intern("");
        place_ = store_.place(nesting_);
        find_declared_types(root);
    }
    if (rules_.style == Style::kotlin) {
        find_extensions(root);
    }
    push_scope({});
    hoist(root, 0);
    children(root, 0);
    pop_scope();
    close_slots();
    if (!cancelled_) {
        solver_.finish();
    }
    return !cancelled_;
}

// ---- helpers ----------------------------------------------------------------

bool Generator::plain(std::span<const TSNode> args) const {
    return std::ranges::all_of(args, [this](TSNode a) {
        const auto* r = rule(a);
        return r != nullptr && r->role != Role::annotation;
    });
}

Provenance Generator::why(TSNode n, std::string_view rule) const {
    if (n.id == nullptr) { // ts_node_is_null, without a call per constraint
        return {.span = {}, .line = 0, .column = 0, .rule = rule};
    }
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
    if (n.id == nullptr) { // ts_node_is_null, without a call per site
        return;            // a name that error recovery left out
    }
    sites_.push_back({.span = {.begin = ts_node_start_byte(n), .end = ts_node_end_byte(n)},
                      .kind = kind,
                      .place = place_,
                      .origin = type,
                      .type = type});
}

Binding* Generator::lookup(std::string_view name) {
    bool isolated = false;
    bool rebound = false;
    bool inherits = false;
    Seen seen(rules_);
    for (auto s = scopes_.rbegin(); s != scopes_.rend(); ++s) {
        if (!seen(*s) || (s->head && rules_.style == Style::python)) {
            continue; // `def run(self, size=size)`: not the parameter
        }
        if (const auto it = s->names.find(name); it != s->names.end()) {
            if (s->members && rebound) {
                return nullptr; // or the other object's: not known which
            }
            if (s->members && inherits && store_.term(it->second.type).kind != TermKind::statics) {
                return past_bases(name, s, it->second);
            }
            if (it->second.attribute_of != kNoId) {
                it->second.type = store_.fresh_var(solver_.level());
                solver_.add_read(it->second.attribute_of, store_.intern(name), it->second.type,
                                 why(TSNode{}, "member"));
            }
            if (!isolated || it->second.constant) {
                return &it->second;
            }
        }
        isolated = isolated || s->isolated;
        rebound = rebound || s->rebound;
        inherits = inherits || s->inherits != kNoId;
    }
    return nullptr;
}

Binding* Generator::past_bases(std::string_view name,
                               const std::vector<Scope>::reverse_iterator& around, Binding outer) {
    Binding* nearest = nullptr;
    for (auto s = around; s != scopes_.rbegin();) {
        --s;
        if (s->inherits == kNoId) {
            continue;
        }
        const auto read = store_.fresh_var(0);
        solver_.add_read(s->inherits, store_.intern(name), read, why(TSNode{}, "member"),
                         {.type = outer.type, .called = false});
        outer = {.type = read, .annotated = true, .scheme = std::nullopt, .arity = kNoId};
        nearest = &s->names.insert_or_assign(std::string(name), outer).first->second;
    }
    return nearest;
}

bool Generator::own_members() const {
    for (auto s = scopes_.rbegin(); s != scopes_.rend() && !s->members; ++s) {
        if (s->rebound) {
            return false;
        }
    }
    return true;
}

void Generator::on_other_self(const std::function<void()>& body) {
    self_.push_back(store_.unknown());
    push_scope({});
    scopes_.back().rebound = true;
    body();
    pop_scope();
    self_.pop_back();
}

TermId Generator::named_type(std::string_view name, int depth) {
    Seen seen(rules_);
    for (auto i = scopes_.size(); i-- > 0;) {
        if (!seen(scopes_[i])) {
            continue;
        }
        if (const auto p = scopes_[i].type_params.find(name); p != scopes_[i].type_params.end()) {
            return p->second;
        }
        if (const auto it = scopes_[i].aliases.find(name); it != scopes_[i].aliases.end()) {
            return it->second;
        }
        if (const auto nominal = scopes_[i].nominals.find(name);
            nominal != scopes_[i].nominals.end()) {
            return store_.nominal(nominal->second);
        }
        if (scopes_[i].below.contains(name)) {
            return store_.unknown();
        }
        const auto pending = scopes_[i].pending_aliases.find(name);
        if (pending == scopes_[i].pending_aliases.end()) {
            continue;
        }
        return expand_alias(i, name, depth);
    }
    return kNoId;
}

void Generator::declare(std::string_view name, Binding b) {
    scopes_.back().names.insert_or_assign(std::string(name), std::move(b));
}

std::vector<TermId> Generator::push_scope(TSNode type_params, std::span<const TermId> canonical) {
    scopes_.emplace_back().variables = variables_.size();
    std::vector<TermId> out;
    auto parameters = named(type_params);
    std::erase_if(parameters, [this](TSNode p) { return no_type(p); });
    for (const auto p : parameters) {
        // The names: the `name` field (Go holds several: `[K, V any]`), else
        // the first named child the rules know (Java `T extends Shape`, Kotlin
        // `reified T`), else the node.
        const auto children = named(p);
        auto names = fields(p, "name");
        std::erase_if(names, [](TSNode c) { // Swift calls the bound of `T: Shape` a name too
            return !std::string_view(ts_node_type(c)).ends_with("identifier");
        });
        if (names.empty()) {
            const auto known =
                std::ranges::find_if(children, [this](TSNode c) { return rule(c) != nullptr; });
            names.push_back(known != children.end() ? *known : children.empty() ? p : children[0]);
        }
        // A default still permits explicit substitution. Preserve the
        // variable unless a real constraint bounds it.
        const auto fallback = field(p, "value");
        const bool bounded = std::ranges::any_of(children, [&](TSNode c) {
            return !ts_node_eq(c, fallback) &&
                   std::ranges::none_of(names, [&](TSNode n) { return ts_node_eq(c, n); });
        });
        for (const auto name : names) {
            auto t = store_.unknown();
            if (canonical.size() == parameters.size() && out.size() < canonical.size()) {
                t = canonical[out.size()];
            } else if (!bounded) {
                t = store_.fresh_var(solver_.level());
                solver_.doubts().type_parameters.insert(store_.term(t).name);
            }
            scopes_.back().type_params.insert_or_assign(std::string(text(name)), t);
            out.push_back(t);
        }
    }
    return out;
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
    parse::TreeCursor cursor(root);
    bool more = true;
    while (more && !cancelled()) {
        const auto n = cursor.node();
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
        if (ts_tree_cursor_goto_first_child(cursor.get())) {
            continue;
        }
        while (!ts_tree_cursor_goto_next_sibling(cursor.get())) {
            if (!ts_tree_cursor_goto_parent(cursor.get())) {
                more = false;
                break;
            }
        }
    }
}

// ---- statements -------------------------------------------------------------

void Generator::children(TSNode n, int depth) {
    for (const auto c : named(n)) {
        visit(c, depth + 1);
    }
}

void Generator::visit(TSNode n, int depth) {
    const NodeRule* r = nullptr;
    for (;;) {
        if (too_deep(depth) || cancelled()) {
            incomplete_ = true;
            return;
        }
        r = rule(n);
        if (r == nullptr || r->role == Role::declares) {
            const auto binds = index_.binds(n);
            if (binds != RuleIndex::Binds::none && rebinds(n, binds, depth)) {
                return;
            }
        }
        if (r != nullptr) {
            break;
        }
        if (GoTypes(*this).gives(n, depth)) {
            return;
        }
        // `if (a) {} else if (b) {} else if ...` is a list that the grammar nests: the last child
        // is read where the node is, or the thirtieth branch is too deep.
        const auto inner = hands_on(n, depth) ? std::vector<TSNode>{} : named(n);
        if (inner.empty()) {
            return;
        }
        for (const auto c : std::span(inner).first(inner.size() - 1)) {
            visit(c, depth + 1);
        }
        n = inner.back();
    }
    switch (r->role) {
    case Role::binding:
        if (!required_module(n, *r)) {
            (void)binding(n, *r, depth);
        }
        return;
    case Role::sequence:
    case Role::branch:
        if (r->block) {
            push_scope({});
        }
        children(n, depth); // a statement: nothing reads its value
        if (r->block) {
            pop_scope();
        }
        return;
    case Role::function:
        named_function(n, *r, depth);
        return;
    case Role::switch_:
        (void)switch_(n, *r, depth);
        return;
    case Role::class_:
        klass(n, *r, depth);
        return;
    case Role::return_: {
        if (!r->operators.empty() &&
            (ts_node_child_count(n) == 0 ||
             std::ranges::find(r->operators, ts_node_type(ts_node_child(n, 0))) ==
                 r->operators.end())) {
            children(n, depth); // Kotlin `throw x`, `return@each x`: the same node
            return;
        }
        auto values = named(n);
        if (values.size() == 1 && !r->arguments.empty() &&
            ts_node_type(values.front()) == r->arguments) {
            values = named(values.front());
            if (values.size() > 1) { // Ruby `return a, b`: an array
                for (const auto part : values) {
                    (void)expr(part, depth + 1);
                }
                if (!fns_.empty()) {
                    return_value(store_.unknown(), n);
                }
                return;
            }
        }
        // A bare `return` gives null where every call has a value (Ruby,
        // PHP, Python, JavaScript, Lua); elsewhere it ends a function of none.
        const auto v = !values.empty()      ? expr(values.front(), depth + 1)
                       : bare_return_null() ? nil()
                                            : kNoId;
        if (v != kNoId && !fns_.empty()) {
            return_value(v, n);
        }
        return;
    }
    case Role::scope:
        if (rules_.style == Style::python && !r->names.empty()) {
            comprehension(n, *r, depth);
            return;
        }
        scope(n, *r, depth);
        return;
    case Role::declares:
        declares(n, *r, depth);
        return;
    case Role::annotation:
    case Role::parameter:
    case Role::field:
    case Role::declarator: // read by the declaration around it
    case Role::pattern:
        return;
    case Role::tokens:
        macro(n, *r, depth);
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
    case Role::unwrap:
    case Role::array:
    case Role::index:
    case Role::identifier:
    case Role::self:
        (void)expr(n, depth);
        return;
    }
}

} // namespace ulsp::analysis::types::detail
