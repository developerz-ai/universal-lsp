#include "generator.hpp"

#include "analysis/parse/ts_handles.hpp"
#include "engine/core/error.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

Generator::Generator(const TypeRules& rules, std::string_view source, Solver& solver,
                     std::vector<Site>& sites, Checks& checks, const std::stop_token& stop)
    : rules_(rules), source_(source), solver_(solver), store_(solver.store()), sites_(sites),
      checks_(checks), stop_(stop) {
    for (const auto& r : rules.nodes) {
        by_node_[r.node].push_back(&r);
        instance_parameters_ = instance_parameters_ || (r.role == Role::parameter && r.method);
        property_parameters_ =
            property_parameters_ || (r.role == Role::parameter && !r.property.empty());
        declarator_rows_ =
            declarator_rows_ || (r.role == Role::binding && !r.names.empty() && r.values.empty());
    }
}

bool Generator::run(TSNode root) {
    stack_base_ = stack_mark();
    index_language(ts_node_language(root));
    cursor_.emplace(root);
    if (!rules_.metatables.empty()) {
        find_metatable_classes(root);
    }
    if (!rules_.nested_types.empty()) {
        nesting_ = store_.intern("");
        place_ = store_.place(nesting_);
        find_declared_types(root);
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

void Generator::index_language(const TSLanguage* language) {
    const auto symbols = ts_language_symbol_count(language);
    by_symbol_.reserve(symbols);
    for (std::uint32_t s = 0; s < symbols; ++s) {
        by_symbol_.push_back(
            rows_named(ts_language_symbol_name(language, static_cast<TSSymbol>(s))));
    }
    const auto fields = ts_language_field_count(language);
    for (std::uint32_t f = 1; f <= fields; ++f) { // field ids start at 1
        const auto id = static_cast<TSFieldId>(f);
        fields_.emplace(ts_language_field_name_for_id(language, id), id);
    }
}

Generator::Rows Generator::rows_named(std::string_view type) const {
    const auto it = by_node_.find(type);
    if (it == by_node_.end()) {
        return {};
    }
    const auto& rows = it->second;
    const auto annotation = std::ranges::find(rows, Role::annotation, &NodeRule::role);
    const auto outside =
        std::ranges::find_if(rows, [](const NodeRule* r) { return r->role != Role::annotation; });
    // Only an annotation row: outside an annotation the node is not read,
    // and it is no expression (TypeScript's type nodes).
    return {.outside = outside == rows.end() ? rows.front() : *outside,
            .annotation = annotation == rows.end() ? nullptr : *annotation};
}

Generator::Rows Generator::rows(TSNode n) const {
    if (ts_node_is_null(n)) {
        return {};
    }
    const auto symbol = ts_node_symbol(n);
    // An ERROR node's symbol is no index into the grammar's.
    return symbol < by_symbol_.size() ? by_symbol_[symbol] : rows_named(ts_node_type(n));
}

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

Generator::Binding* Generator::lookup(std::string_view name) {
    bool isolated = false;
    bool rebound = false;
    for (auto s = scopes_.rbegin(); s != scopes_.rend(); ++s) {
        if (const auto it = s->names.find(name); it != s->names.end()) {
            if (s->members && rebound) {
                return nullptr; // or the other object's: not known which
            }
            if (!isolated || it->second.constant) {
                return &it->second;
            }
        }
        isolated = isolated || s->isolated;
        rebound = rebound || s->rebound;
    }
    return nullptr;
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
    for (auto i = scopes_.size(); i-- > 0;) {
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
    scopes_.emplace_back();
    std::vector<TermId> out;
    const auto parameters = named(type_params);
    for (const auto p : parameters) {
        // The names: the `name` field (Go holds several: `[K, V any]`), else
        // the first named child the rules know (Java `T extends Shape`, Kotlin
        // `reified T`), else the node.
        const auto children = named(p);
        auto names = fields(p, "name");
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

Sym Generator::declare_nominal(TSNode name) {
    const auto spelling = text(name);
    if (!rules_.nested_types.empty()) {
        return store_.intern(
            type_path(spelling, owners_.empty() ? std::string_view{} : owners_.back()));
    }
    if (rules_.style == Style::lua || scopes_.size() == 1) {
        return store_.intern(spelling);
    }
    auto& declarations = scopes_.back().nominals;
    if (const auto existing = declarations.find(spelling); existing != declarations.end()) {
        return existing->second; // reuse the hoisted identity; TS interfaces can merge
    }
    const auto scoped = store_.scoped_name(spelling, ts_node_start_byte(name));
    declarations.emplace(std::string(spelling), scoped);
    return scoped;
}

void Generator::hoist(TSNode block, int depth) {
    if (depth > 2 || rules_.self_calls) {
        return; // methods and constants are no names of a scope there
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
        if (r->role == Role::function && !ts_node_is_null(field(c, r->object))) {
            continue; // a method of its receiver's type, no name of this scope
        }
        if (r->role == Role::function && !scopes_.back().names.contains(text(name))) {
            // One level deeper than here: the function's own variables are
            // generalized when its body is done (named_function).
            declare(text(name), {.type = store_.fresh_var(solver_.level() + 1),
                                 .annotated = false,
                                 .scheme = std::nullopt,
                                 .arity = kNoId});
        } else if (r->role == Role::class_ && !alias(c, *r)) {
            declare(text(name), {.type = store_.statics(declare_nominal(name)),
                                 .annotated = true,
                                 .scheme = std::nullopt,
                                 .arity = kNoId,
                                 .constant = true}); // read in an isolated body too (PHP)
        }
    }
}

void Generator::visit(TSNode n, int depth) {
    if (too_deep(depth) || cancelled()) {
        incomplete_ = true;
        return;
    }
    const auto* r = rule(n);
    if (r == nullptr) {
        children(n, depth);
        return;
    }
    switch (r->role) {
    case Role::binding:
        (void)binding(n, *r, depth);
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
    case Role::class_:
        klass(n, *r, depth);
        return;
    case Role::return_: {
        if (!r->operators.empty() &&
            std::ranges::find(r->operators, ts_node_type(ts_node_child(n, 0))) ==
                r->operators.end()) {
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
        const auto v = values.empty() ? kNoId : expr(values.front(), depth + 1);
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

} // namespace ulsp::analysis::types::detail
