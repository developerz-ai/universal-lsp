// A Kotlin extension called on a value whose class is not here, `"a".toUrl()`, `file.hash()`.
// The class may have a member of the name, which comes before any extension (`File.delete()`), and
// a library an extension of it. So one is certain only on a value of the language's own types,
// whose members are known: its receiver is what the value's type is called, no nearer scope shows
// another, and it takes no argument as the call passes none. One that takes arguments may stand
// beside `String.startsWith()` for other ones.
#include "kotlin_lookup.hpp"
#include "lookup.hpp"
#include "overloads.hpp"
#include "wrappers.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <utility>

namespace ulsp::analysis::resolve {
namespace {

using extract::kNone;
using extract::RefContext;
using graph::Provenance;
namespace modifier = extract::modifier;

std::string_view last_name(std::string_view path) {
    return path.substr(path.rfind('.') + 1); // npos + 1 is 0
}

/// Every file sees these without an import.
bool by_default(std::string_view package) {
    constexpr std::array names{
        std::string_view{"kotlin"},
        std::string_view{"kotlin.annotation"},
        std::string_view{"kotlin.collections"},
        std::string_view{"kotlin.comparisons"},
        std::string_view{"kotlin.io"},
        std::string_view{"kotlin.ranges"},
        std::string_view{"kotlin.sequences"},
        std::string_view{"kotlin.text"},
        std::string_view{"kotlin.jvm"},
        std::string_view{"java.lang"},
    };
    return std::ranges::find(names, package) != names.end();
}

/// A value of some built_in() type has a member of the name that takes nothing: Kotlin's, and
/// what it shows of the JVM's `String`.
bool built_in_member(std::string_view name) {
    constexpr std::array names{
        std::string_view{"toString"},
        std::string_view{"hashCode"},
        std::string_view{"length"},
        std::string_view{"inc"},
        std::string_view{"dec"},
        std::string_view{"unaryPlus"},
        std::string_view{"unaryMinus"},
        std::string_view{"inv"},
        std::string_view{"not"},
        std::string_view{"toByte"},
        std::string_view{"toShort"},
        std::string_view{"toInt"},
        std::string_view{"toLong"},
        std::string_view{"toFloat"},
        std::string_view{"toDouble"},
        std::string_view{"toChar"},
        std::string_view{"chars"},
        std::string_view{"codePoints"},
        std::string_view{"strip"},
        std::string_view{"stripLeading"},
        std::string_view{"stripTrailing"},
        std::string_view{"stripIndent"},
        std::string_view{"translateEscapes"},
        std::string_view{"describeConstable"},
    };
    return std::ranges::find(names, name) != names.end();
}

} // namespace

bool KotlinLookup::built_in(FileId file, std::string_view type) {
    constexpr std::string_view own = "kotlin.";
    const auto* rules = in_.self_.type_rules;
    const auto name = last_name(type);
    const auto from = imported_as(file, type);
    return rules != nullptr &&
           std::ranges::find(rules->primitives, name) != rules->primitives.end() &&
           (from.empty() || (from.starts_with(own) && from.substr(own.size()) == name));
}

bool KotlinLookup::may_have_other(const Receiver& on, SymRef extension, std::string_view name) {
    if (on.cls) {
        return !hierarchy(*on.cls).elsewhere.empty();
    }
    const auto written_on = in_.rec(extension.file).surface().receiver_of(extension.def);
    const bool any = written_on.empty() || last_name(written_on) == "Any";
    return !built_in(on.type.file, on.type.type) ||
           (!any && !built_in(extension.file, written_on)) || built_in_member(name) ||
           !Overloads(in_).takes_nothing(extension);
}

std::string_view KotlinLookup::imported_as(FileId file, std::string_view type) {
    const auto& record = in_.rec(file);
    auto end = type.find('.');
    const auto first = type.substr(0, end);
    if (const auto name = in_.ws_.strings.find(first)) {
        for (const auto i : record.imports_by_name.find(*name)) {
            if (record.surface().imports.bound_count[i] != 0) {
                return record.surface().str(record.surface().imports.spec[i]);
            }
        }
    }
    const auto package = [&](std::size_t at) {
        return at < type.size() && std::islower(static_cast<unsigned char>(type[at])) != 0;
    };
    if (end == std::string_view::npos || !package(0)) {
        return {};
    }
    while (end != std::string_view::npos && package(end + 1)) {
        end = type.find('.', end + 1);
    }
    return end == std::string_view::npos ? type : type.substr(0, type.find('.', end + 1));
}

bool KotlinLookup::may_be_one(const TypeIn& type, SymRef extension) {
    const auto spelled = in_.rec(extension.file).surface().receiver_of(extension.def);
    const auto ours = imported_as(type.file, type.type);
    const auto theirs = imported_as(extension.file, spelled);
    if (ours.empty() || theirs.empty()) {
        const auto& other = in_.rec(ours.empty() ? type.file : extension.file);
        const auto spec = ours.empty() ? theirs : ours;
        if (spec.empty()) {
            return true;
        }
        // `import okio.Path` in one file, and `Path` of `java.nio.file.*` in the other.
        const auto package = spec.substr(0, std::min(spec.rfind('.'), spec.size()));
        const auto sid = in_.ws_.strings.find(package);
        return by_default(package) || package == other.surface().package ||
               (sid && std::ranges::binary_search(other.star_packages, *sid));
    }
    return ours == theirs;
}

KotlinLookup::Around KotlinLookup::around(std::uint32_t enclosing) {
    Around out;
    const auto add = [&](const Receiver& on) {
        if (on.kind == Receiver::Kind::none) {
            return;
        }
        if (!on.cls) {
            out.open |= on.kind == Receiver::Kind::unknown || !built_in(on.type.file, on.type.type);
            return;
        }
        const auto& all = hierarchy(*on.cls);
        out.open |= !all.elsewhere.empty();
        out.classes.insert(out.classes.end(), all.classes.begin(), all.classes.end());
    };
    int asked = 0;
    for (auto block = in_.at_ == kNone ? kNone : block_at(in_.at_); block != kNone;
         block = parents_[block]) {
        if (++asked == kMostBlocks) {
            out.open = true;
            break;
        }
        add(receiver(block));
    }
    const auto& defs = in_.facts_.defs;
    for (auto p = enclosing; p != kNone; p = defs.parent[p]) {
        if (extract::owns_members(defs.kind[p])) {
            add({.kind = Receiver::Kind::type, .type = {}, .cls = SymRef{in_.file_, p}});
        } else if ((defs.modifiers[p] & modifier::receiver) != 0) {
            add(receiver_of(p));
        }
    }
    return out;
}

std::optional<KotlinLookup::Shown> KotlinLookup::shown(SymRef extension, std::string_view name,
                                                       const Around& around) {
    const auto& self = in_.self_;
    const auto& there = in_.rec(extension.file);
    const auto& defs = there.surface().defs;
    if (const auto owner = defs.parent[extension.def]; owner != kNone) {
        if (std::ranges::find(around.classes, SymRef{extension.file, owner}) !=
            around.classes.end()) {
            return Shown::inside;
        }
    }
    for (const auto i : self.imports_by_name.find(in_.consult(name))) {
        ++in_.ws_.candidates_examined;
        if (in_.facts_.imports.bound_count[i] != 0 &&
            there.declares_import(in_.facts_.str(in_.facts_.imports.spec[i]), extension.def)) {
            return Shown::imported;
        }
    }
    if (defs.parent[extension.def] == kNone) {
        if (extension.file == in_.file_ || there.package == self.package) {
            return Shown::package;
        }
        return std::ranges::binary_search(self.star_packages, there.package)
                   ? std::optional(Shown::star)
                   : std::nullopt;
    }
    for (const auto i : self.wildcard_imports) { // `import shop.Url.Companion.*`
        ++in_.ws_.candidates_examined;
        const auto& owner = self.imports[i].original;
        if (!owner.empty() &&
            there.declares_import(owner + "." + std::string(name), extension.def)) {
            return Shown::star;
        }
    }
    return std::nullopt;
}

Outcome KotlinLookup::on_value(const TypeHint& hint, std::string_view name, RefContext context,
                               std::uint32_t enclosing) {
    auto& ws = in_.ws_;
    const auto* extensions = ws.names.extensions(in_.self_.family, in_.consult(name), ws.records);
    if (extensions == nullptr) {
        return {};
    }
    std::vector<SymRef> all = extensions->any;
    for (const auto& [receiver, bucket] : extensions->by_receiver) {
        if (all.size() + bucket.size() > std::size_t{4} * kCandidateCap) {
            return {}; // bounded work, whatever half of a repository calls its extensions
        }
        all.insert(all.end(), bucket.begin(), bucket.end());
    }
    const auto on = value(hint, enclosing);
    if (on.kind == Receiver::Kind::none) {
        return {};
    }
    const auto near = around(enclosing);
    // `import lib.toUrl`: that one, before what no import names.
    const auto& imports = in_.facts_.imports;
    const auto named = in_.self_.imports_by_name.find(in_.consult(name));
    const bool elsewhere = std::ranges::any_of(named, [&](std::uint32_t i) {
        return imports.bound_count[i] != 0 && std::ranges::none_of(all, [&](SymRef e) {
                   return in_.rec(e.file).declares_import(in_.facts_.str(imports.spec[i]), e.def);
               });
    });

    struct Fit {
        SymRef ref;
        Shown by = Shown::star;
        bool exact = false;
    };

    std::vector<Fit> found;
    bool hidden = false; // one that an object around the call may show
    const bool closed = on.cls && hierarchy(*on.cls).elsewhere.empty();
    for (const auto e : all) {
        ++ws.candidates_examined;
        const auto& there = in_.rec(e.file);
        if (there.language != "kotlin" ||
            !accepts(context, there.surface().defs.kind[e.def], in_.reading_) ||
            !kotlin_sees(ws, in_.file_, e) || Overloads(in_).takes(e) == Tri::no) {
            continue;
        }
        const auto receiver = there.surface().receiver_of(e.def);
        const bool any = receiver.empty() || last_name(receiver) == "Any";
        const bool exact = !any && fits(on, e);
        if (!any && !exact &&
            (closed ||
             (!on.cls && built_in(on.type.file, on.type.type) && built_in(e.file, receiver)))) {
            continue; // `fun Int.pad()` on a String
        }
        if (const auto by = shown(e, name, near)) {
            found.push_back({.ref = e, .by = *by, .exact = exact});
        } else {
            hidden |= near.open && there.surface().defs.parent[e.def] != kNone;
        }
    }
    if (found.empty()) {
        return {};
    }
    const auto nearest = std::ranges::min(found, {}, &Fit::by).by;
    if (elsewhere && nearest > Shown::imported) {
        return {};
    }
    const auto meant = [&](const Fit& f) { return f.exact && f.by == nearest; };
    if (std::ranges::count_if(found, meant) == 1) {
        const auto& one = *std::ranges::find_if(found, meant);
        const bool alone = nearest <= Shown::imported || !near.open;
        const auto& defs = in_.rec(one.ref.file).surface().defs;
        const bool narrowed = (defs.modifiers[one.ref.def] & modifier::narrowed) != 0;
        // Not to be seen from there, and then the library's own is meant.
        const bool kept = nearest > Shown::imported && kept_in_module(ws, in_.file_, one.ref);
        const bool sure = alone && !elsewhere && !hidden && !narrowed && !kept && !on.cls &&
                          !may_have_other(on, one.ref, name);
        return Outcome::of({one.ref}, sure ? Provenance::resolved : Provenance::name_unique);
    }
    if (found.size() == 1 && nearest == Shown::imported && !elsewhere && !hidden &&
        !has_member(name, context)) {
        return Outcome::of({found.front().ref}, Provenance::name_unique);
    }
    if (on.kind != Receiver::Kind::type) {
        return {}; // any member of the name may be meant as well
    }
    std::vector<SymRef> targets;
    targets.reserve(found.size());
    for (const auto& f : found) {
        targets.push_back(f.ref);
    }
    auto o = Outcome::of(std::move(targets), Provenance::heuristic);
    o.demote();
    return o;
}

Outcome KotlinLookup::of_lambdas(std::string_view name, RefContext context,
                                 std::uint32_t enclosing) {
    if (in_.at_ == kNone || parents_.empty()) {
        return {};
    }
    int asked = 0;
    bool unknown = false; // one nearer than that may have it
    for (auto block = block_at(in_.at_); block != kNone && asked < kMostBlocks;
         block = parents_[block], ++asked) {
        const auto on = receiver(block);
        if (!on.cls) {
            unknown = unknown || (on.kind == Receiver::Kind::unknown && !on.library);
            continue;
        }
        Lookup there(in_.ws_, on.type.file, in_.rec(on.type.file).surface(), in_.consulted_,
                     in_.stems_);
        there.at_ = on.type.at;
        there.call_ = in_.call_;
        auto o = Outcome::of(there.member_of(*on.cls, name, context, 0), Provenance::resolved);
        // An extension of the name may be the one that takes these arguments, as in `box.put(1)`.
        if (auto all = o.targets;
            o.certain() && there.kotlin_extensions(on.type.type, on.type.enclosing, name, &all)) {
            o = Outcome::of(std::move(all), Provenance::resolved);
        }
        if (o.kind != Outcome::Kind::none && !Overloads(in_).refuses(o)) {
            if (!on.sure || unknown) {
                o.demote();
            }
            return o;
        }
    }
    return unknown ? of_any_object(name, context, enclosing) : Outcome{};
}

Outcome KotlinLookup::of_any_object(std::string_view name, RefContext context,
                                    std::uint32_t enclosing) {
    const auto sid = in_.consult(name);
    if (in_.facts_.binding_at(in_.bindings_around(sid, enclosing), enclosing, in_.at_).visible) {
        return {}; // a local
    }
    const auto members = in_.global(sid, context, true, false, enclosing);
    if (!members.found()) {
        return {};
    }
    const auto around = in_.by_name(name, context, enclosing);
    auto all = around.found() ? around.targets : std::vector<SymRef>{};
    for (const auto member : members.targets) {
        if (std::ranges::find(all, member) == all.end()) {
            all.push_back(member);
        }
    }
    if (around.found() && all.size() == around.targets.size()) {
        return {};
    }
    auto o = Outcome::of(std::move(all), Provenance::heuristic);
    o.demote();
    return o;
}

Outcome KotlinLookup::of_own_companion(std::string_view name, RefContext context,
                                       std::uint32_t enclosing) {
    const auto& defs = in_.facts_.defs;
    for (auto scope = enclosing; scope != kNone; scope = defs.parent[scope]) {
        if (!extract::names_type(defs.kind[scope])) {
            continue;
        }
        // What of the class is its companion's is not kept: one of an instance is among them.
        if (auto found = in_.member_of({in_.file_, scope}, name, context, 0); !found.empty()) {
            return Outcome::of(std::move(found), Provenance::resolved);
        }
    }
    return {};
}

Outcome KotlinLookup::on_companion(std::string_view type, std::string_view name, RefContext context,
                                   std::uint32_t enclosing) {
    constexpr std::string_view kCompanion = ".Companion";
    if (type == kCompanion.substr(1)) {
        if (auto o = of_own_companion(name, context, enclosing); o.found()) {
            return o;
        }
    }
    const auto* extensions =
        in_.ws_.names.extensions(in_.self_.family, in_.consult(name), in_.ws_.records);
    const auto companion = in_.ws_.strings.find(kCompanion.substr(1));
    if (extensions == nullptr || !companion) {
        return {};
    }
    const auto bucket = extensions->by_receiver.find(*companion);
    if (bucket == extensions->by_receiver.end() || bucket->second.size() > kCandidateCap) {
        return {};
    }
    if (in_.variable_named(type, enclosing) ||
        in_.facts_.binding_at(in_.bindings_around(in_.consult(type), enclosing), enclosing, in_.at_)
            .row) {
        return {}; // a value of the name
    }
    const auto cls =
        of_type({.type = type, .file = in_.file_, .enclosing = enclosing, .at = in_.at_}).cls;
    const auto extension = [&](SymRef m) { // `Url.Companion.of` is found as a member's name is
        return (in_.rec(m.file).surface().defs.modifiers[m.def] & modifier::receiver) != 0;
    };
    if (!cls || !std::ranges::all_of(in_.member_of(*cls, name, context, 0), extension)) {
        return {};
    }
    const auto near = around(enclosing);
    std::vector<SymRef> found;
    for (const auto e : bucket->second) {
        ++in_.ws_.candidates_examined;
        const auto& facts = in_.rec(e.file).surface();
        const auto spelled = facts.receiver_of(e.def);
        if (!spelled.ends_with(kCompanion) || !accepts(context, facts.defs.kind[e.def]) ||
            !kotlin_sees(in_.ws_, in_.file_, e) || Overloads(in_).takes(e) == Tri::no ||
            !shown(e, name, near)) {
            continue;
        }
        const auto of = of_type({.type = spelled.substr(0, spelled.size() - kCompanion.size()),
                                 .file = e.file,
                                 .enclosing = facts.defs.parent[e.def]});
        if (of.cls == *cls) {
            found.push_back(e);
        }
    }
    return Outcome::of(std::move(found), Provenance::resolved);
}

bool KotlinLookup::has_member(std::string_view name, RefContext context) {
    return std::ranges::any_of(in_.ws_.names.by_name(in_.consult(name)), [&](const NameEntry& e) {
        ++in_.ws_.candidates_examined;
        const auto& there = in_.rec(e.ref.file).surface();
        return e.family == in_.self_.family && accepts(context, e.kind) &&
               extract::is_member(there, e.ref.def) &&
               (there.defs.modifiers[e.ref.def] & modifier::receiver) == 0;
    });
}

KotlinLookup::Receiver KotlinLookup::value(const TypeHint& hint, std::uint32_t enclosing) {
    if (hint.via == extract::TypeVia::none || hint.text == extract::kUndecided) {
        return {.kind = Receiver::Kind::unknown};
    }
    const TypeIn here{.type = {}, .file = in_.file_, .enclosing = enclosing, .at = in_.at_};
    auto* const call = std::exchange(in_.call_, nullptr); // `a.f(1).g()`: 1 is not given to `g`
    const auto type = hint.via == extract::TypeVia::type
                          ? std::optional(Wrappers::read(hint.text, here))
                          : in_.follow(hint.text, here, hint.via == extract::TypeVia::call_result);
    in_.call_ = call;
    if (!type) {
        return {.kind = Receiver::Kind::unknown};
    }
    return type->itself ? Receiver{} : of_type(*type);
}

} // namespace ulsp::analysis::resolve
