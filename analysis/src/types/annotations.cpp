// Type annotations: the type a type node spells, by its row's form.
#include "analysis/parse/children.hpp"
#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

TermId Generator::annotation(TSNode n, int depth) {
    if (too_deep(depth)) {
        ++annotation_cutoffs_;
        return store_.unknown();
    }
    if (ts_node_is_null(n) || cancelled()) {
        return store_.unknown();
    }
    if (script() && std::string_view(ts_node_type(n)) == "function_type") {
        // The function term has only fixed positional slots. A rest, optional, or `this`
        // parameter would give those slots a different meaning.
        constexpr auto kMaxParameters = 64U;
        const auto parameters = field(n, "parameters");
        const auto result = field(n, "return_type");
        if (ts_node_has_error(n) || !ts_node_is_null(field(n, "type_parameters")) ||
            ts_node_is_null(parameters) || ts_node_is_null(result) ||
            ts_node_named_child_count(parameters) > kMaxParameters) {
            return store_.unknown();
        }
        std::vector<TermId> args;
        for (const auto param : named(parameters)) {
            const auto pattern = field(param, "pattern");
            const auto note = field(param, "type");
            if (std::string_view(ts_node_type(param)) != "required_parameter" ||
                ts_node_is_null(pattern) ||
                std::string_view(ts_node_type(pattern)) != "identifier" ||
                text(pattern) == "this" || ts_node_is_null(note)) {
                return store_.unknown();
            }
            for (const auto child : parse::children(param)) {
                if (!ts_node_is_extra(child) && !ts_node_eq(child, pattern) &&
                    !ts_node_eq(child, note)) {
                    return store_.unknown(); // a default, modifier, or decorator
                }
            }
            const auto type = annotation(note, depth + 1);
            if (type == store_.unknown()) {
                return type;
            }
            args.push_back(type);
        }
        // Even `() => T` stores one element, the return type.
        const auto gives = annotation(result, depth + 1);
        return gives == store_.unknown() ? gives : store_.function(args, gives);
    }
    const auto* r = annotation_rule(n);
    if (r == nullptr) {
        return store_.unknown();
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
        std::vector<TermId> args;
        for (const auto a : named(list)) {
            if (!no_type(a)) { // Rust's lifetimes: `Guard<'a, Store>`
                args.push_back(annotation(a, depth + 1));
            }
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
