#include "analysis/resolve/resolver.hpp"
#include "lookup.hpp"

#include <algorithm>
#include <array>

namespace ulsp::analysis::resolve {
using extract::DefKind;
using extract::RefContext;
using extract::Visibility;

std::optional<SymRef> Lookup::csharp_record_property(SymRef candidate, int depth) {
    const auto& facts = rec(candidate.file).surface();
    const auto owner = facts.defs.parent[candidate.def];
    if (owner == extract::kNone) {
        return candidate;
    }
    const auto name = facts.str(facts.defs.name[candidate.def]);
    Lookup there(ws_, candidate.file, facts, consulted_, stems_);
    for (const auto ref : rec(candidate.file).bases.find(owner)) {
        const auto base = there.proven_base(ref);
        if (!base || *base == SymRef{candidate.file, owner}) {
            return std::nullopt;
        }
        if (rec(base->file).surface().defs.kind[base->def] == DefKind::interface) {
            continue;
        }
        auto inherited = find_member(*base, name, RefContext::read, depth + 1);
        if (!inherited) {
            return std::nullopt;
        }
        std::erase_if(*inherited, [&](SymRef member) {
            const auto& record = rec(member.file);
            const auto& defs = record.surface().defs;
            return defs.visibility[member.def] == Visibility::private_ ||
                   record.is_static(member.def);
        });
        if (inherited->size() == 1) {
            const auto member = inherited->front();
            const auto& base_facts = rec(member.file).surface();
            // C# fields and properties both use DefKind::field.
            if (base_facts.defs.kind[member.def] != DefKind::field ||
                (base_facts.defs.modifiers[member.def] &
                 (extract::kCsharpRecordPropertyCandidate | extract::kCsharpProperty)) == 0) {
                return std::nullopt;
            }
            const auto left = facts.str(facts.defs.type[candidate.def]);
            const auto right = base_facts.str(base_facts.defs.type[member.def]);
            if (left.empty() || right.empty()) {
                return std::nullopt;
            }
            static constexpr std::array builtins{
                std::string_view{"bool"},    std::string_view{"byte"},
                std::string_view{"sbyte"},   std::string_view{"short"},
                std::string_view{"ushort"},  std::string_view{"int"},
                std::string_view{"uint"},    std::string_view{"long"},
                std::string_view{"ulong"},   std::string_view{"char"},
                std::string_view{"float"},   std::string_view{"double"},
                std::string_view{"decimal"}, std::string_view{"string"},
                std::string_view{"object"}};
            if (std::ranges::find(builtins, left) != builtins.end() && left == right) {
                return (base_facts.defs.modifiers[member.def] & extract::modifier::abstract_) != 0
                           ? candidate
                           : member;
            }
            Lookup base_lookup(ws_, member.file, base_facts, consulted_, stems_);
            auto left_provenance = graph::Provenance::resolved;
            auto right_provenance = graph::Provenance::resolved;
            const auto left_type = there.type_named(left, owner, left_provenance);
            const auto right_type =
                base_lookup.type_named(right, base_facts.defs.parent[member.def], right_provenance);
            if (left_type && left_type == right_type &&
                left_provenance == graph::Provenance::resolved &&
                right_provenance == graph::Provenance::resolved) {
                return (base_facts.defs.modifiers[member.def] & extract::modifier::abstract_) != 0
                           ? candidate
                           : member;
            }
            return std::nullopt;
        }
        if (!inherited->empty()) {
            return std::nullopt;
        }
    }
    return candidate;
}

bool Resolver::owns_csharp_record_property(SymRef candidate) {
    if (!live(candidate.file)) {
        throw core::InvariantError("resolve::Resolver::owns_csharp_record_property",
                                   "candidate file is not live", "use a live definition");
    }
    const auto& facts = ws_->records[candidate.file].surface();
    if (candidate.def >= facts.defs.size()) {
        throw core::InvariantError("resolve::Resolver::owns_csharp_record_property",
                                   "candidate definition is out of range", "use a live definition");
    }
    if ((facts.defs.modifiers[candidate.def] & extract::kCsharpRecordPropertyCandidate) == 0) {
        return true;
    }
    FlatSet<Sid> consulted;
    std::vector<std::string> stems;
    Lookup lookup(*ws_, candidate.file, facts, consulted, stems);
    const auto owner = lookup.csharp_record_property(candidate);
    return !owner || *owner == candidate;
}

} // namespace ulsp::analysis::resolve
