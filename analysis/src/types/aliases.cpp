// Types by another name or in another place: `type A = B`, read where it is first used, and
// Rust's `impl<T> Shelf<T>`, which adds to a type declared elsewhere.
#include "analysis/parse/node_parts.hpp"
#include "generator.hpp"

#include <algorithm>
#include <ranges>
#include <iterator>
#include <optional>

namespace ulsp::analysis::types::detail {

bool Generator::alias(TSNode n, const NodeRule& r) {
    const auto body = field(n, r.body);
    const bool member = script() && parse::type_of(body) == "lookup_type";
    if (!r.field.empty() || (annotation_rule(body) == nullptr && !member)) {
        return false; // an object type: members, read like a class body
    }
    if (rules_.style == Style::c && unnamed_.untagged(body) &&
        ts_node_eq(raw_field(n, r.name), field(n, r.name))) {
        return false; // `typedef struct { ... } point;`: the one name that the struct has
    }
    if (rules_.style == Style::rust) {
        return true; // the resolver's to follow (alias_type): a module sees none around it
    }
    const auto name = std::string(text(field(n, r.name)));
    auto& scope = scopes_.back();
    if (scope.aliases.contains(name) || scope.pending_aliases.contains(name)) {
        return true; // hoisted already
    }
    // A generic alias is unknown: its parameters are not substituted. So is a
    // C typedef of a function or an array (`typedef int (*f)(int);`).
    if (ts_node_is_null(field(n, r.type_parameters)) && only_pointers(raw_field(n, r.name))) {
        scope.pending_aliases.emplace(name, body);
    } else {
        scope.aliases.emplace(name, store_.unknown());
    }
    return true;
}

bool Generator::type_alone(TSNode n) const {
    const auto type = parse::type_of(n);
    return rules_.style == Style::typescript && scopes_.size() > 1 &&
           (type == "interface_declaration" || type == "type_alias_declaration");
}

bool Generator::type_hides(std::string_view name) const {
    for (auto i = scopes_.size(); i-- > 1;) {
        const auto& s = scopes_[i];
        if (s.names.contains(name)) {
            return false;
        }
        if (s.nominals.contains(name) || s.aliases.contains(name) ||
            s.pending_aliases.contains(name)) {
            return true;
        }
    }
    return false;
}

bool Generator::parameter_hides(std::string_view name) const {
    if (script() || rules_.style == Style::rust || rules_.style == Style::kotlin) {
        return false; // there it is no value
    }
    for (const auto& s : scopes_ | std::views::reverse) {
        if (s.names.contains(name)) {
            return false;
        }
        if (s.type_params.contains(name)) {
            return true;
        }
    }
    return false;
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

void Generator::alias_type(TSNode n, const NodeRule& r, int depth) {
    const auto body = field(n, r.body);
    if (annotation_rule(body)->form != AnnotationForm::generic) {
        return; // the name it stands for, which extraction reads
    }
    // `type Result<T> = std::result::Result<T, Error>;`: what it is given comes first in it.
    push_scope({});
    auto parameters = named(field(n, r.type_parameters));
    std::erase_if(parameters, [this](TSNode p) { return no_type(p); });
    for (std::size_t i = 0; i < parameters.size(); ++i) {
        const auto name = field(parameters[i], "name");
        scopes_.back().type_params.insert_or_assign(std::string(text(name)),
                                                    i == 0 ? store_.prim(extract::kGivenArgument)
                                                           : store_.unknown());
    }
    const auto type = annotation(body, depth + 1);
    pop_scope();
    site(field(n, r.name), SiteKind::def_type, type);
}

std::vector<TermId> Generator::impl_parameters(TSNode n, const NodeRule& r, Sym sym) {
    const auto type = field(n, r.name);
    const auto* a = ts_node_is_null(type) ? nullptr : annotation_rule(type);
    if (a == nullptr || a->form != AnnotationForm::generic) {
        return {}; // `impl<T> From<T> for Store`: `Store` has none
    }
    if (ts_node_eq(class_name(n, r), type)) {
        return {}; // `impl Port for Shelf<Row>`: a type of its own
    }
    const auto types = [this](TSNode list) {
        auto out = named(list);
        std::erase_if(out, [this](TSNode t) { return no_type(t); });
        return out;
    };
    const auto args = types(field(type, a->arguments));
    const auto own = types(field(n, r.type_parameters));
    auto& params = solver_.klass(sym).params;
    if (params.empty()) { // the type itself is below, or in another file
        for (std::size_t i = 0; i < args.size(); ++i) {
            params.push_back(store_.fresh_var(solver_.level()));
        }
    }
    std::vector<TermId> out;
    for (const auto p : own) {
        const auto inner = field(p, "name");
        const auto name = text(ts_node_is_null(inner) ? p : inner);
        const auto at = std::ranges::find_if(args, [&](TSNode arg) { return text(arg) == name; });
        const auto place = static_cast<std::size_t>(at - args.begin());
        const bool bounded = !ts_node_is_null(field(p, "bounds"));
        out.push_back(at == args.end() || args.size() != params.size() || bounded ? store_.unknown()
                                                                                  : params[place]);
    }
    return out;
}

} // namespace ulsp::analysis::types::detail
