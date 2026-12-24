// Type annotations: the type a type node spells, by its row's form.
#include "analysis/parse/children.hpp"
#include "generator.hpp"

#include <algorithm>
#include <iterator>
#include <optional>

namespace ulsp::analysis::types::detail {

TermId Generator::annotation(TSNode n, int depth) {
    const auto* r = annotation_rule(n);
    if (too_deep(depth)) {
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
        if (rules_.style == Style::c) {
            const auto tag = field(n, r->annotation); // of `struct node *next`
            return ts_node_is_null(tag) ? store_.unknown() : by_text(tag_name(tag));
        }
        if (!r->annotation.empty()) {
            return annotation(field(n, r->annotation), depth + 1); // Rust `&mut T`: its `type`
        }
        return inner.empty() ? store_.unknown() : annotation(inner.front(), depth + 1);
    case AnnotationForm::optional: {
        const auto held = r->annotation.empty() ? (inner.empty() ? TSNode{} : inner.front())
                                                : field(n, r->annotation);
        return or_null(annotation(held, depth + 1));
    }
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
        if (!r->type.empty()) { // Swift's `[K: V]`: the name is the row's, every child an argument
            std::vector<TermId> args;
            args.reserve(inner.size());
            for (const auto a : inner) {
                args.push_back(annotation(a, depth + 1));
            }
            return store_.nominal(store_.intern(r->type), args);
        }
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
        if (!r->name.empty()) {
            // Kotlin's one node for `Repo`, `Box<Repo>`, `shop.data.Repo` and
            // `shop.Box<Repo>`: a second name is a path, whose first is no class.
            const auto names = std::ranges::count_if(inner, [&](TSNode c) {
                return !ts_node_is_null(name) && ts_node_symbol(c) == ts_node_symbol(name);
            });
            if (names != 1) {
                return store_.unknown();
            }
            if (!r->arguments.empty() && ts_node_is_null(list)) {
                return by_text(spelled);
            }
        }
        if (!rules_.union_type.empty() && spelled == rules_.union_type) {
            return store_.union_of(args);
        }
        if (!rules_.optional_type.empty() && spelled == rules_.optional_type && args.size() == 1 &&
            !rules_.nullish.empty()) {
            return or_null(args.front());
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
        // `Store[][]`: `arguments` names the field spelling the rank, one
        // `[` token per dimension (a `[` in a comment is none); without it
        // the array has one.
        std::ptrdiff_t rank = 0;
        for (const auto& token : all(field(n, r->arguments))) {
            rank += !ts_node_is_named(token.node) && text(token.node) == "[" ? 1 : 0;
        }
        rank = std::max<std::ptrdiff_t>(1, rank);
        auto out = annotation(inner.front(), depth + 1);
        for (std::ptrdiff_t i = 0; i < rank; ++i) {
            const std::vector<TermId> args{out};
            out = store_.nominal(store_.intern(rules_.array_type), args);
        }
        return out;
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

TermId Generator::expand_alias(std::size_t scope, std::string_view name, int depth) {
    // `type A = B; type B = C; ...`: the chain is followed in a loop, each
    // alias in the scope it was declared in, so its length costs no stack and
    // the answer is the same whatever a frame weighs. Past kMaxAliasHops it
    // is unknown.
    struct Link {
        std::size_t scope;
        std::string name;
        TSNode body;
    };

    std::vector<Link> chain;
    chain.push_back({.scope = scope,
                     .name = std::string(name),
                     .body = scopes_[scope].pending_aliases.find(name)->second});
    for (;;) {
        const auto& last = chain.back();
        const auto* r = annotation_rule(last.body);
        if (r == nullptr || r->form != AnnotationForm::named) {
            break; // a type of its own shape: read below, the usual way
        }
        auto target = text(last.body);
        if (target.size() >= 2 && (target.front() == '"' || target.front() == '\'') &&
            target.back() == target.front()) {
            target = target.substr(1, target.size() - 2);
        }
        std::optional<std::size_t> next;
        for (auto i = last.scope + 1; i-- > 0;) {
            const auto& s = scopes_[i];
            if (s.type_params.find(target) != s.type_params.end() ||
                s.aliases.find(target) != s.aliases.end() ||
                s.nominals.find(target) != s.nominals.end()) {
                break; // already a type: the chain ends at this alias
            }
            if (s.pending_aliases.find(target) != s.pending_aliases.end()) {
                next = i;
                break;
            }
        }
        // A name the chain already went through closes a cycle (`type Loop =
        // Loop`): it ends here, and every link is kept as unknown below.
        const bool cyclic = next && std::ranges::any_of(chain, [&](const Link& link) {
                                return link.scope == *next && link.name == target;
                            });
        if (!next || cyclic) {
            break;
        }
        if (cancelled()) { // each hop spends a step of the file's budget
            return store_.unknown();
        }
        if (chain.size() >= kMaxAliasHops) {
            // Every link stays pending: a shorter chain into this one still
            // reads, and an alias being read around this one is not kept.
            ++annotation_cutoffs_;
            return store_.unknown();
        }
        chain.push_back({.scope = *next,
                         .name = std::string(target),
                         .body = scopes_[*next].pending_aliases.find(target)->second});
    }
    // Unknown while the last body is read: a cycle (`type A = B; type B = A`)
    // ends there.
    for (const auto& link : chain) {
        scopes_[link.scope].pending_aliases.erase(link.name);
        scopes_[link.scope].aliases.insert_or_assign(link.name, store_.unknown());
    }
    const auto at = chain.back().scope;
    std::vector<Scope> inner(std::make_move_iterator(scopes_.begin() + static_cast<long>(at) + 1),
                             std::make_move_iterator(scopes_.end()));
    scopes_.resize(at + 1);
    const auto cutoffs = annotation_cutoffs_;
    const auto t = annotation(chain.back().body, depth + 1);
    scopes_.insert(scopes_.end(), std::make_move_iterator(inner.begin()),
                   std::make_move_iterator(inner.end()));
    for (const auto& link : chain) {
        if (annotation_cutoffs_ != cutoffs) {
            scopes_[link.scope].aliases.erase(link.name);
            scopes_[link.scope].pending_aliases.emplace(link.name, link.body);
        } else {
            scopes_[link.scope].aliases.insert_or_assign(link.name, t);
        }
    }
    return t;
}

} // namespace ulsp::analysis::types::detail
