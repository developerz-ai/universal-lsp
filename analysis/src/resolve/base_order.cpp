#include "base_order.hpp"

#include "asked.hpp"
#include "overloads.hpp"

#include <algorithm>
#include <cstddef>
#include <iterator>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::Mixin;
using extract::RefContext;

bool inherits_jvm(const FileRecord& derived, const FileRecord& declaring, std::uint32_t member) {
    const auto& defs = declaring.surface().defs;
    const auto owner = defs.parent[member];
    if (declaring.language == "java" && owner != extract::kNone &&
        defs.kind[owner] == DefKind::interface && defs.kind[member] == DefKind::method &&
        declaring.is_static(member)) {
        return false;
    }
    return defs.visibility[member] != extract::Visibility::private_ &&
           (!package_only(declaring, member) || derived.package == declaring.package);
}

bool supplies_property(const FileRecord& declaring, std::uint32_t member) {
    using extract::Visibility;
    const auto& defs = declaring.surface().defs;
    const auto visibility = defs.visibility[member];
    const auto owner = defs.parent[member];
    return (visibility == Visibility::public_ || visibility == Visibility::protected_ ||
            visibility == Visibility::internal) &&
           !declaring.is_static(member) &&
           (owner == extract::kNone || defs.kind[owner] != DefKind::interface);
}

bool guesses_past(std::string_view language) {
    return language == "java" || language == "kotlin" || language == "swift" ||
           language == "dart" || language == "php";
}

/// Whether an interface's member hides the one that it has from an interface above it, whichever of
/// the two a class names first. TypeScript takes the first, and Python, Scala and PHP have an
/// order.
static bool refines_interfaces(std::string_view language) {
    return language == "java" || language == "kotlin" || language == "csharp" ||
           language == "swift";
}

std::vector<BaseRow> BaseOrder::rows(For what) const {
    const auto& o = in_.rec(owner_.file);
    const auto written = o.bases.find(owner_.def);
    std::vector<BaseRow> out(written.begin(), written.end());
    if (o.language != "php" && o.language != "dart") {
        return out;
    }
    const auto mixed = [&](BaseRow row) { return o.base(row).mixin == Mixin::included; };
    if (o.language == "php") {
        // `class C implements I { use T; }`: what T defines, I only declares.
        Lookup there(in_.ws_, owner_.file, o.surface(), in_.consulted_, in_.stems_);
        std::ranges::stable_partition(out, [&](BaseRow row) {
            const auto base = there.proven_base(row);
            return base && in_.rec(base->file).surface().defs.kind[base->def] != DefKind::interface;
        });
        if (what == For::super) {
            std::erase_if(out, mixed);
        }
    }
    const auto rest = std::ranges::stable_partition(out, mixed);
    if (o.language == "dart") {
        std::ranges::reverse(out.begin(), rest.begin());
    }
    return out;
}

bool BaseOrder::hides(BaseRow row) const {
    const auto& o = in_.rec(owner_.file);
    if (o.language == "java" && o.base(row).mixin == Mixin::included) {
        return leads_past(row);
    }
    if (o.language == "swift" && (o.surface().defs.kind[owner_.def] != DefKind::class_ ||
                                  row != o.bases.find(owner_.def).front())) {
        return leads_past(row); // the superclass is written first
    }
    return true;
}

bool BaseOrder::may_be_here(SymRef cls, BaseRow row) const {
    const auto& of = in_.rec(cls.file);
    const auto base = of.base(row);
    if (in_.ws_.names.by_name(in_.consult(base.name)).empty()) {
        return false;
    }
    Lookup there(in_.ws_, cls.file, of.surface(), in_.consulted_, in_.stems_);
    there.at_ = base.begin;
    return base.receiver.empty() &&
           there.types_named(base.name, of.surface().defs.parent[cls.def]).found();
}

bool BaseOrder::leads_past(BaseRow row) const {
    Lookup there(in_.ws_, owner_.file, in_.rec(owner_.file).surface(), in_.consulted_, in_.stems_);
    const auto base = there.proven_base(row);
    if (!base) {
        return may_be_here(owner_, row);
    }
    return std::ranges::any_of(BaseOrder(in_, *base).line().gone, [&](const Line::Gone& gone) {
        return may_be_here(gone.of, gone.row);
    });
}

