// C++ receivers: the class a member is called on, from the expression in front
// of it (extract/cpp_types.hpp has its form). Every name in one is looked up
// like any other; a step that is not certain leaves the whole unknown.
#include "../extract/cpp_types.hpp"
#include "closed_sets.hpp"
#include "cpp_entities.hpp"
#include "cpp_lookup.hpp"
#include "cpp_paths.hpp"
#include "cpp_standard.hpp"
#include "cpp_value.hpp"
#include "records.hpp"

#include <algorithm>
#include <charconv>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::RefContext;
using graph::Provenance;

namespace {
// Markers only occur outside template arguments. Strip before class/alias lookup.
std::string_view object_type(std::string_view type) {
    const auto end = type.find_last_not_of('*');
    return end == std::string_view::npos ? std::string_view{} : type.substr(0, end + 1);
}

char object_cv(std::string_view type) {
    const auto object = object_type(type);
    return object.ends_with('!') || object.ends_with('~') ? object.back() : '\0';
}

void set_cv(std::string& type, char cv = '\0') {
    const auto at = object_type(type).size();
    if (object_cv(type) != '\0') {
        type.erase(at - 1, 1);
        if (cv != '\0') {
            type.insert(at - 1, 1, cv);
        }
    } else if (cv != '\0' && at != 0) {
        type.insert(at, 1, cv);
    }
}

void select_object_overload(Workspace& ws, std::vector<SymRef>& members, char cv, bool no_arguments,
                            bool& doubt) {
    using namespace extract::detail;
    if (doubt || cv == '\0' || !no_arguments || members.empty() ||
        (cv == '!' && members.size() == 1)) {
        return;
    }
    const auto object = [&](SymRef t) -> std::uint8_t {
        ws.candidates_examined.step();
        const auto& r = ws.records[t.file];
        const auto& arity = *r.surface().arity;
        const auto at = std::ranges::lower_bound(arity.function, t.def);
        if (r.is_static(t.def) || at == arity.function.end() || *at != t.def ||
            arity.shape.empty()) {
            return 0;
        }
        const auto row = static_cast<std::size_t>(at - arity.function.begin());
        return static_cast<std::uint8_t>(arity.shape[row] & (kCppConstObject | kCppMutableObject));
    };
    // With no explicit arguments, defaults affect viability, not ranking.
    // An unsupported implicit object parameter can still change the winner.
    std::vector<SymRef> preferred;
    preferred.reserve(members.size());
    for (const auto t : members) {
        const auto shape = object(t);
        if (shape == 0) {
            return;
        }
        if (shape == (cv == '~' ? kCppConstObject : kCppMutableObject)) {
            preferred.push_back(t);
        }
    }
    if (!preferred.empty()) {
        members = std::move(preferred);
    } else if (cv == '~') {
        doubt = true; // no viable target, keep the candidates rather than looking in bases
    }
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
        if (value.text.starts_with("::std::")) {
            value.text.erase(0, 2); // the library's names are asked by one spelling
        }
        auto type = object_type(value.text);
        const auto stars = value.text.substr(type.size());
        type.remove_suffix(object_cv(type) != '\0' ? 1 : 0);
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
            return t.file == found.file && cpp_alias(t).has_value();
        };
        if (target.size() < 2 || target.front() != '=' || !seen.any() || seen.conditional ||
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

/// `def` is `using Id = X;` or a typedef: its members are another type's.
std::optional<CppName> Lookup::cpp_alias(SymRef def) const {
    ws_.candidates_examined.step();
    const auto& record = rec(def.file);
    const auto& facts = record.surface();
    if (facts.defs.kind[def.def] != DefKind::type) {
        return std::nullopt;
    }
    const auto& hidden = facts.cpp->hidden;
    const auto range = facts.defs.range[def.def].bytes;
    for (const auto& e :
         ws_.cpp_names.by_name(record.def_name[def.def], CppName::Kind::hidden, def.file)) {
        if (facts.str(hidden.type[e.row]).starts_with('=') && range.begin < hidden.at[e.row] &&
            hidden.at[e.row] <= range.end + 1) {
            return e;
        }
    }
    return std::nullopt;
}

bool Lookup::cpp_alias_row(const CppName& e) const {
    const auto& facts = rec(e.file).surface();
    const auto name = ws_.strings.find(facts.str(facts.cpp->hidden.name[e.row]));
    // Its own: `using T = int;` in one function is no `T` of a template beside it.
    return name && std::ranges::any_of(rec(e.file).by_name.find(*name), [&](std::uint32_t row) {
               const auto alias = cpp_alias({e.file, row});
               return alias && alias->row == e.row;
           });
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
            (e.ref.file != file_ && ws_.file_local(e)) ||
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
    auto text = std::string_view(value.text);
    text.remove_suffix(object_cv(text) != '\0' ? 1 : 0);
    const auto plain = cpp_untemplated(text);
    Lookup there(ws_, value.file, rec(value.file).surface(), consulted_, stems_);
    there.at_ = value.at;
    if (there.cpp_hidden_head(plain)) {
        return std::nullopt;
    }
    auto provenance = Provenance::resolved;
    auto cls = there.type_named(plain, value.enclosing, provenance);
    if (!cls || provenance != Provenance::resolved || cpp_alias(*cls)) {
        return std::nullopt;
    }
    cls = cpp_definition(*cls);
    // `Box<int>` may be the one `template <> class Box<int>` writes out, and so
    // may a `Box` whose arguments its constructor's tell.
    doubt = cpp_specialized(
        rec(cls->file).surface().str(rec(cls->file).surface().defs.qualified_name[cls->def]));
    return cls;
}

/// `T` of `T::make` is a template parameter at at_, or a local alias that is not told: what
/// is inside another `T` is not meant. A variable called that hides no path.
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
                   facts.str(hidden.type[e.row]) == "=" && hidden.at[e.row] <= at_ &&
                   hidden.scope[e.row].begin <= at_ && at_ < hidden.scope[e.row].end;
        });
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
        const auto text = rec(target.file).surface().str(defs.type[target.def]);
        if (declared && outside(target)) {
            continue; // the declaration in the class says it
        }
        if (extract::callable(kind) != call || text.empty() || (out && out->text != text)) {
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

std::optional<Lookup::CppValue> Lookup::cpp_step(const CppValue& on, std::string_view step) {
    const bool pointer = on.text.ends_with('*');
    if (step == "std" || step == "std:const") {
        if (!cpp_std_at(file_, at_, definition_at(facts_, at_))) {
            return std::nullopt;
        }
        return step == "std" ? std::optional(on) : cpp_step(on, "const");
    }
    if (step == "copy" || step == "const" || step == "pointee-const" || step == "cv?") {
        auto out = on;
        if (step == "cv?") {
            set_cv(out.text);
        } else if (!pointer && step == "copy") {
            set_cv(out.text, '!'); // by-value auto drops top-level cv
        } else if ((!pointer && step == "const") ||
                   (pointer && !on.text.ends_with("**") && step == "pointee-const")) {
            set_cv(out.text, '~');
        }
        return out;
    }
    const bool standard = !pointer && cpp_standard(on);
    bool doubt = false;
    if (step == "&") {
        // A class or a function may say what its address is; the library
        // declares no `operator&` for its own types, a program may.
        if (!pointer && cpp_free_address()) {
            return std::nullopt;
        }
        if (!pointer && !standard) {
            const auto cls = cpp_class(on, doubt);
            if (!cls || doubt || !cpp_plain_address(*cls)) {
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
    const bool zero = step.ends_with(":0()");
    if (standard) {
        // A `default_delete` written out may name another `pointer`: which
        // one a `unique_ptr` holds is not read (the shortcut is the primary's).
        if (on.text.starts_with("std::unique_ptr<") && cpp_specialized("std::default_delete")) {
            return std::nullopt;
        }
        auto text = on.text;
        set_cv(text);
        const auto written =
            zero ? std::string(step.substr(0, step.size() - 4)) + "()" : std::string(step);
        const auto type = standard_step(text, written);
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
    const auto name = step.substr(1, step.size() - (zero ? 5 : call ? 3 : 1));
    if (!call) {
        auto field = cpp_field(*cls, name);
        if (field && !field->text.ends_with('*') && object_cv(on.text) != '!') {
            set_cv(field->text); // a const owner, mutable field or reference may differ
        }
        return field;
    }
    auto members = cpp_members(*cls, name, RefContext::call, doubt);
    if (zero && !doubt) {
        passed_ = 0;
        std::erase_if(members, [&](SymRef t) { return !takes_arguments(t); });
        passed_.reset();
    }
    select_object_overload(ws_, members, object_cv(on.text), zero, doubt);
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
        if (auto field = cpp_field(*owner, spelled)) {
            if (!field->text.ends_with('*')) {
                set_cv(field->text); // the implicit object's cv is not known here
            }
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
    if (call && (extract::names_type(kind) && kind != DefKind::type)) { // `S()`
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
        passed_.reset(); // lookup and name hiding precede overload viability
        auto members = cpp_members(*cls, name, context, doubt);
        passed_ = passed;
        if (context == RefContext::call && passed && !doubt) {
            if (!members.empty()) {
                const auto fits = [&](SymRef t) { return takes_arguments(t); };
                const auto refused = std::ranges::stable_partition(members, fits);
                doubt = refused.begin() == members.begin();
                passed_.reset(); // this set was checked before merging declaration and body
                if (!doubt) {
                    members.erase(refused.begin(), refused.end());
                }
            }
            select_object_overload(ws_, members, object_cv(value->text), *passed == 0, doubt);
        }
        merge_cpp_entities(ws_, file_, members);
        out = Outcome::of(std::move(members), Provenance::resolved);
        out.closed =
            out.kind == Outcome::Kind::candidates && ClosedSets::one_name(*this, out.targets);
        if (doubt) {
            out.demote();
        }
    }
    return out;
}

} // namespace ulsp::analysis::resolve
