// A function's parameters: their names, types and defaults, and how many
// arguments they take.
#include "generator.hpp"

#include <algorithm>
#include <utility>

namespace ulsp::analysis::types::detail {

std::pair<TSNode, std::string_view> Generator::parameter_list(TSNode n, const NodeRule& r) {
    if (index_.wrapping_declarators()) { // C `int *f(int a)`: in the declarator
        return {declared(raw_field(n, r.parameters), store_.unknown()).parameters, {}};
    }
    const auto list = field(n, r.parameters);
    const auto* lr = ts_node_is_null(list) ? nullptr : rule(list);
    if (lr != nullptr && lr->role == Role::parameter && ts_node_type(list) == r.parameters) {
        return {n, r.parameters}; // `func f(a: A, b: B)`: no node holds them but `f`'s
    }
    return {list, {}};
}

Arity Generator::parameters(TSNode list, std::vector<TermId>& out, int depth,
                            std::string_view own) {
    Arity arity;
    const auto receiver = std::exchange(receiver_first_, kNoId);
    const auto function = std::exchange(parameters_of_, TSNode{});
    auto given = std::exchange(passed_, kNoId); // to the first: `xs.map(|x| ..)`
    bool first = true;
    const auto* lr = own.empty() ? rule(list) : nullptr;
    const bool one = lr != nullptr && lr->role == Role::identifier; // C# `x => x`
    std::vector<TSNode> defaults; // Kotlin's are beside the parameters, not in them
    if (rules_.bare_members && !one && own.empty()) {
        bool value = false;
        for (const auto& c : all(list)) {
            if (ts_node_is_extra(c.node)) {
                continue; // `x: Int = /* note */ 1`: the default is the 1
            }
            if (value) {
                defaults.push_back(c.node);
            }
            value = std::string_view(ts_node_type(c.node)) == "=";
        }
    }
    auto next_default = defaults.begin(); // both lists are in source order
    auto kids = one ? std::vector<TSNode>{list} : named(list);
    if (!own.empty()) {
        std::erase_if(kids, [&](TSNode c) { return ts_node_type(c) != own; });
    }
    bool vararg_next = false;
    std::size_t unpassed = 0; // TypeScript's `this: Till`
    for (std::size_t k = 0; k < kids.size(); ++k) {
        const auto c = kids[k];
        if (next_default != defaults.end() && ts_node_eq(c, *next_default)) {
            ++next_default;
            (void)expr(c, depth + 1);
            arity.known = false;
            continue;
        }
        const auto* r = rule(c);
        // Kotlin `vararg x: T`: the modifiers stand before the parameter, in a
        // child no row describes; they are no parameter of their own.
        if (const auto* nr = k + 1 < kids.size() ? rule(kids[k + 1]) : nullptr;
            r == nullptr && nr != nullptr && nr->role == Role::parameter && !nr->modifier.empty()) {
            vararg_next = modified(c, nr->modifier);
            continue;
        }
        const bool structured = r != nullptr && r->role == Role::parameter;
        const bool vararg =
            std::exchange(vararg_next, false) || (structured && modified(c, r->modifier));
        if (structured && r->method) {
            continue; // the instance itself (Rust `&self`): no argument binds it
        }
        // `a, b int`: one parameter per name, each of the type.
        TSNode name = c;
        std::vector<TSNode> several;
        if (structured && r->name.empty()) {
            const auto all = named(c);
            name = all.empty() ? TSNode{} : all.front(); // Python `x: int`
        } else if (structured) {
            name = field(c, r->name);
            // At most an annotation and a default sit beside one name.
            if (holds_several(c, *r,
                              (r->annotation.empty() ? 0U : 1U) + (r->value.empty() ? 0U : 1U))) {
                several = fields(c, r->name);
                // Swift's `name` field holds the type too: no name of its own.
                std::erase_if(several,
                              [&](TSNode x) { return ts_node_eq(x, field(c, r->annotation)); });
            }
        }
        const std::span<const TSNode> names =
            several.size() > 1 ? std::span<const TSNode>(several) : std::span(&name, 1);
        const auto p = store_.fresh_var(solver_.level());
        out.push_back(p);
        if (std::exchange(first, false) && receiver != kNoId) {
            // A method's `self`: the instance, never an argument a call passes.
            equal(p, receiver, c, "self");
            if (!ts_node_is_null(name)) {
                declare(text(name), {.type = p,
                                     .annotated = true,
                                     .scheme = std::nullopt,
                                     .arity = kNoId,
                                     .copied = receiver});
                site(name, SiteKind::name, p);
            }
            continue;
        }
        auto gets = std::exchange(given, kNoId);
        const bool written = structured && !ts_node_is_null(field(c, r->annotation));
        if (gets == kNoId && !written && script()) {
            gets = expected_.handed_to(function, out.size() - 1 - unpassed, depth);
        }
        if (gets != kNoId && !written) {
            equal(p, gets, c, "passed");
        }
        unpassed += structured && !ts_node_is_null(name) && text(name) == "this" ? 1U : 0U;
        if (structured) {
            const auto note = field(c, r->annotation);
            bool typed_by_default = false;
            TermId annotated = kNoId;
            if (!ts_node_is_null(note)) {
                annotated = annotation(note, depth + 1);
                if (index_.wrapping_declarators()) { // C `Store *s[]`, `int (*f)(int)`
                    annotated = declared(raw_field(c, r->name), annotated).type;
                }
                if (vararg) {
                    // An array of them; a primitive's has a class of its own
                    // (Kotlin `IntArray`), which no row names: unknown.
                    const std::vector<TermId> element{annotated};
                    annotated = store_.term(annotated).kind == TermKind::nominal &&
                                        !rules_.array_type.empty()
                                    ? store_.nominal(store_.intern(rules_.array_type), element)
                                    : store_.unknown();
                }
                if ((r->optional || null_default(field(c, r->value))) && !rules_.nullish.empty()) {
                    annotated = or_null(annotated); // PHP `Repo $r = null` holds null too
                }
                equal(p, annotated, note, "parameter");
            } else if (annotated = documented(function, "param", depth, text(name));
                       annotated != kNoId) {
                equal(p, annotated, c, "parameter");
            }
            if (const auto value = field(c, r->value); !ts_node_is_null(value)) {
                const auto v = expr(value, depth + 1);
                if (annotated != kNoId) {
                    flows(v, p, value, "default");
                } else {
                    equal(p, v, value, "default");
                    typed_by_default = rules_.closed_classes; // TypeScript `r = new Repo()`
                }
            }
            if (annotated == kNoId && !typed_by_default && gets == kNoId) {
                solver_.open_parameter(p);
            }
            const bool optional = r->optional || !ts_node_is_null(field(c, r->value));
            for (std::size_t i = 0; i < names.size(); ++i) {
                const auto each = names[i];
                if (i > 0) {
                    out.push_back(annotated == kNoId ? store_.unknown() : annotated);
                }
                const auto* nr = rule(each);
                if (nr != nullptr && nr->role == Role::identifier) {
                    auto type = out.back();
                    if (rules_.agreeing_writes) { // PHP: what it is given later need not fit
                        type = open_slot();
                        write(type, annotated == kNoId ? store_.unknown() : annotated, each,
                              "parameter");
                    }
                    declare(text(each),
                            {.type = type,
                             .annotated = annotated != kNoId,
                             .scheme = std::nullopt,
                             .arity = kNoId,
                             .copied = script() ? as_written(store_, annotated) : kNoId});
                    site(each, SiteKind::name, type);
                } else if (index_.patterns() && i == 0) { // `State(repo): State<Repo>`
                    bind_pattern(each, p, depth + 1);
                } else if (!ts_node_is_null(each)) {
                    script() ? bind_pattern(each, p, depth + 1) : declare_unknown(each);
                    arity.known = false; // `...rest`, `*args`, `this`: not one positional
                }
                ++arity.max;
                arity.min += optional || vararg ? 0U : 1U;
                arity.known = arity.known && !vararg && (optional || arity.min == arity.max);
            }
            continue;
        }
        if (r != nullptr && r->role == Role::identifier) {
            const auto said = documented(function, "param", depth, text(c));
            if (said != kNoId) {
                equal(p, said, c, "parameter");
            } else if (const auto filled = provided_.fills(c); filled != kNoId) {
                equal(p, filled, c, "parameter");
            } else if (gets == kNoId) {
                solver_.open_parameter(p);
            }
            declare(
                text(c),
                {.type = p, .annotated = said != kNoId, .scheme = std::nullopt, .arity = kNoId});
            site(c, SiteKind::name, p);
            ++arity.max;
            arity.known = arity.known && ++arity.min == arity.max;
            continue;
        }
        // A rest or destructuring parameter, a keyword-only marker: its names
        // have no known type, and the count is not certain.
        if (script() || (gets != kNoId && index_.patterns())) {
            bind_pattern(c, p, depth + 1); // `|(i, r)| ..`
        } else {
            declare_unknown(c);
        }
        if (gets == kNoId || !(script() || index_.patterns())) {
            equal(p, store_.unknown(), c, "parameter");
        }
        arity.known = false;
    }
    return arity;
}

bool Generator::null_default(TSNode value) const {
    const auto* r = ts_node_is_null(value) ? nullptr : rule(value);
    return r != nullptr && r->role == Role::literal && !rules_.nullish.empty() &&
           r->type == rules_.nullish.front();
}

std::uint32_t Generator::declare_arity(const Arity& arity) {
    checks_.functions.push_back(arity);
    return static_cast<std::uint32_t>(checks_.functions.size() - 1);
}

} // namespace ulsp::analysis::types::detail
