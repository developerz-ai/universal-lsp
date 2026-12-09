#include "keyword_args.hpp"

#include "imports.hpp"
#include "paths.hpp"

#include <string>
#include <string_view>

namespace ulsp::analysis::resolve {
// Lookup is a friend of keyword_argument: the keyword-argument chain needs
// the same private resolution state as the bare-name chain without duplicating
// it here.
std::optional<Outcome> keyword_argument(Lookup& lookup, std::uint32_t ref, std::string_view text) {
    const auto& facts = lookup.self_.facts();
    if (ref >= facts.refs.keyword_label.size() || facts.refs.keyword_label[ref] == 0) {
        return {};
    }
    if (facts.refs.keyword_call[ref] == extract::kNone) {
        return Outcome{};
    }
    const auto call = facts.refs.keyword_call[ref];
    if (call >= facts.refs.size() || facts.refs.context[call] != extract::RefContext::call) {
        return Outcome{};
    }
    const auto target = lookup.resolve(call);
    std::vector<SymRef> params;
    for (const auto t : target.targets) {
        if (t.file >= lookup.ws_.records.size()) {
            continue;
        }
        auto [it, inserted] = lookup.keyword_params_.try_emplace(t.file);
        if (inserted) {
            const auto& there = lookup.ws_.records[t.file];
            const auto& defs = there.facts().defs;
            for (std::uint32_t p = 0; p < defs.size(); ++p) {
                if (defs.parent[p] != extract::kNone &&
                    defs.kind[p] == extract::DefKind::variable) {
                    it->second[{defs.parent[p], std::string(there.facts().str(defs.name[p]))}]
                        .push_back({t.file, p});
                }
            }
        }
        const auto found = it->second.find({t.def, std::string(text)});
        if (found != it->second.end()) {
            params.insert(params.end(), found->second.begin(), found->second.end());
        }
    }
    return Outcome::of(std::move(params), target.provenance);
}

} // namespace ulsp::analysis::resolve
