#include "base_order.hpp"

#include "asked.hpp"
#include "overloads.hpp"

#include <algorithm>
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
    if (o.language == "java") {
        return o.base(row).mixin != Mixin::included;
    }
    if (o.language == "swift") { // the superclass is written first
        return o.surface().defs.kind[owner_.def] == DefKind::class_ &&
               row == o.bases.find(owner_.def).front();
    }
    return true;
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

void BaseOrder::add(SymRef cls, int depth, FlatSet<std::uint64_t>& seen, Line& out) const {
    const auto& o = in_.rec(cls.file);
    Lookup there(in_.ws_, cls.file, o.surface(), in_.consulted_, in_.stems_);
    for (const auto row : o.bases.find(cls.def)) {
        const auto base = there.proven_base(row);
        if (!base || depth >= kDeepestBase) {
            out.open = true;
        } else if (seen.insert(std::uint64_t{base->file} << 32U | base->def).second) {
            in_.ws_.candidates_examined.step(); // a class asked
            add(*base, depth + 1, seen, out);
            out.classes.push_back(*base);
        }
    }
}

BaseOrder::Line BaseOrder::line() const {
    // `class A extends B with C`: A, then what C is built on, then what B is, each class where it
    // comes last. So the other way round each comes first, below all that are built on it.
    Line out;
    FlatSet<std::uint64_t> seen{std::uint64_t{owner_.file} << 32U | owner_.def};
    add(owner_, 0, seen, out);
    std::ranges::reverse(out.classes);
    return out;
}

std::optional<std::vector<SymRef>> BaseOrder::linear(std::string_view name, RefContext context,
                                                     bool static_only,
                                                     std::vector<SymRef> refused) const {
    const Overloads overloads(in_);
    const auto& o = in_.rec(owner_.file);
    const auto [classes, open] = line();
    std::vector<SymRef> asked_for;
    for (const auto cls : classes) {
        auto members = in_.direct_members(cls, name, context, static_only);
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
            return overloads.above(refused, std::move(members));
        }
        if (asked_for.empty()) {
            asked_for = std::move(members);
        }
    }
    if (!asked_for.empty()) {
        return overloads.above(refused, std::move(asked_for));
    }
    if (open) {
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
