// C++ receivers: the class a member is called on, from the expression in front
// of it (extract/cpp_types.hpp has its form). Every name in one is looked up
// like any other; a step that is not certain leaves the whole unknown.
#include "cpp_entities.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "cpp_standard.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

/// A value's type, spelled where `file`, `at` and `enclosing` say. `cls`: the
/// class itself, when it is known already; `text` then holds only the `*`s.
struct Lookup::CppValue {
    std::string text;
    FileId file = 0;
    std::uint32_t at = extract::kNone;
    std::uint32_t enclosing = extract::kNone;
    std::optional<SymRef> cls;

    CppValue spelled(std::string_view type) const {
        return {std::string(type), file, at, enclosing, {}};
    }
};

namespace {

/// The innermost definition around byte `at`.
std::uint32_t definition_at(const extract::FileFacts& facts, std::uint32_t at) {
    const auto& defs = facts.defs;
    const auto next = std::ranges::upper_bound(
        defs.range, at, {}, [](const extract::Range& r) { return r.bytes.begin; });
    auto d = next == defs.range.begin() ? extract::kNone
                                        : static_cast<std::uint32_t>(next - defs.range.begin() - 1);
    while (d != extract::kNone && defs.range[d].bytes.end <= at) {
        d = defs.parent[d];
    }
    return d;
}

} // namespace

/// `std::` of `value` is the standard library's.
bool Lookup::cpp_standard(const CppValue& value) {
    return value.text.starts_with("std::") && cpp_std_at(value.file, value.at, value.enclosing);
}

bool Lookup::cpp_std_at(FileId file, std::uint32_t at, std::uint32_t enclosing) {
    const auto std_name = consult("std");
    const auto other = [&](const NameEntry& e) {
        return e.kind != DefKind::module || rec(e.ref.file).def_qname[e.ref.def] != std_name;
    };
    const bool only = ws_.cpp_one_std
                          ? *ws_.cpp_one_std
                          : ws_.cpp_names.by_name(std_name).empty() &&
                                std::ranges::none_of(ws_.names.by_name(std_name), other);
    ws_.cpp_one_std = only;
    if (only) {
        return true;
    }
    Lookup there(ws_, file, rec(file).surface(), consulted_, stems_);
    return there.cpp().standard({.offset = at, .enclosing = enclosing});
}

/// The class `whole` names, or one around it, has a specialization: which of
/// them is used is not asked.
bool Lookup::cpp_specialized(std::string_view whole) {
    const auto plain = cpp_untemplated(whole);
    for (std::string_view path = plain; !path.empty(); path = cpp_parent(path)) {
        const auto name = ws_.strings.find(path);
        if (name && ws_.names.is_namespace(*name)) {
            break;
        }
        if (name && std::ranges::any_of(ws_.cpp_names.by_name(consult(cpp_last(path)),
                                                              CppName::Kind::specialization),
                                        [&](const CppName& e) { return e.owner == *name; })) {
            return true;
        }
    }
    return false;
}