std::optional<std::vector<SymRef>> BaseOrder::most_derived(std::span<const BaseRow> later,
                                                           std::vector<SymRef> found,
                                                           const MembersOf& members_of) const {
    const auto& o = in_.rec(owner_.file);
    const auto name = in_.rec(found.front().file).def_name[found.front().def];
    if (!refines_interfaces(o.language) || later.empty() ||
        in_.ws_.names.by_name(name).size() <= found.size()) { // nothing else is called that
        return found;
    }
    const Overloads overloads(in_);
    Lookup there(in_.ws_, owner_.file, o.surface(), in_.consulted_, in_.stems_);
    for (const auto row : later) {
        const auto declared = overloads.class_of(found.front());
        if (!declared ||
            in_.rec(declared->file).surface().defs.kind[declared->def] != DefKind::interface) {
            return found; // a class's own goes before any interface's
        }
        const auto base = there.proven_base(row);
        if (!base && may_be_here(owner_, row)) {
            in_.ws_.behind = std::move(found);
            return std::nullopt;
        }
        if (!base || std::ranges::none_of(BaseOrder(in_, *base).line().classes,
                                          [&](const auto& cls) { return cls.is == *declared; })) {
            continue;
        }
        auto own = members_of(*base).value_or(std::vector<SymRef>{});
        if (o.unseen_names == extract::UnseenNames::package) {
            std::erase_if(own, [&](SymRef member) {
                return !inherits_jvm(o, in_.rec(member.file), member.def);
            });
        }
        if (!own.empty()) {
            found = std::move(own);
        }
    }
    return found;
}

bool BaseOrder::unwritten(const std::vector<SymRef>& members) const {
    return std::ranges::all_of(members, [&](SymRef member) {
        return (in_.rec(member.file).surface().defs.modifiers[member.def] &
                extract::modifier::abstract_) != 0;
    });
}

bool BaseOrder::asks(BaseRow row, const std::vector<SymRef>& members) const {
    const auto& o = in_.rec(owner_.file);
    return (o.language == "php" || o.language == "dart") && !members.empty() &&
           o.base(row).mixin == Mixin::included && unwritten(members);
}

BaseRef BaseOrder::named(const Line::Gone& gone) const {
    return in_.rec(gone.of.file).base(gone.row);
}

bool BaseOrder::add(SymRef cls, int depth, FlatMap<std::uint64_t, bool>& seen, Line& out) const {
    const auto& o = in_.rec(cls.file);
    Lookup there(in_.ws_, cls.file, o.surface(), in_.consulted_, in_.stems_);
    bool open = false;
    for (const auto row : o.bases.find(cls.def)) {
        const auto base = there.proven_base(row);
        if (!base || depth >= kDeepestBase) {
            open = true;
            const auto name = o.base(row).name; // one it has further up keeps that place
            if (std::ranges::none_of(out.gone,
                                     [&](const auto& g) { return named(g).name == name; })) {
                out.gone.push_back({.of = cls, .row = row, .front = out.classes.size()});
            }
            continue;
        }
        const auto key = std::uint64_t{base->file} << 32U | base->def;
        if (const auto [known, fresh] = seen.try_emplace(key, false); !fresh) {
            open = open || known->second;
            continue;
        }
        in_.ws_.candidates_examined.step(); // a class asked
        const bool above = add(*base, depth + 1, seen, out);
        seen[key] = above;
        open = open || above;
        out.classes.push_back({.is = *base, .open = above});
    }
    return open;
}

BaseOrder::Line BaseOrder::line() const {
    // `class A extends B with C`: A, then what C is built on, then what B is, each class where it
    // comes last. So the other way round each comes first, below all that are built on it.
    Line out;
    FlatMap<std::uint64_t, bool> seen;
    seen.emplace(std::uint64_t{owner_.file} << 32U | owner_.def, false);
    add(owner_, 0, seen, out);
    std::ranges::reverse(out.classes);
    return out;
}

