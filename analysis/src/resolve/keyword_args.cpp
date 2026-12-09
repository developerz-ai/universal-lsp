#include "keyword_args.hpp"

#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {
// Lookup is a friend of keyword_argument: the keyword-argument chain needs
// the same private resolution state as the bare-name chain without duplicating
// it here.
std::optional<Outcome> keyword_argument(Lookup& lookup, std::uint32_t ref, std::string_view text) {
    const auto& refs = lookup.facts_.refs;
    if (refs.context[ref] != extract::RefContext::read) {
        return {};
    }
    const auto* call = refs.keyword_owner(ref);
    if (call == nullptr) {
        return {};
    }
    if (*call == extract::kNone) {
        return Outcome{};
    }
    lookup.consult(text); // eligibility can change without editing the callable's name
    const auto target = lookup.resolve(*call);
    std::vector<SymRef> params;
    for (const auto t : target.targets) {
        if (t.file >= lookup.ws_.records.size()) {
            continue;
        }
        auto [it, inserted] = lookup.keyword_params_.try_emplace(t.file);
        if (inserted) {
            const auto& there = lookup.ws_.records[t.file].surface();
            const auto& defs = there.defs;
            for (const auto p : defs.keyword_parameters) {
                it->second[{defs.parent[p], std::string(there.str(defs.name[p]))}].push_back(
                    {t.file, p});
            }
        }
        const auto found = it->second.find({t.def, std::string(text)});
        if (found != it->second.end()) {
            params.insert(params.end(), found->second.begin(), found->second.end());
        }
    }
    using graph::Provenance;
    const auto provenance = target.certain() && target.provenance == Provenance::resolved
                                ? Provenance::resolved
                                : Provenance::heuristic;
    return Outcome::of(std::move(params), provenance);
}

} // namespace ulsp::analysis::resolve