/// `value` with the alias its type is spelled by replaced: `SnapshotPtr` by
/// `std::shared_ptr<Snapshot>`. Only an alias no other hidden name is called like.
Lookup::CppValue Lookup::cpp_unaliased(CppValue value) {
    constexpr int max_depth = 4;
    for (int depth = 0; depth < max_depth && !value.cls; ++depth) {
        const auto stars = value.text.substr(std::min(value.text.find('*'), value.text.size()));
        const auto type = value.text.substr(0, value.text.size() - stars.size());
        if (auto made = standard_made(type); !made.empty()) {
            value.text = cpp_standard(value) ? made + stars : std::string{};
            break;
        }
        if (type.empty() || type.find('<') != std::string::npos) {
            break;
        }
        const auto hidden = ws_.cpp_names.by_name(consult(cpp_last(type)), CppName::Kind::hidden);
        if (hidden.size() != 1 || cpp_standard(value)) {
            break;
        }
        const CppName found = hidden.front();
        const auto& facts = rec(found.file).surface();
        const auto target = facts.str(facts.cpp->hidden.type[found.row]);
        const auto declared_at = facts.cpp->hidden.at[found.row];
        Lookup there(ws_, value.file, rec(value.file).surface(), consulted_, stems_);
        there.at_ = value.at;
        if (there.cpp_hidden_head(type)) {
            break;
        }
        const auto path = cpp_parent(type);
        const CppLookup::Site site{.offset = value.at, .enclosing = value.enclosing};
        const auto seen =
            path.empty() ? there.cpp().unqualified(type, RefContext::type, site, extract::kNone)
                         : there.cpp().qualified(path, cpp_last(type), RefContext::type, site);
        // An alias is a definition too: the name may mean no other.
        const auto alias = [&](SymRef t) {
            if (t.file != found.file) {
                return false; // its row says nothing of this file's table
            }
            const auto range = facts.defs.range[t.def].bytes;
            return range.begin < declared_at && declared_at <= range.end + 1;
        };
        if (target.size() < 2 || target.front() != '=' || !seen.hidden || seen.conditional ||
            seen.uncertain || !std::ranges::all_of(seen.targets, alias)) {
            break;
        }
        value = {.text = std::string(target.substr(1)) + stars,
                 .file = found.file,
                 .at = declared_at,
                 .enclosing = definition_at(facts, declared_at),
                 .cls = std::nullopt};
    }
    return value;
}

/// A class whose member is used is defined, also when all a file shows of it is
/// `class X;`: the one definition with that name.
SymRef Lookup::cpp_definition(SymRef cls) const {
    if (cpp_has_body(rec(cls.file).surface(), cls.def)) {
        return cls;
    }
    std::optional<SymRef> only;
    for (const auto& e : ws_.names.by_qname(rec(cls.file).def_qname[cls.def])) {
        if (!accepts(RefContext::type, e.kind) || !e.global ||
            (e.file_local && e.ref.file != file_) ||
            !cpp_has_body(rec(e.ref.file).surface(), e.ref.def)) {
            continue;
        }
        if (only) {
            return cls;
        }
        only = e.ref;
    }
    return only.value_or(cls);
}

std::optional<SymRef> Lookup::cpp_class(const CppValue& value, bool& doubt) {
    if (value.cls) {
        return value.text.empty() ? value.cls : std::nullopt;
    }
    if (value.text.empty() || value.text.ends_with('*') || value.text.ends_with(']')) {
        return std::nullopt;
    }
    const auto plain = cpp_untemplated(value.text);
    Lookup there(ws_, value.file, rec(value.file).surface(), consulted_, stems_);
    there.at_ = value.at;
    if (there.cpp_hidden_head(plain)) {
        return std::nullopt;
    }
    auto provenance = Provenance::resolved;
    auto cls = there.type_named(plain, value.enclosing, provenance);
    if (!cls || provenance != Provenance::resolved) {
        return std::nullopt;
    }
    cls = cpp_definition(*cls);
    // `Box<int>` may be the one `template <> class Box<int>` writes out, and so
    // may a `Box` whose arguments its constructor's tell.
    doubt = cpp_specialized(
        rec(cls->file).surface().str(rec(cls->file).surface().defs.qualified_name[cls->def]));
    return cls;
}

/// `T` of `T::make` is a template parameter or a local alias at at_: what is
/// inside another `T` is not meant. A variable called that hides no path.
bool Lookup::cpp_hidden_head(std::string_view path) {
    const auto cut = path.find("::");
    if (cut == std::string_view::npos || cut == 0) {
        return false;
    }
    const auto& facts = self_.surface();
    const auto& hidden = facts.cpp->hidden;
    return std::ranges::any_of(
        ws_.cpp_names.by_name(consult(path.substr(0, cut)), CppName::Kind::hidden, file_),
        [&](const CppName& e) {
            return hidden.scope_kind[e.row] == extract::CppScope::block &&
                   facts.str(hidden.type[e.row]).starts_with('=') && hidden.at[e.row] <= at_ &&
                   hidden.scope[e.row].begin <= at_ && at_ < hidden.scope[e.row].end;
        });
}

