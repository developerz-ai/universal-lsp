// What a type is called where the resolver reads it (Refs::receiver_type, Defs::type): the name of
// a class, `Promise<Row>`, or the path that leads there in another file, `Repo find()`.
#include "analysis/extract/csharp_type_identity.hpp"
#include "analysis/extract/type_hints.hpp"
#include "analysis/types/infer.hpp"
#include "seen_names.hpp"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace ulsp::analysis::types {

TermId FileTypes::present(TermId type) const {
    type = store_.shallow_const(type);
    if (store_.term(type).kind != TermKind::union_) {
        return type;
    }
    TermId kept = kNoId;
    for (const auto m : store_.args(type)) {
        const auto s = store_.shallow_const(m);
        const auto& t = store_.term(s);
        if (t.kind == TermKind::prim &&
            std::ranges::find(rules_.nullish, store_.name(t.name)) != rules_.nullish.end()) {
            continue;
        }
        if (kept != kNoId) {
            return type;
        }
        kept = s;
    }
    return kept == kNoId ? type : kept;
}

bool FileTypes::null_answers(TermId type) const {
    type = store_.shallow_const(type);
    if (rules_.style != Style::ruby || store_.term(type).kind != TermKind::union_) {
        return false;
    }
    return std::ranges::any_of(store_.args(type), [&](TermId m) {
        const auto& t = store_.term(store_.shallow_const(m));
        return t.kind == TermKind::prim &&
               std::ranges::find(rules_.nullish, store_.name(t.name)) != rules_.nullish.end();
    });
}

std::string FileTypes::nominal_name(TermId type) const {
    if (exhausted()) {
        return {};
    }
    const auto& t = store_.term(present(type));
    if (t.kind != TermKind::nominal) {
        return {};
    }
    auto name = path_name(t.name);
    return rules_.style == Style::csharp && name.find('`') != std::string::npos
               ? extract::csharp_unqualified(name)
               : name;
}

std::string_view FileTypes::built_in(TermId type) const {
    if (exhausted() || rules_.style != Style::kotlin) {
        return {};
    }
    const auto& t = store_.term(present(type));
    const auto name = t.kind == TermKind::prim ? store_.name(t.name) : std::string_view{};
    return std::ranges::find(rules_.primitives, name) == rules_.primitives.end()
               ? std::string_view{}
               : name;
}

std::string FileTypes::argument_path(TermId type) const {
    auto path = foreign_path(type);
    if (path.empty() && !external_callee(type).empty()) {
        path = std::string(external_callee(type)) + "()";
    }
    std::ranges::replace(path, ' ', ',');
    return path;
}

std::string FileTypes::hint(TermId type, std::string_view within, int depth) const {
    if (exhausted()) {
        return {};
    }
    const auto t = present(type);
    auto out =
        store_.term(t).kind == TermKind::nominal ? path_name(store_.term(t).name) : std::string{};
    if (rules_.style == Style::csharp && out.ends_with("`0") && out.find('`') == out.size() - 2 &&
        out.find_first_of(".:") == std::string::npos) {
        // Keep existing plain hints. At the C# lookup seam a bare name is an
        // explicit arity-zero request, not an unknown identity.
        out.resize(out.size() - 2);
    }
    const auto args = store_.args(t);
    constexpr int kDeepest = 4;
    if (exhausted() || rules_.wrappers.empty() || store_.term(t).kind != TermKind::nominal ||
        args.empty() || depth >= kDeepest || solver_.is_class(solver_.real(store_.term(t).name))) {
        return out;
    }
    // `[]` names no class, yet says what an array holds. Any other name may be a wrapper's by
    // an alias in another file: such a one hands on its first argument.
    const auto name = store_.display_name(store_.term(t).name);
    const auto* wrapper = rules_.wrapper(name);
    if (rules_.style == Style::csharp && name.find('`') != std::string_view::npos &&
        wrapper == nullptr) {
        return out;
    }
    // What an `async` function gives has the one: `Coroutine[Any, Any, Row]` spells three.
    const bool own = args.size() == 1 && name == rules_.promise_type;
    const auto at = wrapper == nullptr || own ? 1U : wrapper->argument;
    if (at > args.size() || (out.empty() && name != "[]")) {
        return out;
    }
    const auto& given = store_.term(store_.shallow_const(args[at - 1]));
    const auto self = self_of(args[at - 1]);
    if (!self.empty() && rules_.style != Style::typescript) {
        return out; // a trait's `Option<Self>`: of the type it is called on, which no name says
    }
    auto inner =
        !self.empty() && self == within ? std::string(extract::kSelfType)
        : given.kind == TermKind::prim && store_.name(given.name) == extract::kGivenArgument
            ? std::string(extract::kGivenArgument)
            : hint(args[at - 1], within, depth + 1);
    if (inner.empty()) {
        inner = argument_path(args[at - 1]);
    }
    return inner.empty() ? out : (out.empty() ? std::string(name) : out) + "<" + inner + ">";
}

