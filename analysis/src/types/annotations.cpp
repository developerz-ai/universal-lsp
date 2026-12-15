// Type annotations: the type a type node spells, by its row's form.
#include "generator.hpp"

#include <algorithm>

namespace ulsp::analysis::types::detail {

TermId Generator::annotation(TSNode n, int depth) {
    const auto* r = annotation_rule(n);
    if (depth > kMaxNodeDepth) {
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
        if (!r->annotation.empty()) {
            return annotation(field(n, r->annotation), depth + 1); // Rust `&mut T`: its `type`
        }
        return inner.empty() ? store_.unknown() : annotation(inner.front(), depth + 1);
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
        if (!rules_.union_type.empty() && spelled == rules_.union_type) {
            return store_.union_of(args);
        }
        if (!rules_.optional_type.empty() && spelled == rules_.optional_type && args.size() == 1 &&
            !rules_.nullish.empty()) {
            args.push_back(store_.prim(rules_.nullish.front()));
            return store_.union_of(args);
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
        const auto dimensions = field(n, r->arguments);
        for (std::uint32_t i = 0;
             !ts_node_is_null(dimensions) && i < ts_node_child_count(dimensions); ++i) {
            const auto token = ts_node_child(dimensions, i);
            rank += !ts_node_is_named(token) && text(token) == "[" ? 1 : 0;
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

} // namespace ulsp::analysis::types::detail
