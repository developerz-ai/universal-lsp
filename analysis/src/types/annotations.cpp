// Type annotations: the type a type node spells, by its row's form.
#include "analysis/extract/csharp_type_identity.hpp"
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "analysis/parse/parent_cache.hpp"
#include "generator.hpp"

#include <algorithm>
#include <cctype>

namespace ulsp::analysis::types::detail {
namespace {

/// `Outer.Inner`, `p1.Base`: names and dots alone, for a hint has no place for anything else.
bool plain_path(std::string_view spelled) {
    return std::ranges::none_of(spelled, [](unsigned char c) {
        return c < 0x80 && c != '.' && c != '_' && c != '$' && std::isalnum(c) == 0;
    });
}

} // namespace

TermId Generator::nominal_path(std::string_view path, std::size_t dot, int depth) {
    if (!plain_path(path) || path.starts_with("Self.")) {
        return store_.unknown();
    }
    // `T.Item`: of whatever `T` is given, not of a class called so.
    const auto first = named_type(path.substr(0, dot), depth);
    if (first != kNoId && store_.term(store_.shallow(first)).kind != TermKind::nominal) {
        return store_.unknown();
    }
    return store_.nominal(store_.intern(path));
}

TermId Generator::csharp_annotation(TSNode n, int depth) {
    const auto key = extract::csharp_type(n, source_);
    if (key.empty()) {
        return store_.unknown();
    }
    if (parse::type_of(n) == "identifier") {
        if (const auto bound = named_type(text(n), depth);
            bound != kNoId && store_.term(store_.shallow_const(bound)).kind != TermKind::nominal) {
            return bound;
        }
    }
    auto tail = n;
    while (parse::type_of(tail) == "qualified_name" ||
           parse::type_of(tail) == "alias_qualified_name") {
        tail = field(tail, "name");
    }
    std::vector<TermId> args;
    for (const auto list : named(tail)) {
        if (parse::type_of(list) == "type_argument_list") {
            for (const auto arg : named(list)) {
                if (!ts_node_is_extra(arg)) {
                    args.push_back(annotation(arg, depth + 1));
                }
            }
        }
    }
    const auto local = [&](std::string request) -> std::optional<TermId> {
        auto selected = kNoId;
        const auto ask = [&](std::string_view candidate) {
            if (const auto found = declared_types_.find(candidate);
                found != declared_types_.end() && extract::csharp_matches(found->first, request)) {
                if (selected != kNoId) {
                    return false;
                }
                selected = found->second;
            }
            return true;
        };
        // Only a leading run of segments can be namespaces. Try each split, keeping
        // every type segment's arity and rejecting competing decompositions.
        auto candidate = request;
        if (!ask(candidate)) {
            return store_.unknown();
        }
        for (auto start = std::size_t{0};;) {
            auto dot = candidate.find('.', start);
            if (dot == std::string::npos) {
                break;
            }
            const auto segment = std::string_view(candidate).substr(start, dot - start);
            if (segment.ends_with("`0")) {
                candidate.erase(dot - 2, 2);
                dot -= 2;
                if (!ask(candidate)) {
                    return store_.unknown();
                }
            } else if (segment.find('`') != std::string_view::npos) {
                break;
            }
            start = dot + 1;
        }
        if (selected == kNoId) {
            return std::nullopt;
        }
        return store_.nominal(selected, args);
    };
    if (!key.starts_with("global::")) {
        // A base clause sees the type's containing scope, not the type's members.
        auto qualified = std::string{};
        bool base = false;
        for (auto p = parse::parent_of(n); !ts_node_is_null(p); p = parse::parent_of(p)) {
            if (parse::type_of(p) == "base_list") {
                base = true;
            }
            const auto* r = rule(p);
            if (r == nullptr || r->role != Role::class_) {
                continue;
            }
            qualified = extract::csharp_declaration(p, source_);
            if (base) {
                qualified.resize(qualified.rfind('.') == std::string::npos ? 0
                                                                           : qualified.rfind('.'));
            }
            break;
        }
        while (!qualified.empty()) {
            auto request = qualified;
            request += '.';
            request += key;
            if (const auto found = local(std::move(request))) {
                return *found;
            }
            const auto dot = qualified.rfind('.');
            qualified.resize(dot == std::string::npos ? 0 : dot);
        }
    }
    auto rooted = std::string_view(key);
    if (rooted.starts_with("global::")) {
        rooted.remove_prefix(8);
    }
    if (const auto found = local(std::string(rooted))) {
        return *found;
    }
    // The solver recognizes await by the built-in promise symbol. Only use it
    // after checking the local declarations at the requested arity.
    if (args.size() == 1 && rules_.promise_type == "Task" &&
        (key == "Task`1" || rooted == "System`0.Threading`0.Tasks`0.Task`1")) {
        return store_.nominal(store_.intern(rules_.promise_type), args);
    }
    return store_.nominal(store_.intern(key), args);
}

TermId Generator::annotation(TSNode n, int depth) {
    const auto* r = annotation_rule(n);
    if (too_deep(depth)) {
        ++annotation_cutoffs_;
        return store_.unknown();
    }
    if (cancelled()) {
        return store_.unknown();
    }
    if (rules_.style == Style::csharp) {
        const auto kind = parse::type_of(n);
        if (kind == "generic_name" || kind == "qualified_name" || kind == "alias_qualified_name" ||
            kind == "identifier") {
            return csharp_annotation(n, depth);
        }
    }
    if (r == nullptr) {
        return script() ? unnamed_.read(n, depth) : store_.unknown();
    }
    const auto inner = named(n);
    auto by_text = [&](std::string_view name) {
        if (const auto local = named_type(name, depth); local != kNoId) {
            return local;
        }
        // `T::Item`, `<T as Shape>::Item`: what a parameter's own type says.
        if (const auto cut = name.find("::"); // `::Repo` starts at the root
            cut != std::string_view::npos && cut != 0 &&
            (name.find_first_of("< \t\r\n") != std::string_view::npos ||
             named_type(name.substr(0, cut), depth) != kNoId)) {
            return store_.unknown();
        }
        if (const auto dot = name.find('.'); classes_scope_types(rules_.style) &&
                                             rules_.style != Style::csharp &&
                                             dot != std::string_view::npos) {
            return nominal_path(name, dot, depth);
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
            return ts_node_is_null(tag) ? unnamed_.struct_in_place(n, depth)
                                        : by_text(tag_name(tag));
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
        const auto name = text(n);
        if (rules_.style == Style::python && parse::type_of(n) == "string") {
            return unnamed_.quoted(n, depth);
        }
        if (name.find('<') != std::string_view::npos) {
            return store_.unknown(); // C# `Shop.Box<Order>`: a path to a type that is applied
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
        if (const auto type = script() ? unnamed_.worked_out(text(name), list, depth) : kNoId;
            type != kNoId) {
            return type;
        }
        std::vector<TermId> args;
        for (const auto a : named(list)) {
            if (!no_type(a)) { // Rust's lifetimes: `Guard<'a, Store>`
                args.push_back(annotation(a, depth + 1));
            }
        }
        std::string spelled(text(name));
        if (!r->name.empty()) {
            // Kotlin's and Swift's one node for `Repo`, `Box<Repo>`, `shop.data.Repo` and
            // `shop.Box<Repo>`: each name is a child, the arguments behind the one they are of.
            if (ts_node_is_null(name)) {
                return store_.unknown();
            }
            for (const auto c : inner) {
                if (ts_node_symbol(c) == ts_node_symbol(name) && !ts_node_eq(c, name)) {
                    spelled += '.' + std::string(text(c));
                }
            }
            if (spelled.find('.') != std::string::npos && !ts_node_is_null(list) &&
                !ts_node_eq(list, inner.back())) {
                return store_.unknown(); // `Outer<String>.Inner`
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
    case AnnotationForm::none:
        return store_.unknown();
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

bool Generator::no_type(TSNode n) const {
    const auto* r = annotation_rule(n);
    return r != nullptr && r->form == AnnotationForm::none;
}

} // namespace ulsp::analysis::types::detail
