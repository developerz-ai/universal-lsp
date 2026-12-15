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
        declarator_rows_ =
            declarator_rows_ || (r.role == Role::binding && !r.names.empty() && r.values.empty());
    }
}

bool Generator::run(TSNode root) {
    index_language(ts_node_language(root));
    cursor_.emplace(root);
    if (!rules_.metatables.empty()) {
        find_metatable_classes(root);
    }
    push_scope({});
    hoist(root, 0);
    children(root, 0);
    pop_scope();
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

std::string_view Generator::text(TSNode n) const {
    if (ts_node_is_null(n)) {
        return {}; // an absent field: no text
    }
    const auto b = ts_node_start_byte(n);
    const auto e = ts_node_end_byte(n);
    return b <= e && e <= source_.size() ? source_.substr(b, e - b) : std::string_view{};
}

TSNode Generator::field(TSNode n, const std::string& name) const {
    if (name.empty() || ts_node_is_null(n)) {
        return TSNode{};
    }
    const auto id = fields_.find(std::string_view(name));
    return id == fields_.end() ? TSNode{} : ts_node_child_by_field_id(n, id->second);
}

std::vector<TSNode> Generator::fields(TSNode n, const std::string& name) const {
    std::vector<TSNode> out;
    if (name.empty() || ts_node_is_null(n)) {
        return out;
    }
    const auto count = ts_node_child_count(n);
    for (std::uint32_t i = 0; i < count; ++i) {
        const char* held = ts_node_field_name_for_child(n, i);
        if (held != nullptr && held == name && ts_node_is_named(ts_node_child(n, i))) {
            out.push_back(ts_node_child(n, i));
        }
    }
    return out;
}

std::vector<TSNode> Generator::named(TSNode n) {
    std::vector<TSNode> out;
    if (ts_node_is_null(n)) {
        return out;
    }
    const auto count = ts_node_named_child_count(n);
    out.reserve(count);
    // ts_node_named_child counts from the first child every time: a wide node
    // is read with a cursor, which steps from one sibling to the next.
    constexpr std::uint32_t kWide = 4;
    if (count < kWide) {
        for (std::uint32_t i = 0; i < count; ++i) {
            if (const auto c = ts_node_named_child(n, i); !ts_node_is_extra(c)) {
                out.push_back(c);
            }
        }
        return out;
    }
    if (!cursor_) {
        throw core::InvariantError("types::Generator::named", "no tree is being read",
                                   "call it from run(), which opens the cursor");
    }
    auto& here = *cursor_;
    auto* cursor = here.get();
    ts_tree_cursor_reset(cursor, n);
    for (bool more = ts_tree_cursor_goto_first_child(cursor); more;
         more = ts_tree_cursor_goto_next_sibling(cursor)) {
        if (const auto c = here.node(); ts_node_is_named(c) && !ts_node_is_extra(c)) {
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
        const auto body = pending->second;
        scopes_[i].pending_aliases.erase(pending);
        // Unknown while it is read: a cycle (`type A = B; type B = A`) ends
        // there. Read in the scope it was declared in, not the one using it.
        scopes_[i].aliases.insert_or_assign(std::string(name), store_.unknown());
        std::vector<Scope> inner(
            std::make_move_iterator(scopes_.begin() + static_cast<long>(i) + 1),
            std::make_move_iterator(scopes_.end()));
        scopes_.resize(i + 1);
        const auto cutoffs = annotation_cutoffs_;
        const auto t = annotation(body, depth + 1);
        scopes_.insert(scopes_.end(), std::make_move_iterator(inner.begin()),
                       std::make_move_iterator(inner.end()));
        if (annotation_cutoffs_ != cutoffs) {
            scopes_[i].aliases.erase(std::string(name));
            scopes_[i].pending_aliases.emplace(name, body);
        } else {
            scopes_[i].aliases.insert_or_assign(std::string(name), t);
        }
        return t;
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
        // the first named child (Java `T extends Shape`), else the node.
        const auto children = named(p);
        auto names = fields(p, "name");
        if (names.empty()) {
            names.push_back(children.empty() ? p : children.front());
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
    const bool lexical_types = rules_.style == Style::typescript || rules_.style == Style::python;
    if (!lexical_types || scopes_.size() == 1) {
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
                                 .arity = kNoId});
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
            return_value(v, n);
        }
        return;
    }
    case Role::scope:
        if (rules_.style == Style::python && !r->names.empty()) {
            comprehension(n, *r, depth);
            return;
        }
        push_scope({});
        for (const auto c : named(n)) {
            if (!r->names.empty() && std::string_view(ts_node_type(c)) == r->names) {
                declare_unknown(field(c, r->name), depth);
            }
        }
        hoist(n, 0);
        children(n, depth);
        pop_scope();
        return;
    case Role::declares: {
        const auto target = field(n, r->name);
        const auto note = field(n, r->annotation);
        const auto* tr = rule(target);
        // `for (Store each : all)`: the name has the type it is declared
        // with, in a scope that ends with the statement.
        const bool typed = !ts_node_is_null(note) && tr != nullptr && tr->role == Role::identifier;
        if (typed) {
            push_scope({});
            bind_target(target, kNoId, annotation(note, depth + 1), true, false, depth + 1);
        } else if (!ts_node_is_null(target)) {
            declare_unknown(target, depth);
        }
        for (const auto c : named(n)) {
            if (std::string_view(ts_node_type(c)) == r->names) {
                declare_unknown(c, depth);
            } else if (!ts_node_eq(c, target) && !ts_node_eq(c, note)) {
                visit(c, depth + 1);
            }
        }
        if (typed) {
            pop_scope();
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

} // namespace ulsp::analysis::types::detail
