#include "overloads.hpp"

#include "asked.hpp"
#include "cpp_lookup.hpp"
#include "imports.hpp"
#include "overrides.hpp"
#include "quoted_programs.hpp"
#include "swift_labels.hpp"

#include <algorithm>
#include <array>
#include <set>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::DefKind;
using extract::kNone;
using extract::RefContext;
using extract::Visibility;

/// The methods every object has by its language's root type, which nothing here declares.
bool of_root(std::string_view name) {
    constexpr std::array names{
        std::string_view{"equals"},      std::string_view{"hashCode"},
        std::string_view{"toString"},    std::string_view{"getClass"},
        std::string_view{"clone"},       std::string_view{"finalize"},
        std::string_view{"notify"},      std::string_view{"notifyAll"},
        std::string_view{"wait"},        std::string_view{"Equals"},
        std::string_view{"GetHashCode"}, std::string_view{"GetType"},
        std::string_view{"ToString"},    std::string_view{"MemberwiseClone"},
    };
    return std::ranges::find(names, name) != names.end();
}

/// Private by its word, or in a C# class by the want of one.
bool is_private(const FileRecord& there, std::uint32_t def) {
    const auto& defs = there.surface().defs;
    const auto owner = defs.parent[def];
    if (owner == kNone || !extract::names_type(defs.kind[owner])) {
        return false; // a Kotlin file's own
    }
    return defs.visibility[def] == Visibility::private_ ||
           (there.language == "csharp" && defs.visibility[def] == Visibility::unspecified &&
            defs.kind[owner] != DefKind::interface);
}

std::uint32_t outermost(const extract::Defs& defs, std::uint32_t def) {
    while (def != kNone && defs.parent[def] != kNone) {
        def = defs.parent[def];
    }
    return def;
}

/// Whether `call`, by the types that it writes or by writing none, may mean function `def`.
bool types_fit(const FileRecord& there, std::uint32_t def, const Call& call) {
    namespace shape = extract::type_shape;
    const auto& arity = *there.surface().arity;
    const auto at = std::ranges::lower_bound(arity.function, def);
    if (at == arity.function.end() || *at != def) {
        return true; // not told, or no function
    }
    const auto row = static_cast<std::size_t>(at - arity.function.begin());
    const auto declared = arity.shape.empty() ? std::uint8_t{0} : arity.shape[row];
    if ((declared & shape::of_class) != 0) {
        return true;
    }
    const auto count = declared & shape::count;
    if (call.types) {
        return *call.types == count;
    }
    // C# has the types from the arguments, and `M()` gives none, also of `M<T>(T x = default)`.
    // What an extension is called on is one.
    const bool extension = (there.surface().defs.modifiers[def] & extract::modifier::receiver) != 0;
    const bool untold = there.language == "csharp" && count != 0 && call.passed == 0 && !extension;
    return (declared & shape::written) == 0 && !untold;
}

} // namespace

Call call_at(FileId file, const extract::FileFacts& facts, std::uint32_t ref) {
    const auto told = facts.arity->passes(ref);
    const bool typed = extract::counts_types(facts.language); // else that says how many it passes
    const auto more =
        typed && facts.refs.context[ref] == RefContext::call ? facts.refs.mixin[ref] : 0U;
    Call call{.passed = told || typed ? told : facts.refs.passed(ref),
              .types = std::nullopt,
              .labels = swift_labels_of(facts, ref),
              .file = file,
              .from = scope_of(facts, ref)};
    if ((more & extract::kTypesWritten) != 0) {
        call.types = static_cast<std::uint8_t>(more & extract::type_shape::count);
    }
    return call;
}

std::optional<Counts> counts_of(const FileRecord& there, std::uint32_t def) {
    const auto& arity = *there.surface().arity;
    const auto at = std::ranges::lower_bound(arity.function, def);
    if (at == arity.function.end() || *at != def) {
        return std::nullopt;
    }
    const auto row = static_cast<std::size_t>(at - arity.function.begin());
    return Counts{.least = arity.least[row], .most = arity.most[row]};
}

bool makes_accessor(const FileRecord& there, std::uint32_t def) {
    return there.language == "java" && there.surface().defs.kind[def] == DefKind::field &&
           counts_of(there, def).has_value();
}

bool takes_no_arguments(const FileRecord& there, std::uint32_t def) {
    return there.surface().parameters_of(def) == "()";
}

bool Overloads::in_sight(SymRef target) const {
    const auto& there = in_.rec(target.file);
    if (!is_private(there, target.def) || there.language == "swift") { // swift_sees() tells
        return true;
    }
    const auto& call = *in_.call_;
    const auto& here = in_.rec(call.file);
    const auto& defs = here.surface().defs;
    const auto owner = there.surface().defs.parent[target.def];
    if (there.language == "java") { // of all the types in one that stands alone
        return target.file == call.file && call.from != kNone &&
               outermost(defs, call.from) == outermost(defs, owner);
    }
    // C# may write the class in several files, Scala its companion beside it.
    const bool shared = target.file == call.file || there.language == "csharp";
    for (auto around = call.from; around != kNone && shared; around = defs.parent[around]) {
        if (here.def_qname[around] == there.def_qname[owner]) {
            return true;
        }
    }
    return false;
}

