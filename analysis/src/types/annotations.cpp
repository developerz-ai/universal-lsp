// Type annotations: the type a type node spells, by its row's form.
#include "analysis/parse/children.hpp"
#include "analysis/parse/node_parts.hpp"
#include "generator.hpp"
#include "go_types.hpp"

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

TermId Generator::annotation(TSNode n, int depth) {
    const auto* r = annotation_rule(n);
    if (too_deep(depth)) {
        ++annotation_cutoffs_;
        return store_.unknown();
    }
    if (cancelled()) {
        return store_.unknown();
    }
    if (r == nullptr) {
        return script() ? unnamed_.read(n, depth) : GoTypes(*this).read(n, depth);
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
