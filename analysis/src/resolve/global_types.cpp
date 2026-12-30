#include "global_types.hpp"

#include "analysis/extract/type_hints.hpp"
#include "analysis/extract/vocabulary.hpp"
#include "analysis/resolve/types.hpp"
#include "closed_sets.hpp"

#include <algorithm>
#include <utility>
#include <vector>

namespace ulsp::analysis::resolve {

using extract::RefContext;
using extract::UnseenNames;
using graph::Provenance;

GlobalTypes::Part GlobalTypes::part(SymRef type) const {
    if (type.def == extract::kNone) {
        return Part::no;
    }
    const auto& there = lookup_.rec(type.file);
    const auto& defs = there.surface().defs;
    if (there.unseen_names != UnseenNames::es_module || defs.parent[type.def] != extract::kNone ||
        !extract::names_type(defs.kind[type.def])) {
        return Part::no;
    }
    return defs.visibility[type.def] == extract::Visibility::global ? Part::of_all
           : there.script                                           ? Part::of_script
                                                                    : Part::no;
}

bool GlobalTypes::window(std::string_view name, std::uint32_t enclosing) {
    if (name != "window" || lookup_.self_.unseen_names != UnseenNames::es_module) {
        return false;
    }
    const auto declared = lookup_.by_name(name, RefContext::read, enclosing).kind;
    return declared == Outcome::Kind::none || declared == Outcome::Kind::parked;
}

Outcome GlobalTypes::member(const TypeIn& in, std::string_view name, RefContext context) {
    const bool of_window = in.type == kOfWindow;
    if (lookup_.self_.unseen_names != UnseenNames::es_module || (in.itself && !of_window)) {
        return {};
    }
    const auto type =
        of_window ? kOfWindow.substr(kOfWindow.find(':') + 1) : extract::untagged(in.type);
    const auto entries = lookup_.ws_.names.by_name(lookup_.consult(type));
    if (entries.empty() || entries.size() > std::size_t{4} * kCandidateCap) {
        return {}; // most types that no file here declares, and names of anything
    }
    if (!of_window) {
        const auto named = lookup_.types_named(in.type, in.enclosing);
        if (!named.found() ||
            std::ranges::any_of(named.targets, [&](SymRef t) { return part(t) == Part::no; })) {
            return {};
        }
    }
    std::vector<SymRef> found;
    std::vector<SymRef> having;
    for (const auto& entry : entries) {
        ++lookup_.ws_.candidates_examined;
        if (part(entry.ref) == Part::no) {
            continue;
        }
        const auto here = lookup_.member_of(entry.ref, name, context, 0);
        found.insert(found.end(), here.begin(), here.end());
        if (!here.empty()) {
            having.push_back(entry.ref);
        }
    }
    auto out = Outcome::of(std::move(found), Provenance::resolved);
    if (having.size() == 1 && part(having.front()) == Part::of_all) {
        ClosedSets(lookup_).of_members(out, having.front());
    } else {
        out.demote();
    }
    return out;
}

} // namespace ulsp::analysis::resolve