Tri Overloads::takes(SymRef target) const {
    if (untold_ || in_.call_ == nullptr || target.def == kNone) {
        return Tri::yes;
    }
    if (!in_sight(target)) {
        return Tri::no;
    }
    const auto& there = in_.rec(target.file);
    if (there.language == "swift") {
        return labels_fit(there, target.def, in_.call_->labels) ? Tri::yes : Tri::no;
    }
    const auto passed = in_.call_->passed;
    const bool another = there.language != in_.rec(in_.call_->file).language;
    if (!another && extract::counts_types(there.language) &&
        !types_fit(there, target.def, *in_.call_)) {
        return Tri::no;
    }
    // Java calls what Kotlin's class file has: the receiver of an extension is an argument.
    if (!passed || (another && there.language != "java")) {
        return Tri::yes;
    }
    const auto counts = counts_of(there, target.def);
    if (!counts || (counts->least <= *passed &&
                    (*passed <= counts->most || counts->most == extract::kAnyArity))) {
        return Tri::yes;
    }
    if (std::ranges::find(in_.call_->by_default, target) != in_.call_->by_default.end()) {
        return Tri::yes;
    }
    // What it overrides, or in C# its other part, may say the default of an argument left out.
    const auto said_elsewhere =
        there.language == "csharp" ? extract::modifier::partial : extract::modifier::override_;
    if (*passed < counts->least && there.language != "java" &&
        (there.surface().defs.modifiers[target.def] & said_elsewhere) != 0) {
        return Tri::maybe;
    }
    // Scala makes one of `f(a, b)`, and of `f()`, where `f` takes one argument.
    return there.language == "scala" && counts->most == 1 ? Tri::maybe : Tri::no;
}

bool Overloads::any_takes(const std::vector<SymRef>& targets) const {
    return std::ranges::any_of(targets, [&](SymRef t) { return takes(t) == Tri::yes; });
}

bool Overloads::takes_nothing(SymRef target) const {
    const auto& there = in_.rec(target.file);
    if (in_.call_ == nullptr) {
        return extract::holds_value(there.surface().defs.kind[target.def]);
    }
    const auto counts = counts_of(there, target.def);
    return in_.call_->passed == 0 && counts && counts->most == 0;
}

bool Overloads::refuses(const Outcome& o) const {
    return in_.call_ != nullptr && o.found() && !any_takes(o.targets);
}

std::vector<SymRef> Overloads::set_aside(std::vector<SymRef>& found) const {
    if (in_.call_ == nullptr) {
        return {};
    }
    if (any_takes(found)) {
        std::erase_if(found, [&](SymRef t) { return takes(t) != Tri::yes; });
        return {};
    }
    return std::exchange(found, {});
}

void Overloads::prefer_taking(std::vector<SymRef>& found) const {
    if (auto refused = set_aside(found); !refused.empty()) {
        found = std::move(refused);
    }
}

std::vector<SymRef> Overloads::above(const std::vector<SymRef>& own,
                                     std::vector<SymRef> inherited) const {
    const auto most = [&](SymRef t) {
        const auto counts = counts_of(in_.rec(t.file), t.def);
        return counts ? std::optional(counts->most) : std::nullopt;
    };
    std::vector<SymRef> overriding;
    for (const auto mine : own) {
        if (takes(mine) == Tri::maybe && std::ranges::any_of(inherited, [&](SymRef base) {
                return takes(base) == Tri::yes && most(base) == most(mine);
            })) {
            overriding.push_back(mine);
        }
    }
    if (overriding.empty()) {
        return inherited;
    }
    in_.call_->by_default = overriding;
    return overriding;
}

std::vector<SymRef> Overloads::past_library(std::vector<SymRef> own) const {
    if (own.empty()) {
        return own;
    }
    auto outgrown = own;
    std::erase_if(own, [&](SymRef t) { return takes(t) != Tri::maybe; });
    if (own.empty()) {
        in_.call_->of_library = true;
        std::erase_if(outgrown, [&](SymRef t) { return !in_sight(t); });
        in_.call_->outgrown = std::move(outgrown);
    }
    return own;
}

std::vector<SymRef> Overloads::none_above(SymRef cls, std::string_view name,
                                          std::vector<SymRef> own) const {
    const auto kind = in_.rec(cls.file).surface().defs.kind[cls.def];
    if (of_root(name) || kind == DefKind::enum_) { // `Color.valueOf("red")`
        own = past_library(std::move(own));
        in_.call_->outgrown.clear(); // the root's takes it, for certain
        return own;
    }
    std::erase_if(own, [&](SymRef t) { return !in_sight(t); });
    return own;
}

