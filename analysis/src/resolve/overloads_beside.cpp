// Whether a method that a rule passed over may be meant beside the one it chose. No types of
// arguments are compared: an override is that method again, Swift's labels tell two apart
// (swift_labels.hpp), and a call on a class names nothing of an instance.
#include "imports.hpp"
#include "overloads.hpp"
#include "overrides.hpp"
#include "quoted_programs.hpp"
#include "swift_labels.hpp"

#include <algorithm>
#include <cstddef>
#include <string_view>
#include <vector>

namespace ulsp::analysis::resolve {

bool overloads_by_type(std::string_view language) {
    return language == "java" || language == "kotlin" || language == "csharp" ||
           language == "scala" || language == "cpp" || language == "swift";
}

using extract::DefKind;
using extract::kNone;
using extract::RefContext;

Outcome Overloads::inherited_around(std::string_view name, RefContext context, std::uint32_t from,
                                    std::uint32_t to) const {
    const auto& here = in_.self_;
    const auto& defs = in_.facts_.defs;
    const bool value =
        context == RefContext::call || context == RefContext::read || context == RefContext::write;
    if (!value ||
        !(here.language == "java" || here.language == "kotlin" || here.language == "csharp" ||
          here.language == "scala" || here.language == "swift")) {
        return {};
    }
    const auto unseen = [&] { // the one of a base that is not here, or maybe behind it
        return (in_.call_ != nullptr && in_.call_->of_library) || !in_.ws_.behind.empty();
    };
    const bool before = unseen(); // by what was asked already
    for (auto p = from; p != to && p != kNone; p = defs.parent[p]) {
        const bool type = extract::owns_members(defs.kind[p]);
        if (type && here.bases.find(p).empty() && !detail::in_parts(here, p)) {
            continue;
        }
        const auto cls = type ? std::optional(SymRef{in_.file_, p}) : in_.owner_of(p);
        if (!cls || (!type && cls->file == in_.file_ && in_.visible_from(cls->def, p))) {
            continue; // a method of a class, which comes next
        }
        auto found = in_.member_of(*cls, name, context, 0);
        if (!before && unseen()) {
            return Outcome::park();
        }
        std::erase_if(found, [&](SymRef member) {
            const auto& there = in_.rec(member.file);
            const auto owner = there.surface().defs.parent[member.def];
            const bool closed = is_private(there, member.def) ||
                                (!type && there.surface().defs.visibility[member.def] ==
                                              extract::Visibility::protected_);
            // A class of C# has nothing of an interface's.
            return (closed && SymRef{member.file, owner} != SymRef{in_.file_, cls->def}) ||
                   (here.language == "csharp" && owner != kNone &&
                    there.surface().defs.kind[owner] == DefKind::interface &&
                    defs.kind[p] != DefKind::interface);
        });
        auto o = Outcome::of(std::move(found), graph::Provenance::resolved);
        if (o.found() && (context != RefContext::call || !refuses(o))) {
            return o;
        }
    }
    return {};
}

std::optional<bool> Overloads::of_class(std::uint32_t ref) const {
    const auto& facts = in_.facts_;
    const auto& refs = facts.refs;
    const auto& language = in_.self_.language;
    // Kotlin's of an object are of no class, `Big::of` may be either's, and C++ asks its scopes.
    if (language == "kotlin" || language == "cpp" || refs.context[ref] != RefContext::call) {
        return std::nullopt;
    }
    const auto receiver = facts.str(refs.receiver[ref]);
    const auto from = scope_of(facts, ref);
    // `self` is a value, or in a `static func` the type.
    const bool swift = language == "swift";
    if (receiver.empty() || (swift && receiver == "self")) {
        auto around = from;
        while (around != kNone && !extract::is_member(facts, around)) {
            around = facts.defs.parent[around];
        }
        const bool in_static = around != kNone && in_.self_.is_static(around);
        // Swift alone names nothing of the class so in a method of a value.
        const bool told = swift && around != kNone && extract::callable(facts.defs.kind[around]);
        return in_static || told ? std::optional(in_static) : std::nullopt;
    }
    if (refs.receiver_via[ref] != extract::TypeVia::none) { // a value; Java's names both
        const bool told = refs.receiver_via[ref] == extract::TypeVia::type && language != "java";
        return told ? std::optional(false) : std::nullopt;
    }
    const bool names_class =
        !in_.variable_named(receiver, from) && in_.types_named(receiver, from).certain();
    return names_class ? std::optional(true) : std::nullopt;
}

bool Overloads::overrides(SymRef own, SymRef member, const std::vector<SymRef>& beside) const {
    Lookup at(in_.ws_, own.file, in_.rec(own.file).surface(), in_.consulted_, in_.stems_);
    std::vector<ResolvedEdge> unused;
    Overrides rules(in_.ws_, own.file, at, unused);
    const auto same = rules.same(own, member);
    const auto& language = in_.rec(own.file).language;
    if (same != Tri::maybe || language == "cpp") {
        // `int` and `const char*` may be one type to C++, and a `using` is there for another.
        return same == Tri::yes;
    }
    const auto& mine = in_.rec(own.file).surface();
    const auto said = mine.parameters_of(own.def);
    if (!said.empty() && said == in_.rec(member.file).surface().parameters_of(member.def) &&
        (language != "java" || java_spells_one(own, member))) {
        return true; // a type that both spell so
    }
    // `Int` over `T`, or beside `[Int]`: where it does not say that it overrides one, it is
    // another, but for what an interface asks for. Kotlin alone wants the word there.
    const auto cls = class_of(member);
    if (language == "scala" && (mine.defs.modifiers[own.def] & extract::modifier::override_) == 0) {
        // It has to say so over one that is written, in a trait too.
        return (in_.rec(member.file).surface().defs.modifiers[member.def] &
                extract::modifier::abstract_) != 0;
    }
    if (!cls || (mine.defs.modifiers[own.def] & extract::modifier::override_) == 0) {
        return cls && language != "kotlin" &&
               in_.rec(cls->file).surface().defs.kind[cls->def] == DefKind::interface;
    }
    return std::ranges::none_of(beside, [&](SymRef other) { // it overrides that one, not this
        return other != member && other.def != kNone && rules.same(own, other) == Tri::yes;
    });
}

bool Overloads::stands_beside(SymRef member, const std::vector<SymRef>& found,
                              const std::vector<SymRef>& beside) const {
    if (member.def == kNone || std::ranges::find(found, member) != found.end()) {
        return false;
    }
    const auto& there = in_.rec(member.file);
    if (!extract::callable(there.surface().defs.kind[member.def]) || takes(member) == Tri::no) {
        return false;
    }
    const auto counts = in_.passed_ ? counts_of(there, member.def) : std::nullopt; // C++
    if (counts && (*in_.passed_ < counts->least ||
                   (*in_.passed_ > counts->most && counts->most != extract::kAnyArity))) {
        return false;
    }
    // Of a method that is named and not called, `till.open`, no labels are told.
    const bool told = in_.call_ != nullptr && !in_.call_->labels.empty();
    const auto fits_both = [&](SymRef own) {
        return one_call_fits(in_.rec(own.file), own.def, there, member.def);
    };
    if (there.language == "swift" &&
        (in_.swift_sees(member) == Lookup::Reach::no ||
         (!told && !untold_ && std::ranges::none_of(found, fits_both)))) {
        return false;
    }
    return std::ranges::none_of(found, [&](SymRef own) { return overrides(own, member, beside); });
}

void Overloads::add_other_parts(SymRef target, SymRef cls, std::vector<SymRef>& found) const {
    const auto& record = in_.rec(target.file);
    const auto partial = [&](SymRef def) {
        return (in_.rec(def.file).surface().defs.modifiers[def.def] & extract::modifier::partial) !=
               0;
    };
    const bool swift = record.language == "swift"; // `extension Till`, in any file
    // A `partial` method is one, declared here and written there.
    if (!swift && (record.language != "csharp" || !partial(cls) || partial(target))) {
        return;
    }
    std::vector<SymRef> others;
    for (const auto& e : in_.ws_.names.by_qname(record.def_qname[target.def])) {
        in_.ws_.candidates_examined.step();
        if (e.ref == target || e.family != record.family || !in_.reachable(e)) {
            continue;
        }
        const auto other = class_of(e.ref);
        if (swift ? other != cls
                  : !other || !partial(*other) || partial(e.ref) ||
                        detail::csharp_kin(in_.ws_, target.file, e.ref.file) ==
                            CSharpProjects::Kin::none) {
            continue;
        }
        others.push_back(e.ref);
    }
    for (const auto other : in_own_order(in_.ws_, std::move(others))) {
        // `void IDoor.Open() {}` takes what the `Open()` of another part takes, and is not it.
        if (stands_beside(other, swift ? found : std::vector<SymRef>{}) &&
            std::ranges::find(found, other) == found.end()) {
            found.push_back(other);
        }
    }
}

bool Overloads::constructs(std::string_view language, Sid name) const {
    const auto* rules = in_.ws_.languages.find(language);
    return rules != nullptr &&
           std::ranges::find(rules->constructors(), in_.ws_.strings.str(name)) !=
               rules->constructors().end();
}

std::vector<SymRef> Overloads::with_inherited(std::span<const SymRef> targets) const {
    auto found = in_own_order(in_.ws_, {targets.begin(), targets.end()});
    for (std::size_t i = 0; i < targets.size(); ++i) {
        const auto target = found[i];
        const auto& there = in_.rec(target.file);
        // C++ hides what a base has of the name.
        if (target.def == kNone || !overloads_by_type(there.language) || there.language == "cpp" ||
            !extract::callable(there.surface().defs.kind[target.def])) {
            continue;
        }
        const auto name = there.def_name[target.def];
        in_.consulted_.insert(name);
        if (in_.ws_.names.by_name(name).size() <= found.size() || // nothing else is called that
            constructs(there.language, name)) {
            continue;
        }
        if (const auto cls = class_of(target)) {
            add_other_parts(target, *cls, found);
            add_inherited({.cls = *cls}, in_.ws_.strings.str(name), RefContext::call, found);
        }
    }
    return found;
}

} // namespace ulsp::analysis::resolve
