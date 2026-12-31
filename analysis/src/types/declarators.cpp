// C declarators: the name a declaration declares sits inside `*`, `[]`, `()`
// and parentheses, each changing the type the declaration gives it. Read from
// the outside in, as C means them: `int *a[3]` is an array of pointers to int.
#include "analysis/parse/node_parts.hpp"
#include "generator.hpp"

namespace ulsp::analysis::types::detail {

TSNode Generator::named_by(TSNode d) const {
    // Iterative and bounded by the tree: a declarator always wraps a smaller one.
    for (const auto* r = ts_node_is_null(d) ? nullptr : rule(d);
         r != nullptr && r->role == Role::declarator; r = ts_node_is_null(d) ? nullptr : rule(d)) {
        d = raw_field(d, r->name);
    }
    return d;
}

Declared Generator::declared(TSNode d, TermId type) {
    Declared out;
    for (const auto* r = ts_node_is_null(d) ? nullptr : rule(d);
         r != nullptr && r->role == Role::declarator; r = ts_node_is_null(d) ? nullptr : rule(d)) {
        if (const auto value = raw_field(d, r->value); !ts_node_is_null(value)) {
            out.value = value;
        }
        if (const auto params = raw_field(d, r->parameters); !r->parameters.empty()) {
            // What it is given is not modelled: each parameter unknown.
            const std::vector<TermId> given(named(params).size(), store_.unknown());
            out.parameters = params;
            out.result = type;
            type = store_.function(given, type);
            // `int f(void)`, `int (*f(void))(int)`: the name itself is what is
            // called. `int (*cb)(void)`: a variable holding a function.
            const auto name = raw_field(d, r->name);
            const auto* inner = ts_node_is_null(name) ? nullptr : rule(name);
            out.function = inner == nullptr || inner->role != Role::declarator;
        } else if (r->form == AnnotationForm::array && !rules_.array_type.empty()) {
            const std::vector<TermId> element{type};
            type = store_.nominal(store_.intern(rules_.array_type), element);
        }
        d = raw_field(d, r->name);
    }
    out.name = d;
    out.type = type;
    return out;
}

bool Generator::only_pointers(TSNode d) const {
    for (const auto* r = ts_node_is_null(d) ? nullptr : rule(d);
         r != nullptr && r->role == Role::declarator; r = ts_node_is_null(d) ? nullptr : rule(d)) {
        if (!r->parameters.empty() || r->form == AnnotationForm::array) {
            return false;
        }
        d = raw_field(d, r->name);
    }
    return true;
}

void Generator::declarations(TSNode n, const NodeRule& r, int depth) {
    const auto note = field(n, r.annotation);
    // `struct node { ... } a;` in a function: not the file's `struct node`.
    const auto* type = ts_node_is_null(note) || scopes_.size() == 1 ? nullptr : rule(note);
    if (type != nullptr && type->role == Role::class_ &&
        !ts_node_is_null(field(note, type->body))) {
        klass(note, *type, depth + 1);
    }
    const auto base = ts_node_is_null(note) ? store_.unknown() : annotation(note, depth + 1);
    for (const auto d : fields(n, r.name)) {
        const auto got = declared(d, base);
        const auto* nr = ts_node_is_null(got.name) ? nullptr : rule(got.name);
        if (nr != nullptr && text(got.name).empty() && scopes_.size() > 1 &&
            parse::type_of(note) == "type_identifier") {
            // C23's `auto it = get();`, which the grammar reads as one of a type `it`.
            const auto held = ts_node_is_null(got.value) ? kNoId : expr(got.value, depth + 1);
            declare(text(note), {.type = held == kNoId ? store_.unknown() : held,
                                 .annotated = false,
                                 .scheme = std::nullopt,
                                 .arity = kNoId});
            continue;
        }
        if (nr == nullptr || nr->role != Role::identifier) {
            (void)expr(got.value, depth + 1);
            continue; // `int (*)(void)`: no name
        }
        if (got.function) {
            // `Store *open(char *path);`: a function; what calling it gives is
            // what the definition column holds, as for one with a body.
            declare(text(got.name),
                    {.type = got.type, .annotated = true, .scheme = std::nullopt, .arity = kNoId});
            site(got.name, SiteKind::name, got.type);
            site(got.name, SiteKind::def_type, got.result);
            continue;
        }
        const auto value = ts_node_is_null(got.value) ? kNoId : expr(got.value, depth + 1);
        (void)bind_target(got.name, value, got.type, true, false, depth + 1);
    }
}

void Generator::declarator_members(TSNode m, const NodeRule& r, Sym klass, TermId self, int depth) {
    const auto note = field(m, r.annotation);
    const auto names = fields(m, r.name);
    if (names.empty() && unnamed_.untagged(note) && !too_deep(depth)) {
        // `union { int n; char c; };`: its members are the struct's own.
        for (const auto inner : named(field(note, rule(note)->body))) {
            class_member(inner, klass, self, depth + 1);
        }
        return;
    }
    const auto base = ts_node_is_null(note) ? store_.unknown() : annotation(note, depth + 1);
    for (const auto d : names) {
        const auto got = declared(d, base);
        if (ts_node_is_null(got.name)) {
            continue; // a bit-field's padding, `int : 3;`
        }
        const auto s = slot(solver_, klass, store_.intern(text(got.name)), false);
        equal(s, got.type, d, "class.field");
        site(got.name, SiteKind::name, s);
        site(got.name, SiteKind::def_type, s);
    }
}

} // namespace ulsp::analysis::types::detail