/// The field `name` of `cls` or of its first base that has one; one whose type
/// is not told, or may not be there, has an empty `text`.
std::optional<Lookup::CppValue> Lookup::cpp_field(SymRef cls, std::string_view name, int depth) {
    constexpr int max_depth = 4;
    const auto& record = rec(cls.file);
    const auto& facts = record.surface();
    const auto& hidden = facts.cpp->hidden;
    const auto body = facts.defs.range[cls.def].bytes;
    std::optional<CppValue> out;
    for (const auto& e : ws_.cpp_names.by_name(consult(name), CppName::Kind::hidden, cls.file,
                                               record.def_qname[cls.def])) {
        ++ws_.candidates_examined;
        const auto at = hidden.at[e.row];
        if (hidden.scope_kind[e.row] != extract::CppScope::type || at < body.begin ||
            at > body.end || cpp().excluded(cls.file, at, at_)) {
            continue;
        }
        const auto type = facts.str(hidden.type[e.row]);
        if ((out && out->text != type) || cpp().conditional(cls.file, at, at_)) {
            return CppValue{}; // an `#if` has two, or this one and a base's
        }
        out = CppValue{.text = std::string(type),
                       .file = cls.file,
                       .at = at,
                       .enclosing = cls.def,
                       .cls = std::nullopt};
    }
    if (!out && cpp().member_using(cls, name)) {
        return CppValue{}; // `using Base::f;`: not the first base's
    }
    if (out || depth > max_depth) {
        return out;
    }
    Lookup there(ws_, cls.file, facts, consulted_, stems_);
    const auto parents = record.bases.find(cls.def);
    for (const auto r : parents) {
        const auto base = there.proven_base(r);
        if (!base || *base == cls) {
            return std::nullopt; // what it has is not known
        }
        if (auto found = cpp_field(*base, name, depth + 1)) {
            return found;
        }
    }
    return std::nullopt;
}

/// What the definitions `targets`, one entity or overloads, all say: a
/// variable's type, or with `call` what calling them gives.
std::optional<Lookup::CppValue> Lookup::cpp_value_of(std::span<const SymRef> targets, bool call) {
    const auto outside = [&](SymRef t) {
        return extract::cpp_out_of_line(rec(t.file).surface().defs, t.def);
    };
    const bool declared = !std::ranges::all_of(targets, outside);
    std::optional<CppValue> out;
    for (const auto target : targets) {
        const auto& defs = rec(target.file).surface().defs;
        const auto kind = defs.kind[target.def];
        const bool callable = kind == DefKind::function || kind == DefKind::method;
        const auto text = rec(target.file).surface().str(defs.type[target.def]);
        if (declared && outside(target)) {
            continue; // the declaration in the class says it
        }
        if (callable != call || text.empty() || (out && out->text != text)) {
            return std::nullopt;
        }
        if (!out) {
            // `S ns::f()`: `S` stands outside what `ns::f` opens.
            out = CppValue{.text = std::string(text),
                           .file = target.file,
                           .at = defs.name_range[target.def].bytes.begin,
                           .enclosing = outside(target) ? defs.parent[target.def] : target.def,
                           .cls = std::nullopt};
        }
    }
    return out;
}

/// The members `name` of `cls`. `doubt`: another class's may be meant.
std::vector<SymRef> Lookup::cpp_members(SymRef cls, std::string_view name, RefContext context,
                                        bool& doubt) {
    auto found = member_of(cls, name, context, 0);
    const auto begin = [&](SymRef t) {
        return rec(t.file).surface().defs.range[t.def].bytes.begin;
    };
    const auto excluded = [&](SymRef t) { return cpp().excluded(t.file, begin(t), at_); };
    if (!std::ranges::all_of(found, excluded)) {
        std::erase_if(found, excluded);
    }
    // What is declared in an `#if` may not hide a base's. A body outside the
    // class hides nothing.
    const auto inside = [&](SymRef t) { return in_class(rec(t.file).surface(), t.def); };
    const bool declared = std::ranges::any_of(found, inside);
    doubt = doubt || std::ranges::any_of(found, [&](SymRef t) {
                return (inside(t) || !declared) && cpp().conditional(t.file, begin(t), at_);
            });
    // `template <> void Box<int>::m() {}`.
    const auto specialized = ws_.cpp_names.by_name(consult(name), CppName::Kind::specialization);
    doubt = doubt || std::ranges::any_of(found, [&](SymRef t) {
                return std::ranges::find(specialized, rec(t.file).def_qname[t.def],
                                         &CppName::owner) != specialized.end();
            });
    // A function object, or `using Base::m;` of a base that is not the one found.
    doubt = doubt || (!found.empty() && cpp_field_called(cls, name, found));
    return found;
}

