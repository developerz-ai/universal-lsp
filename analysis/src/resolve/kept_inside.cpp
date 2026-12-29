// What a module of ECMAScript keeps for itself beside names that it hands on.
#include "analysis/extract/block_scopes.hpp"
#include "records.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string_view>

namespace ulsp::analysis::resolve {

void drop_given_elsewhere(const extract::FileFacts& facts,
                          std::vector<std::pair<Sid, std::uint32_t>>& exports) {
    enum Rank : std::uint8_t { of_an_object, top, said, of_the_module };

    std::map<Sid, Rank> best;
    for (const auto& [name, d] : exports) {
        if (!extract::given_to(facts, d).empty()) {
            best.emplace(name, of_an_object);
        }
    }
    if (best.empty()) {
        return;
    }
    std::set<std::string_view> handed_out; // `export { open }`
    for (const auto target : facts.namespace_aliases->target) {
        handed_out.insert(facts.str(target));
    }
    const auto rank = [&](std::uint32_t d) {
        if (extract::given_to(facts, d) == extract::kExports) {
            return of_the_module;
        }
        if (!extract::given_alone(facts, d).empty()) {
            return of_an_object;
        }
        const bool exported = (facts.defs.modifiers[d] & extract::modifier::exported) != 0 ||
                              handed_out.contains(facts.str(facts.defs.name[d]));
        return exported ? said : top;
    };
    for (const auto& [name, d] : exports) {
        if (const auto it = best.find(name); it != best.end()) {
            it->second = std::max(it->second, rank(d));
        }
    }
    std::erase_if(exports, [&](const auto& e) {
        const auto it = best.find(e.first);
        return it != best.end() && it->second >= said && rank(e.second) < it->second;
    });
}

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