Outcome Overloads::further(const Outcome& nearest, std::string_view name) const {
    const auto& defs = in_.facts_.defs;
    const auto sid = in_.consult(name);
    for (auto o = nearest; refuses(o);) {
        const auto scope = defs.parent[o.targets.front().def];
        if (scope == kNone) {
            break; // beside the types of the file
        }
        if (extract::names_type(defs.kind[scope])) {
            auto found = in_.member_of({in_.file_, scope}, name, RefContext::call, 0);
            if (any_takes(found)) {
                return Outcome::of(std::move(found), graph::Provenance::resolved);
            }
            if (in_.call_->of_library) {
                return Outcome::park();
            }
        }
        o = in_.local(sid, RefContext::call, defs.parent[scope]);
        if (o.found() && !refuses(o)) {
            return o;
        }
    }
    return {};
}

void Overloads::or_outgrown(Outcome& o) const {
    if ((o.kind == Outcome::Kind::none || o.kind == Outcome::Kind::parked) &&
        !in_.call_->outgrown.empty()) {
        o = Outcome::of(std::move(in_.call_->outgrown), graph::Provenance::heuristic);
        o.demote();
    }
}

void Overloads::settle(Outcome& o) const {
    if (in_.call_ == nullptr) {
        return;
    }
    if (!o.found()) {
        or_outgrown(o);
        return;
    }
    const bool of_library = in_.call_->of_library && !o.certain();
    const auto extends = [&](SymRef t) {
        const auto& there = in_.rec(t.file);
        const auto& defs = there.surface().defs;
        // `extension View { func open() {} }` adds it to a class of the library.
        const bool swift = there.language == "swift" && t.def != kNone &&
                           defs.parent[t.def] == kNone &&
                           extract::is_member(there.surface(), t.def);
        return swift ||
               (t.def != kNone && (defs.modifiers[t.def] & extract::modifier::receiver) != 0);
    };
    auto left = o.targets;
    std::erase_if(left,
                  [&](SymRef t) { return takes(t) == Tri::no || (of_library && !extends(t)); });
    if (left.empty()) {
        const bool seen =
            std::ranges::any_of(o.targets, [&](SymRef t) { return t.def == kNone || in_sight(t); });
        if (in_.call_->of_library || !seen) {
            o = Outcome::park();
            or_outgrown(o);
        } else {
            o.demote(); // the code is being written, or read wrong
        }
        return;
    }
    if (left.size() != o.targets.size()) {
        const bool closed = o.closed;
        const bool in_doubt = o.in_doubt || !closed;
        o = Outcome::of(std::move(left), graph::Provenance::resolved);
        if (in_doubt) {
            o.demote();
        } else {
            o.closed = !o.certain();
        }
    }
    if (!any_takes(o.targets)) {
        o.demote();
    }
}

std::optional<SymRef> Overloads::class_of(SymRef target) const {
    const auto& there = in_.rec(target.file);
    const auto& defs = there.surface().defs;
    if (const auto owner = defs.parent[target.def]; owner != kNone) {
        return extract::names_type(defs.kind[owner]) ? std::optional(SymRef{target.file, owner})
                                                     : std::nullopt;
    }
    if (there.language != "cpp" && there.language != "swift") {
        return std::nullopt;
    }
    // `void Till::open() {}`, `extension Till { func open() {} }`
    Lookup at(in_.ws_, target.file, there.surface(), in_.consulted_, in_.stems_);
    return at.owner_of(target.def);
}

bool Overloads::inherits(const Asked& of, SymRef member) const {
    const auto& there = in_.rec(member.file);
    const auto owner = there.surface().defs.parent[member.def];
    const bool of_interface = owner != kNone && there.is_static(member.def) &&
                              there.surface().defs.kind[owner] == DefKind::interface &&
                              there.language != "swift";
    if (is_private(there, member.def) || of_interface) { // a static one is its interface's alone
        return false;
    }
    const bool near = there.package == in_.self_.package;
    if (package_only(there, member.def)) {
        return near && there.package == in_.rec(of.cls.file).package;
    }
    if (there.surface().defs.visibility[member.def] != extract::Visibility::protected_ ||
        (there.language == "java" && near)) {
        return true;
    }
    if (untold_) { // the call is in this file or in the one that is resolved, nobody says where
        const auto& speaker = in_.rec(in_.ws_.speaker);
        return !in_.self_.bases.empty() || !speaker.bases.empty() ||
               (there.language == "java" && speaker.package == there.package);
    }
    // Of a class that is built on one: which, nobody asks here.
    const auto& defs = in_.facts_.defs;
    auto around = of.enclosing;
    while (around != kNone && in_.self_.bases.find(around).empty()) {
        around = defs.parent[around];
    }
    return around != kNone;
}