Tri BaseOrder::built_on_library(std::string_view suffix) const {
    const auto [classes, gone] = line();
    if (std::ranges::any_of(gone, [&](const auto& g) { return named(g).name.ends_with(suffix); })) {
        return Tri::yes;
    }
    const auto in_parts = [&](SymRef cls) {
        return (in_.rec(cls.file).surface().defs.modifiers[cls.def] & extract::modifier::partial) !=
               0;
    };
    const bool more = !gone.empty() || in_parts(owner_) ||
                      std::ranges::any_of(classes, in_parts, &Line::Class::is);
    return more ? Tri::maybe : Tri::no;
}

bool BaseOrder::all_override(const std::vector<SymRef>& members) const {
    return std::ranges::all_of(members, [&](SymRef member) {
        return (in_.rec(member.file).surface().defs.modifiers[member.def] &
                extract::modifier::override_) != 0;
    });
}

// `class Row extends Till with Stash`: Scala lets a trait have a member that Till has too where it
// says `override`, so where both are built on a class that has it. A library's is built on nothing
// that is here, and out of its reach is what a class here was the first to have. Of the rest what
// `super` asks for counts alone, which is what such traits are for: `super.stop()` with an `Actor`
// above both. A bare use is taken for Till's own. In Spark that is right in each of 4,660, nearly
// all of them `test("..")` under a trait of scalatest that has no such method.
bool BaseOrder::hidden(const Line& line, std::size_t at, const std::vector<SymRef>& members,
                       std::string_view name, RefContext context, For what) const {
    const auto in_front = [&](const Line::Gone& gone) {
        return at + gone.front >= line.classes.size();
    };
    if (std::ranges::any_of(line.gone, [&](const auto& gone) {
            return in_front(gone) && may_be_here(gone.of, gone.row);
        })) {
        return true;
    }
    if (what != For::super || !line.classes[at].open || std::ranges::none_of(line.gone, in_front) ||
        !all_override(members)) {
        return false;
    }
    const auto further = BaseOrder(in_, line.classes[at].is).line();
    return std::ranges::all_of(further.classes, [&](const Line::Class& cls) {
        return all_override(in_.direct_members(cls.is, name, context, false));
    });
}

std::optional<std::vector<SymRef>> BaseOrder::linear(std::string_view name, RefContext context,
                                                     bool static_only, std::vector<SymRef> refused,
                                                     For what) const {
    const Overloads overloads(in_);
    const auto& o = in_.rec(owner_.file);
    const auto all = line();
    std::vector<SymRef> asked_for;
    for (std::size_t at = 0; at < all.classes.size(); ++at) {
        auto members = in_.direct_members(all.classes[at].is, name, context, static_only);
        std::erase_if(members, [&](SymRef member) {
            return !inherits_jvm(o, in_.rec(member.file), member.def);
        });
        if (in_.call_ != nullptr && context == RefContext::call) {
            auto others = overloads.set_aside(members);
            if (refused.empty()) {
                refused = std::move(others);
            }
        }
        if (members.empty()) {
            continue;
        }
        if (!unwritten(members)) {
            const bool doubt = hidden(all, at, members, name, context, what);
            auto found = overloads.above(refused, std::move(members));
            if (doubt) {
                in_.ws_.behind = std::move(found);
                return std::nullopt;
            }
            return found;
        }
        if (asked_for.empty()) {
            asked_for = std::move(members);
        }
    }
    if (!asked_for.empty()) {
        return overloads.above(refused, std::move(asked_for));
    }
    if (!all.gone.empty()) {
        auto own = overloads.past_library(std::move(refused));
        return own.empty() ? std::nullopt : std::optional(std::move(own));
    }
    return refused.empty() ? std::vector<SymRef>{}
                           : overloads.none_above(owner_, name, std::move(refused));
}

Outcome or_behind(Workspace& ws, Outcome o, std::string_view name) {
    auto members = std::exchange(ws.behind, {});
    if (members.empty() || o.found() || o.kind == Outcome::Kind::external) {
        return o; // `parked` too says no more than that nothing was found
    }
    const auto called = ws.strings.find(name);
    std::erase_if(members, [&](SymRef m) { // of a step on the way there
        return !called || ws.records[m.file].def_name[m.def] != *called;
    });
    if (members.empty()) {
        return o;
    }
    o = Outcome::of(std::move(members), graph::Provenance::resolved);
    o.demote();
    return o;
}

} // namespace ulsp::analysis::resolve
