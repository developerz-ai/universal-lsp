// Elixir: a function answers for a `@callback` of a behaviour its module names (`@behaviour
// Port`), and one of a `defimpl` for the protocol's function. Which one, its name and how many
// arguments it takes say: `step/1` is another function than `step/2`.
#include "overrides.hpp"

#include <algorithm>
#include <charconv>
#include <optional>
#include <string_view>
#include <system_error>
#include <utility>

namespace ulsp::analysis::resolve {

using extract::DefKind;
using extract::kNone;
using extract::Visibility;
using graph::Provenance;
namespace modifier = extract::modifier;

namespace {

/// `1-2` (FileFacts::arguments_of); nullopt when the file does not say it plainly.
std::optional<std::pair<unsigned, unsigned>> range(std::string_view text) {
    std::pair<unsigned, unsigned> out;
    const char* const end = text.data() + text.size();
    const auto least = std::from_chars(text.data(), end, out.first);
    if (least.ec != std::errc{} || least.ptr == end || *least.ptr != '-') {
        return std::nullopt;
    }
    const auto most = std::from_chars(least.ptr + 1, end, out.second);
    return most.ec == std::errc{} ? std::optional(out) : std::nullopt;
}

} // namespace

Tri Overrides::takes_as_many(std::uint32_t own, SymRef asked) const {
    const auto mine = range(facts_.arguments_of(own));
    const auto its = range(rec(asked.file).surface().arguments_of(asked.def));
    if (!mine || !its) {
        return Tri::maybe;
    }
    // `def step(x, by \\ 1)` is `step/1` and `step/2`.
    return mine->first <= its->second && its->first <= mine->second ? Tri::yes : Tri::no;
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
