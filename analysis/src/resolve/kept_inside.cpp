// What a module of ECMAScript keeps for itself beside names that it hands on.
#include "records.hpp"

#include <algorithm>

namespace ulsp::analysis::resolve {

std::vector<Sid> kept_inside(StringPool& strings, const FileRecord& r) {
    std::vector<Sid> out;
    if (!r.reexports || r.unseen_names != extract::UnseenNames::es_module) {
        return out;
    }
    const auto& facts = r.surface();
    const auto& im = facts.imports;
    FlatSet<Sid> shown;
    for (const auto name : facts.namespace_aliases->name) { // `export { open }`
        shown.insert(strings.intern(facts.str(name)));
    }
    const auto defaults = facts.declared_defaults();
    for (std::uint32_t d = 0; d < facts.defs.size(); ++d) {
        if ((facts.defs.modifiers[d] & extract::modifier::exported) != 0 &&
            facts.defs.parent[d] == extract::kNone && !std::ranges::binary_search(defaults, d)) {
            shown.insert(r.def_name[d]);
        }
    }
    FlatSet<Sid> handed_on;
    for (std::uint32_t i = 0; r.star_exports.empty() && i < im.size(); ++i) {
        for (std::uint32_t k = 0; exports_import(facts, i) && k < im.bound_count[i]; ++k) {
            handed_on.insert(strings.intern(facts.str(im.bound_names[im.first_bound[i] + k])));
        }
    }
    r.exports.for_each_name([&](Sid name) {
        if (!shown.contains(name) && (!r.star_exports.empty() || handed_on.contains(name))) {
            out.push_back(name);
        }
    });
    std::ranges::sort(out);
    return out;
}

} // namespace ulsp::analysis::resolve