bool Lookup::cpp_field_called(SymRef cls, std::string_view name, std::span<const SymRef> found) {
    const auto& record = rec(cls.file);
    const auto& usings = record.surface().cpp->usings;
    const auto owner = [&](SymRef t) {
        const auto& facts = rec(t.file).surface();
        return cpp_untemplated(cpp_parent(facts.str(facts.defs.qualified_name[t.def])));
    };
    bool picked = false;
    for (const auto& e : ws_.cpp_names.by_name(consult(name), CppName::Kind::using_name, cls.file,
                                               record.def_qname[cls.def])) {
        if (usings.scope_kind[e.row] != extract::CppScope::type) {
            continue;
        }
        const auto base = cpp_untemplated(cpp_parent(record.surface().str(usings.path[e.row])));
        if (!std::ranges::all_of(found,
                                 [&](SymRef t) { return cpp_last(owner(t)) == cpp_last(base); })) {
            return true;
        }
        picked = true;
    }
    return !picked && cpp_field(cls, name, 0).has_value();
}

/// `&x` of a `cls` is a pointer to it: neither the class, nor a base, nor a free
/// function says otherwise. A base out of sight may, unless it is the standard
/// library's.
bool Lookup::cpp_plain_address(SymRef cls, int depth) {
    constexpr int max_depth = 4;
    const auto name = consult("&"); // extract/cpp_scopes.cpp: an overload of it
    const auto free = [&](const CppName& e) {
        return rec(e.file).surface().cpp->hidden.scope_kind[e.row] != extract::CppScope::type;
    };
    const auto& record = rec(cls.file);
    if (depth > max_depth ||
        (depth == 0 &&
         std::ranges::any_of(ws_.cpp_names.by_name(name, CppName::Kind::hidden), free)) ||
        !ws_.cpp_names.by_name(name, CppName::Kind::hidden, cls.file, record.def_qname[cls.def])
             .empty()) {
        return false;
    }
    const auto& facts = record.surface();
    Lookup there(ws_, cls.file, facts, consulted_, stems_);
    return std::ranges::all_of(record.bases.find(cls.def), [&](std::uint32_t r) {
        if (const auto base = there.proven_base(r)) {
            return *base != cls && cpp_plain_address(*base, depth + 1);
        }
        return facts.str(facts.refs.receiver[r]) == "std" &&
               cpp_std_at(cls.file, facts.refs.range[r].bytes.begin, facts.defs.parent[cls.def]);
    });
}

std::optional<Lookup::CppValue> Lookup::cpp_step(const CppValue& on, std::string_view step) {
    const bool pointer = on.text.ends_with('*');
    if (step == "std") {
        return cpp_std_at(file_, at_, definition_at(facts_, at_)) ? std::optional(on)
                                                                  : std::nullopt;
    }
    const bool standard = !pointer && cpp_standard(on);
    bool doubt = false;
    if (step == "&") {
        if (!pointer && !standard) { // a class may say what its address is
            const auto cls = cpp_class(on, doubt);
            if (!cls || doubt || !cpp_plain_address(*cls, 0)) {
                return std::nullopt;
            }
        }
        auto out = on;
        out.text += '*';
        return out;
    }
    if (pointer && (step == "*" || step == "[]" || step == "each")) {
        auto out = on;
        out.text.pop_back();
        return out;
    }
    if (standard) {
        const auto type = standard_step(on.text, step);
        return type.empty() ? std::nullopt : std::optional(on.spelled(type));
    }
    if (!step.starts_with('.')) {
        return std::nullopt; // the class's own operator
    }
    const auto cls = cpp_class(on, doubt);
    if (!cls || doubt) {
        return std::nullopt;
    }
    const bool call = step.ends_with("()");
    const auto name = step.substr(1, step.size() - (call ? 3 : 1));
    if (!call) {
        return cpp_field(*cls, name, 0);
    }
    const auto members = cpp_members(*cls, name, RefContext::call, doubt);
    return doubt ? std::nullopt : cpp_value_of(members, true);
}

