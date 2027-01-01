// Kotlin Multiplatform: `actual fun proxy()` of a platform is what a call of the common
// `expect fun proxy()` runs there, and so with a property and with the members of an
// `actual class`. Each answers for the `expect` one as a method does for that of its base.
#include "analysis/resolve/jvm_source_roots.hpp"
#include "kotlin_lookup.hpp"
#include "overrides.hpp"

#include <algorithm>
#include <vector>

namespace ulsp::analysis::resolve {
namespace {

namespace modifier = extract::modifier;

/// `expect` says both (plugins/kotlin/plugin.lua), `actual` the first; what is written in an
/// `expect class` says neither.
bool expected_itself(const extract::Defs& defs, std::uint32_t def) {
    constexpr auto kExpect = modifier::partial | modifier::abstract_;
    for (; def != extract::kNone; def = defs.parent[def]) {
        if ((defs.modifiers[def] & kExpect) == kExpect) {
            return true;
        }
    }
    return false;
}

} // namespace

void Overrides::expected(std::uint32_t def) {
    const auto& defs = facts_.defs;
    if ((defs.modifiers[def] & modifier::partial) == 0 || extract::names_type(defs.kind[def]) ||
        expected_itself(defs, def)) {
        return;
    }
    const auto qname = self_.def_qname[def];
    lookup_.consulted_.insert(qname);
    lookup_.consulted_.insert(self_.def_name[def]);
    const bool calls = extract::callable(defs.kind[def]);
    std::vector<SymRef> found;
    for (const auto& e : ws_.names.by_qname(qname)) {
        ws_.candidates_examined.step();
        const auto& there = rec(e.ref.file);
        const auto& its = there.surface().defs;
        if (e.family == self_.family && there.package == self_.package &&
            extract::callable(e.kind) == calls && !extract::names_type(e.kind) &&
            expected_itself(its, e.ref.def) && kotlin_sees(ws_, file_, e.ref)) {
            found.push_back(e.ref);
        }
    }
    ws_.jvm_roots(ws_.files.path(file_), self_.language)
        ->restrict(found, [&](SymRef ref) { return ws_.files.path(ref.file); }, false);
    std::ranges::sort(found, {}, [](SymRef ref) { return std::pair(ref.file, ref.def); });
    const auto duplicates = std::ranges::unique(found);
    found.erase(duplicates.begin(), duplicates.end());
    std::vector<SymRef> exact;
    std::vector<SymRef> maybe;
    for (const auto each : in_own_order(ws_, std::move(found))) {
        const auto alike = same({file_, def}, each);
        if (alike == Tri::yes) {
            exact.push_back(each);
        } else if (alike == Tri::maybe) {
            maybe.push_back(each);
        }
    }
    const auto& eligible = exact.empty() ? maybe : exact;
    if (eligible.size() > kCandidateCap) {
        ++ws_.records[file_].over_cap;
        return;
    }
    const bool sure = exact.size() == 1;
    const auto count = sure ? std::uint16_t{0} : static_cast<std::uint16_t>(eligible.size());
    for (const auto each : eligible) {
        edge(def, each, sure);
        out_.back().candidates = count;
    }
}

} // namespace ulsp::analysis::resolve