void Overloads::add_inherited(const Asked& of, std::string_view name, RefContext context,
                              std::vector<SymRef>& found) const {
    const auto cls = of.cls;
    const auto is_interface = [&](SymRef type) {
        return in_.rec(type.file).surface().defs.kind[type.def] == DefKind::interface;
    };
    const auto& language = in_.rec(cls.file).language;
    const bool cpp = language == "cpp";
    std::set<std::pair<FileId, std::uint32_t>> asked{{cls.file, cls.def}};
    std::vector<SymRef> classes{cls};
    for (std::size_t i = 0; i < classes.size() && i < std::size_t{kDeepestBase}; ++i) {
        const auto at = classes[i];
        if (cpp && !in_.cpp().member_using(at, name) &&
            (i == 0 || !in_.direct_members(at, name, context, false).empty())) {
            continue;
        }
        const auto& record = in_.rec(at.file);
        Lookup there(in_.ws_, at.file, record.surface(), in_.consulted_, in_.stems_);
        for (const auto row : record.bases.find(at.def)) {
            const auto proven = there.proven_base(row);
            // One that is not here says nothing, one of Swift that most likely is stays a doubt.
            const auto bases =
                proven ? std::vector{*proven}
                       : in_own_order(in_.ws_, detail::swift_likely_bases(in_.ws_, at.file, row,
                                                                          in_.consulted_));
            for (const auto base : bases) {
                // A C# class has no method of an interface's.
                if ((language == "csharp" && is_interface(base) && !is_interface(cls)) ||
                    !asked.insert({base.file, base.def}).second) {
                    continue;
                }
                in_.ws_.candidates_examined.step(); // a class asked
                classes.push_back(base);
                const auto members =
                    in_own_order(in_.ws_, in_.direct_members(base, name, context, false));
                for (const auto member : members) {
                    if (inherits(of, member) && stands_beside(member, found, members)) {
                        found.push_back(member);
                    }
                }
            }
        }
    }
}

void Overloads::or_passed_over(Outcome& o, std::uint32_t ref) const {
    const auto& refs = in_.facts_.refs;
    const auto context = refs.context[ref];
    if (!o.found() || !overloads_by_type(in_.self_.language) ||
        (context != RefContext::call && context != RefContext::read) ||
        in_.reading_ == Reading::value || (o.in_doubt && o.targets.size() > 1)) {
        return; // a guess by the name alone has them all
    }
    auto found = in_own_order(in_.ws_, o.targets);
    for (std::size_t i = 0; i < o.targets.size(); ++i) {
        const auto target = found[i];
        if (target.def == kNone) {
            continue;
        }
        const auto& there = in_.rec(target.file);
        const auto name = there.def_name[target.def];
        in_.consulted_.insert(name); // `start()` of an imported `open as start`
        if (!extract::callable(there.surface().defs.kind[target.def]) ||
            in_.ws_.names.by_name(name).size() <= found.size() || // nothing else is called that
            constructs(in_.self_.language, name)) {
            continue;
        }
        if (const auto cls = class_of(target)) {
            add_other_parts(target, *cls, found);
            add_inherited({.cls = *cls, .enclosing = refs.enclosing[ref]},
                          in_.ws_.strings.str(name), context, found);
            if (in_.self_.language == "kotlin" && context == RefContext::call &&
                refs.receiver[ref].length == 0) {
                const auto outside = in_.by_name(in_.facts_.str(refs.name[ref]), context, kNone);
                for (const auto function : in_own_order(in_.ws_, outside.targets)) {
                    if (!outside.in_doubt && stands_beside(function, found)) {
                        found.push_back(function);
                    }
                }
            }
        } else if (there.language == "swift" && there.surface().defs.parent[target.def] == kNone) {
            // `func free(_ n: Int)` of the file, and of another one of its module.
            for (const auto function : in_.swift_module(name, context).targets) {
                if (stands_beside(function, found)) {
                    found.push_back(function);
                }
            }
        }
    }
    const auto side = found.size() == o.targets.size() ? std::nullopt : of_class(ref);
    if (side) {
        const auto added = found.begin() + static_cast<std::ptrdiff_t>(o.targets.size());
        const auto [begin, end] = std::ranges::remove_if(added, found.end(), [&](SymRef t) {
            return in_.rec(t.file).is_static(t.def) != *side;
        });
        found.erase(begin, end);
    }
    if (found.size() == o.targets.size()) {
        return;
    }
    const bool in_doubt = o.in_doubt;
    o = Outcome::of(std::move(found), graph::Provenance::resolved);
    if (in_doubt) {
        o.demote();
    }
}

} // namespace ulsp::analysis::resolve