std::uint32_t FileTypes::declared_at(TermId type) const {
    const auto& t = store_.term(present(type));
    if (exhausted() || t.kind != TermKind::nominal) {
        return kNoId;
    }
    const auto klass = solver_.real(t.name);
    return store_.written_in(klass) != kNoId ? kNoId : store_.declared_at(klass);
}

std::string FileTypes::path_name(Sym name) const {
    name = solver_.is_self(name) ? solver_.real(name) : name;
    if (store_.written_in(name) != kNoId) {
        return std::string(store_.display_name(name)); // `readable` says where it means this type
    }
    // Persisted receiver facts do not carry a local type's lexical identity. Whether `run(0)` is
    // of the `run` that is seen where it is read, HiddenFunctions says.
    if (store_.is_scoped(name)) {
        const auto spelled = store_.display_name(name);
        const bool told =
            spelled.starts_with(extract::kInPlace) || !extract::taken(spelled).callee.empty();
        return std::string(told ? spelled : std::string_view{});
    }
    const auto path = store_.name(name);
    if (path == "[]") {
        return {}; // Java's `Store[]`: no class has its members
    }
    const bool rooted = rules_.nested_types != "::" || path.starts_with("::");
    return (rooted ? "" : "::") + std::string(path);
}

std::string_view FileTypes::self_of(TermId type) const {
    const auto& t = store_.term(present(type));
    return !exhausted() && t.kind == TermKind::nominal && solver_.is_self(t.name)
               ? store_.display_name(solver_.real(t.name))
               : std::string_view{};
}

bool FileTypes::readable(const Site& site) const {
    const auto& t = store_.term(foreign_base(site.type));
    const auto from = t.kind == TermKind::nominal ? store_.written_in(solver_.real(t.name)) : kNoId;
    return from == kNoId || from == store_.nesting(site.place);
}

TermId FileTypes::foreign_base(TermId type) const {
    type = present(type);
    while (store_.term(type).kind == TermKind::foreign) {
        type = store_.shallow_const(store_.args(type)[0]);
    }
    return type;
}

std::string FileTypes::foreign_path(TermId type, bool itself, std::string base_name) const {
    type = present(type); // a call through what may be nil is made on what else it is
    if (exhausted() || store_.term(type).kind != TermKind::foreign) {
        return {};
    }
    std::vector<std::string_view> steps;
    for (; store_.term(type).kind == TermKind::foreign;
         type = store_.shallow_const(store_.args(type)[0])) {
        auto step = store_.name(store_.term(type).name);
        if (rules_.properties_apart && step.starts_with(kPropertyMark)) {
            step.remove_prefix(kPropertyMark.size());
        }
        steps.push_back(step);
    }
    if (steps.front() == kClassItself && !itself) {
        return {}; // a class, not an instance: its name says it already
    }
    std::string out;
    if (const auto& base = store_.term(type); base.kind == TermKind::external) {
        out = std::string(detail::bare_name(store_.name(base.name))) + "()";
    } else if (base.kind == TermKind::nominal) {
        out = base_name.empty() ? hint(type) : std::move(base_name);
        if (out.empty()) {
            return {};
        }
    } else {
        return {};
    }
    for (auto s = steps.rbegin(); s != steps.rend(); ++s) {
        out += ' ';
        out += *s;
    }
    // A name the path syntax cannot hold (`ns . T`) is not a path.
    const auto words = static_cast<std::size_t>(std::ranges::count(out, ' '));
    return words == steps.size() ? out : std::string{};
}

std::string FileTypes::class_itself(TermId type) const {
    type = present(type);
    const auto& t = store_.term(type);
    if (exhausted()) {
        return {};
    }
    if (t.kind == TermKind::foreign && store_.name(t.name) == kClassItself) {
        return foreign_path(type, true);
    }
    const bool one = t.kind == TermKind::statics && !solver_.is_self(t.name);
    const auto name = one ? path_name(t.name) : std::string{};
    return name.empty() ? name : name + " " + std::string(kClassItself);
}

std::string_view FileTypes::external_callee(TermId type) const {
    if (exhausted()) {
        return {};
    }
    const auto& t = store_.term(present(type));
    return t.kind == TermKind::external ? detail::bare_name(store_.name(t.name))
                                        : std::string_view{};
}

std::optional<std::uint32_t> FileTypes::callee_seen_at(TermId type) const {
    const auto& t = store_.term(present(type));
    if (exhausted()) {
        return std::nullopt;
    }
    if (t.kind == TermKind::nominal) { // `run(0)`
        const auto at = store_.declared_at(t.name);
        return at == kNoId ? std::nullopt : std::optional(at);
    }
    return t.kind == TermKind::external ? detail::seen_at(store_.name(t.name)) : std::nullopt;
}

} // namespace ulsp::analysis::types