std::optional<Lookup::CppValue> Lookup::cpp_base(std::string_view base, std::uint32_t enclosing) {
    const CppValue here{
        .text = {}, .file = file_, .at = at_, .enclosing = enclosing, .cls = std::nullopt};
    if (base == "this") {
        auto out = here;
        out.text = "*";
        out.cls = owner_of(enclosing);
        return out.cls ? std::optional(out) : std::nullopt;
    }
    if (base.ends_with("{}")) {
        return here.spelled(base.substr(0, base.size() - 2));
    }
    const bool call = base.ends_with("()");
    const auto spelled = cpp_untemplated(call ? base.substr(0, base.size() - 2) : base);
    const auto context = call ? RefContext::call : RefContext::read;
    const auto path = cpp_parent(spelled);
    if (const auto owner = owner_of(enclosing);
        owner && !call && path.empty() && !spelled.starts_with("::")) {
        if (auto field = cpp_field(*owner, spelled, 0)) {
            return field;
        }
    }
    const auto name = cpp_last(spelled);
    const auto o =
        path.empty() && !spelled.starts_with("::")
            ? by_name(spelled, context, enclosing)
            : cpp_path(path.empty() ? std::string_view("::") : path, name, context, enclosing);
    if (!o.certain() || o.provenance != Provenance::resolved) {
        return std::nullopt;
    }
    const auto target = o.targets.front();
    const auto& facts = rec(target.file).surface();
    const auto kind = facts.defs.kind[target.def];
    if (call && (kind == DefKind::class_ || kind == DefKind::interface)) { // `S()`
        return here.spelled(base.substr(0, base.size() - 2));
    }
    if (!path.empty() && cpp_specialized(cpp_parent(
                             cpp_untemplated(facts.str(facts.defs.qualified_name[target.def]))))) {
        return std::nullopt; // `Kept<int>::make()`
    }
    return cpp_value_of(o.targets, call);
}

Outcome Lookup::cpp_typed(std::string_view expression, std::string_view name, RefContext context,
                          std::uint32_t enclosing) {
    // `passed_` is what the call itself passes, not the ones in front of it.
    const auto passed = std::exchange(passed_, std::nullopt);
    const auto here = at_;
    if (expression.starts_with('@')) { // where the variable in front is declared
        std::uint32_t back = 0;
        const auto end = expression.find(' ');
        std::from_chars(expression.data() + 1, expression.data() + end, back);
        expression.remove_prefix(end + 1);
        at_ -= back;
        enclosing = definition_at(facts_, at_);
    }
    auto end = expression.find(' ');
    const auto plain = [&](std::optional<CppValue> of) {
        return of ? std::optional(cpp_unaliased(std::move(*of))) : of;
    };
    auto value = plain(cpp_base(expression.substr(0, end), enclosing));
    at_ = here;
    while (value && end != std::string_view::npos) {
        const auto from = end + 1;
        end = expression.find(' ', from);
        value = plain(cpp_step(*value, expression.substr(from, end - from)));
    }
    Outcome out;
    if (value && !value->text.ends_with('*') && cpp_standard(*value)) {
        passed_ = passed;
        out.kind = Outcome::Kind::parked; // the library's own member
        return out;
    }
    bool doubt = false;
    const auto cls = value ? cpp_class(*value, doubt) : std::nullopt;
    passed_ = passed;
    if (cls) {
        // A member and its body outside the class are one function.
        auto members = cpp_members(*cls, name, context, doubt);
        merge_cpp_entities(ws_, file_, members);
        out = Outcome::of(std::move(members), Provenance::resolved);
        if (doubt) {
            out.demote();
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
