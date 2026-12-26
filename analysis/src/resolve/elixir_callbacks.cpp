// Elixir: a function answers for a `@callback` of a behaviour its module names (`@behaviour
// Port`), and one of a `defimpl` for the protocol's function. Which one, its name and how many
// arguments it takes say: `step/1` is another function than `step/2`.
#include "overrides.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;
using extract::Visibility;
using graph::Provenance;
namespace modifier = extract::modifier;

Tri Overrides::takes_as_many(std::uint32_t own, SymRef asked) const {
    const auto mine = extract::takes_of(facts_, own);
    const auto its = extract::takes_of(rec(asked.file).surface(), asked.def);
    if (!mine || !its) {
        return Tri::maybe;
    }
    // `def step(x, by \\ 1)` is `step/1` and `step/2`.
    return mine->least <= its->most && its->least <= mine->most ? Tri::yes : Tri::no;
}

const std::vector<SymRef>& Overrides::used(std::uint32_t module) {
    const auto [known, fresh] = used_.try_emplace(module);
    auto& out = known->second;
    if (!fresh) {
        return out;
    }
    const auto& imports = facts_.imports;
    for (std::uint32_t row = 0; row < imports.size(); ++row) {
        ws_.candidates_examined.step();
        const auto at = imports.range[row].bytes.begin;
        // `alias Port` binds a name; `import Port` and `require Port` are not told from `use`.
        if (imports.bound_count[row] != 0 || extract::definition_at(facts_, at) != module) {
            continue;
        }
        lookup_.at_ = at;
        const auto o = lookup_.types_named(facts_.str(imports.spec[row]), module);
        out.insert(out.end(), o.targets.begin(), o.targets.end());
    }
    lookup_.at_ = kNone;
    return out;
}

void Overrides::elixir(std::uint32_t def) {
    const auto& defs = facts_.defs;
    if (defs.kind[def] != DefKind::function || defs.visibility[def] == Visibility::private_ ||
        (defs.modifiers[def] & modifier::abstract_) != 0) {
        return;
    }
    const auto name = self_.def_name[def];
    lookup_.consulted_.insert(name);
    if (ws_.names.by_name(name).size() < 2) {
        return; // nothing else is called that
    }
    const auto among = [&](SymRef module, bool sure) {
        const auto& there = rec(module.file).surface().defs;
        const bool protocol = there.kind[module.def] == DefKind::interface;
        for (const auto row : members(module, name)) {
            const SymRef asked{module.file, row};
            const bool asks = protocol || (there.modifiers[row] & modifier::abstract_) != 0;
            const auto alike =
                asks && there.kind[row] == DefKind::function ? takes_as_many(def, asked) : Tri::no;
            if (alike != Tri::no) {
                edge(def, asked, sure && alike == Tri::yes);
            }
        }
    };
    if (const auto protocol = facts_.receiver_of(def); !protocol.empty()) {
        lookup_.at_ = defs.range[def].bytes.begin;
        const auto o = lookup_.types_named(protocol, defs.parent[def]);
        lookup_.at_ = kNone;
        for (const auto to : o.targets) {
            among(to, o.certain() && o.provenance == Provenance::resolved);
        }
        return;
    }
    const auto module = defs.parent[def];
    if (module == kNone || defs.kind[module] != DefKind::module) {
        return;
    }
    const auto& named = bases({file_, module}).classes;
    for (const auto behaviour : named) {
        among(behaviour, true);
    }
    for (const auto each : used(module)) {
        if (std::ranges::find(named, each) == named.end()) {
            among(each, false);
        }
    }
}

} // namespace ulsp::analysis::resolve
